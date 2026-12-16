// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/MigrationDialog.hpp"

#include "app/Studio.hpp"
#include "core/Paths.hpp"
#include "ui/Icons.hpp"
#include "ui/Widgets.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QRegularExpression>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QSplitter>
#include <QVBoxLayout>

namespace spindle::ui {

namespace {

// A collection name a file can carry: the characters Windows reserves become
// "-", no leading or trailing dots or spaces, and short enough that the
// " (from OBS n)" suffix stays within the 80 characters Studio accepts.
QString importBaseName(const QString &obsName)
{
	static const QRegularExpression reserved(QStringLiteral(R"([<>:"/\\|?*\x00-\x1F]+)"));
	QString name = obsName;
	name.replace(reserved, QStringLiteral("-"));
	name = name.simplified();
	while (name.startsWith(QLatin1Char('.')) || name.startsWith(QLatin1Char('-')))
		name.remove(0, 1);
	name = name.left(60).trimmed();
	while (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char('-')))
		name.chop(1);
	return name.trimmed().isEmpty() ? QStringLiteral("OBS collection") : name.trimmed();
}

} // namespace

using namespace migration;

MigrationDialog::MigrationDialog(Studio *studio, QWidget *parent) : QDialog(parent), m_studio(studio)
{
	setWindowTitle(QStringLiteral("Import from OBS Studio"));
	setModal(true);
	resize(980, 680);
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(22, 18, 22, 16);
	lay->setSpacing(10);

	lay->addWidget(label(QStringLiteral("Review your OBS Studio setup"), "PageTitle", this));
	auto *intro = label(QStringLiteral("Scanning is read-only. Nothing is copied until you select collections and "
					   "confirm. Imports are copies with new names; OBS Studio's files are never "
					   "changed, and stream settings (service.json) are never opened."),
			    "Muted", this);
	intro->setWordWrap(true);
	lay->addWidget(intro);

	auto *folderRow = new QHBoxLayout;
	folderRow->setSpacing(8);
	m_folder = new QLineEdit(QDir::toNativeSeparators(paths::obsConfigDir()), this);
	m_folder->setObjectName(QStringLiteral("migrationFolder"));
	m_folder->setAccessibleName(QStringLiteral("OBS Studio configuration folder"));
	auto *browse = button(QStringLiteral("Choose folder…"), QString(), this);
	auto *scanButton = button(QStringLiteral("Scan"), QStringLiteral("primary"), this);
	scanButton->setObjectName(QStringLiteral("migrationScan"));
	folderRow->addWidget(label(QStringLiteral("Folder"), "Muted", this));
	folderRow->addWidget(m_folder, 1);
	folderRow->addWidget(browse);
	folderRow->addWidget(scanButton);
	lay->addLayout(folderRow);

	auto *split = new QSplitter(Qt::Horizontal, this);
	auto *left = new QWidget(split);
	auto *leftLay = new QVBoxLayout(left);
	leftLay->setContentsMargins(0, 0, 0, 0);
	leftLay->addWidget(label(QStringLiteral("Collections to import (as copies)"), "PanelTitle", left));
	m_collections = new QListWidget(left);
	m_collections->setAccessibleName(QStringLiteral("Collections found"));
	leftLay->addWidget(m_collections, 2);
	leftLay->addWidget(label(QStringLiteral("Previous imports"), "PanelTitle", left));
	m_history = new QListWidget(left);
	m_history->setAccessibleName(QStringLiteral("Previous imports"));
	leftLay->addWidget(m_history, 1);
	m_rollback = button(QStringLiteral("Roll back selected import…"), QString(), left);
	leftLay->addWidget(m_rollback);
	m_reportView = new QPlainTextEdit(split);
	m_reportView->setReadOnly(true);
	m_reportView->setAccessibleName(QStringLiteral("Discovery report"));
	m_reportView->setPlaceholderText(QStringLiteral("Press Scan to read the folder above and see a report here."));
	split->addWidget(left);
	split->addWidget(m_reportView);
	split->setSizes({330, 620});
	lay->addWidget(split, 1);

	m_status = label(QString(), "Hint", this);
	m_status->setWordWrap(true);
	m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
	lay->addWidget(m_status);

	auto *buttons = new QHBoxLayout;
	m_save = button(QStringLiteral("Save report…"), QString(), this);
	m_import = button(QStringLiteral("Import selected"), QStringLiteral("primary"), this);
	auto *close = button(QStringLiteral("Close"), QString(), this);
	buttons->addWidget(m_save);
	buttons->addStretch(1);
	buttons->addWidget(close);
	buttons->addWidget(m_import);
	lay->addLayout(buttons);
	m_save->setEnabled(false);
	m_import->setEnabled(false);

	connect(browse, &QPushButton::clicked, this, [this]() {
		const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("OBS Studio configuration folder"),
								      m_folder->text());
		if (!dir.isEmpty())
			m_folder->setText(QDir::toNativeSeparators(dir));
	});
	connect(scanButton, &QPushButton::clicked, this, &MigrationDialog::scan);
	connect(m_save, &QPushButton::clicked, this, &MigrationDialog::saveReport);
	connect(m_import, &QPushButton::clicked, this, &MigrationDialog::importSelected);
	connect(m_rollback, &QPushButton::clicked, this, &MigrationDialog::rollbackSelected);
	connect(close, &QPushButton::clicked, this, &QDialog::accept);
	connect(m_collections, &QListWidget::itemChanged, this, [this]() {
		bool any = false;
		for (int i = 0; i < m_collections->count(); ++i)
			any |= m_collections->item(i)->checkState() == Qt::Checked;
		m_import->setEnabled(any);
	});
	connect(m_history, &QListWidget::currentRowChanged, this, [this]() {
		const QListWidgetItem *item = m_history->currentItem();
		m_rollback->setEnabled(item && !item->data(Qt::UserRole + 1).toBool());
	});
	refreshHistory();
	scanButton->setFocus();
}

void MigrationDialog::scan()
{
	QSet<QString> available;
	for (const QString &id : m_studio->engine()->registeredTypeIds())
		available.insert(id);
	const QString folder = QDir::fromNativeSeparators(m_folder->text().trimmed());
	if (QDir::cleanPath(folder).compare(QDir::cleanPath(paths::configDir()), Qt::CaseInsensitive) == 0) {
		m_status->setText(QStringLiteral("That is Spindle Studio's own folder. Choose an OBS Studio configuration "
						 "folder."));
		return;
	}
	m_report = discover(folder, available);
	m_reportView->setPlainText(m_report.toText());
	m_collections->clear();
	for (int i = 0; i < m_report.collections.size(); ++i) {
		const CollectionReport &c = m_report.collections[i];
		auto *item = new QListWidgetItem(icon(QStringLiteral("scenes")),
						 c.parsed ? QStringLiteral("%1 · %2 scenes").arg(c.name, QString::number(c.scenes))
							  : QStringLiteral("%1 · unreadable").arg(c.name),
						 m_collections);
		item->setData(Qt::UserRole, i);
		item->setFlags(c.parsed ? Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable
					: Qt::ItemIsSelectable);
		item->setCheckState(Qt::Unchecked);
		QStringList tip;
		if (!c.missingFiles.isEmpty())
			tip << QStringLiteral("%1 missing file(s)").arg(c.missingFiles.size());
		if (!c.unsupportedTypes.isEmpty())
			tip << QStringLiteral("unsupported types kept as data");
		item->setToolTip(tip.join(QStringLiteral(", ")));
	}
	m_save->setEnabled(m_report.found);
	m_import->setEnabled(false);
	m_status->setText(m_report.found ? QStringLiteral("Scanned %1 collection(s) and %2 profile(s). Nothing was changed.")
						   .arg(m_report.collections.size())
						   .arg(m_report.profiles.size())
					 : QStringLiteral("No OBS Studio configuration found in that folder."));
}

void MigrationDialog::saveReport()
{
	const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
	const QString path = QDir(paths::importsDir()).filePath(QStringLiteral("discovery-%1.txt").arg(stamp));
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly) || f.write(m_report.toText().toUtf8()) < 0 || !f.commit()) {
		m_status->setText(QStringLiteral("The report could not be saved."));
		return;
	}
	m_status->setText(QStringLiteral("Report saved to %1").arg(QDir::toNativeSeparators(path)));
}

void MigrationDialog::importSelected()
{
	QVector<int> chosen;
	for (int i = 0; i < m_collections->count(); ++i)
		if (m_collections->item(i)->checkState() == Qt::Checked)
			chosen.append(m_collections->item(i)->data(Qt::UserRole).toInt());
	if (chosen.isEmpty())
		return;
	QStringList names;
	for (int idx : chosen)
		names << m_report.collections[idx].name;
	if (!confirm(this, QStringLiteral("Import copies"),
		     QStringLiteral("Copy %1 into Spindle Studio as new collections?\n\n%2\n\nOBS Studio's files stay "
				    "unchanged. Each import can be rolled back.")
			     .arg(chosen.size())
			     .arg(names.join(QLatin1Char('\n'))),
		     QStringLiteral("Import copies"), false))
		return;

	QStringList done, failed;
	int held = 0;
	for (int idx : chosen) {
		const CollectionReport &c = m_report.collections[idx];
		// OBS allows names a file cannot carry ("Main: Gaming"); the copy
		// gets the nearest valid name instead of a refusal (UIC-5).
		const QString base = importBaseName(c.name);
		QString target = base + QStringLiteral(" (from OBS)");
		for (int n = 2; QFileInfo::exists(m_studio->collectionPath(target)); ++n)
			target = QStringLiteral("%1 (from OBS %2)").arg(base, QString::number(n));
		ImportRecord record;
		QString error;
		if (importCollection(c, target, &record, &error)) {
			done << target;
			held += record.heldWebPages;
		}
		else
			failed << QStringLiteral("%1: %2").arg(c.name, error);
	}
	emit m_studio->collectionsChanged();
	refreshHistory();
	QString message;
	if (!done.isEmpty())
		message += QStringLiteral("Imported: %1. Open them from the Scenes page; missing media and devices are "
					  "listed in the report.")
				   .arg(done.join(QStringLiteral(", ")));
	if (held > 0)
		message += QStringLiteral(" %1 web page(s) from browser sources stay blank until you review them: select "
					  "the source and choose “Load this page…” in the Inspector.")
				   .arg(held);
	if (!failed.isEmpty())
		message += QStringLiteral(" Not imported: %1").arg(failed.join(QStringLiteral("; ")));
	m_status->setText(message.trimmed());
}

void MigrationDialog::refreshHistory()
{
	m_history->clear();
	for (const ImportRecord &r : importHistory()) {
		auto *item = new QListWidgetItem(QStringLiteral("%1 · %2%3")
							 .arg(r.when.toString(QStringLiteral("yyyy-MM-dd HH:mm")), r.collectionName,
							      r.rolledBack ? QStringLiteral(" · rolled back") : QString()),
						 m_history);
		item->setData(Qt::UserRole, r.manifestPath);
		item->setData(Qt::UserRole + 1, r.rolledBack);
		item->setToolTip(QStringLiteral("From %1").arg(r.sourceFile));
	}
	m_rollback->setEnabled(false);
}

void MigrationDialog::rollbackSelected()
{
	const QListWidgetItem *item = m_history->currentItem();
	if (!item)
		return;
	if (!confirm(this, QStringLiteral("Roll back import"),
		     QStringLiteral("Remove the imported collection from Spindle Studio? It is moved to "
				    "collections\\.removed so it can still be recovered."),
		     QStringLiteral("Roll back")))
		return;
	QString error;
	if (!rollbackImport(item->data(Qt::UserRole).toString(), m_studio->activeCollection(), &error)) {
		m_status->setText(error);
		return;
	}
	emit m_studio->collectionsChanged();
	refreshHistory();
	m_status->setText(QStringLiteral("Import rolled back."));
}

} // namespace spindle::ui
