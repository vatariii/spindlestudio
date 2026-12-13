// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/ScenesPage.hpp"

#include "app/Studio.hpp"
#include "core/Paths.hpp"
#include "ui/Icons.hpp"
#include "ui/MigrationDialog.hpp"
#include "ui/Widgets.hpp"

#include <QCheckBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

namespace spindle::ui {

using namespace engine;

ScenesPage::ScenesPage(Studio *studio, QWidget *parent) : QScrollArea(parent), m_studio(studio)
{
	setWidgetResizable(true);
	setFrameShape(QFrame::NoFrame);
	auto *content = new QWidget(this);
	auto *lay = new QVBoxLayout(content);
	lay->setContentsMargins(28, 24, 28, 24);
	lay->setSpacing(16);

	lay->addWidget(label(QStringLiteral("Scenes"), "PageTitle", content));
	auto *intro = label(QStringLiteral("Scene collections are Spindle Studio's own files in %1. OBS Studio's "
					   "collections are never modified; use Import to bring in copies.")
				    .arg(QDir::toNativeSeparators(paths::collectionsDir())),
			    "Muted", content);
	intro->setWordWrap(true);
	intro->setTextInteractionFlags(Qt::TextSelectableByMouse);
	lay->addWidget(intro);

	auto *row = new QHBoxLayout;
	row->setSpacing(14);

	// Collections card.
	auto *listCard = panel(content, "Card");
	auto *listLay = new QVBoxLayout(listCard);
	listLay->setContentsMargins(16, 14, 16, 14);
	listLay->setSpacing(10);
	listLay->addWidget(label(QStringLiteral("Collections"), "PanelTitle", listCard));
	m_list = new QListWidget(listCard);
	m_list->setAccessibleName(QStringLiteral("Scene collections"));
	m_list->setMinimumHeight(240);
	listLay->addWidget(m_list, 1);
	auto *buttons = new QHBoxLayout;
	buttons->setSpacing(6);
	m_open = button(QStringLiteral("Open"), QStringLiteral("primary"), listCard);
	auto *create = button(QStringLiteral("New…"), QString(), listCard);
	m_duplicate = button(QStringLiteral("Duplicate…"), QString(), listCard);
	m_rename = button(QStringLiteral("Rename…"), QString(), listCard);
	m_remove = button(QStringLiteral("Remove…"), QStringLiteral("danger"), listCard);
	for (QPushButton *b : {m_open, create, m_duplicate, m_rename, m_remove})
		buttons->addWidget(b);
	buttons->addStretch(1);
	listLay->addLayout(buttons);
	row->addWidget(listCard, 3);

	// Active collection card.
	auto *activeCard = panel(content, "Card");
	auto *activeLay = new QVBoxLayout(activeCard);
	activeLay->setContentsMargins(16, 14, 16, 14);
	activeLay->setSpacing(8);
	activeLay->addWidget(label(QStringLiteral("Open collection"), "PanelTitle", activeCard));
	m_activeName = label(QString(), "SectionTitle", activeCard);
	m_activeStats = label(QString(), "Muted", activeCard);
	m_activePath = label(QString(), "Hint", activeCard);
	m_activePath->setWordWrap(true);
	m_activePath->setTextInteractionFlags(Qt::TextSelectableByMouse);
	activeLay->addWidget(m_activeName);
	activeLay->addWidget(m_activeStats);
	activeLay->addWidget(m_activePath);
	m_missingTitle = label(QStringLiteral("Missing media"), "PanelTitle", activeCard);
	activeLay->addWidget(m_missingTitle);
	m_missing = new QListWidget(activeCard);
	m_missing->setAccessibleName(QStringLiteral("Missing media files"));
	m_missing->setMaximumHeight(140);
	activeLay->addWidget(m_missing);
	m_keptTitle = label(QStringLiteral("Kept, not loaded"), "PanelTitle", activeCard);
	m_keptTitle->setToolTip(QStringLiteral("Sources, scene items and filters whose plugin is not available in this "
					       "build. They are saved back unchanged so nothing is lost."));
	activeLay->addWidget(m_keptTitle);
	m_kept = new QListWidget(activeCard);
	m_kept->setAccessibleName(QStringLiteral("Data kept unchanged because its type is not available"));
	m_kept->setMaximumHeight(140);
	activeLay->addWidget(m_kept);
	activeLay->addStretch(1);
	auto *folder = button(QStringLiteral("Show collections folder"), QStringLiteral("ghost"), activeCard);
	folder->setIcon(icon(QStringLiteral("folder")));
	activeLay->addWidget(folder, 0, Qt::AlignLeft);
	row->addWidget(activeCard, 2);
	lay->addLayout(row);

	// Import card.
	auto *importCard = panel(content, "Card");
	auto *importLay = new QHBoxLayout(importCard);
	importLay->setContentsMargins(16, 14, 16, 14);
	importLay->setSpacing(14);
	auto *importIcon = new QLabel(importCard);
	importIcon->setPixmap(icon(QStringLiteral("import")).pixmap(QSize(24, 24)));
	importLay->addWidget(importIcon, 0, Qt::AlignTop);
	auto *importText = new QVBoxLayout;
	importText->addWidget(label(QStringLiteral("Import from OBS Studio"), "SectionTitle", importCard));
	auto *importBody = label(QStringLiteral("Review OBS Studio's collections and profiles in a read-only report: "
						"scenes, sources, missing media, device-bound sources and plugins that "
						"this build does not load. Only the collections you choose are copied, "
						"and every import can be rolled back."),
				 "Muted", importCard);
	importBody->setWordWrap(true);
	importText->addWidget(importBody);
	importLay->addLayout(importText, 1);
	auto *importButton = button(QStringLiteral("Review OBS setup…"), QString(), importCard);
	importLay->addWidget(importButton, 0, Qt::AlignVCenter);
	lay->addWidget(importCard);
	lay->addStretch(1);
	setWidget(content);

	connect(m_open, &QPushButton::clicked, this, &ScenesPage::openSelected);
	connect(create, &QPushButton::clicked, this, &ScenesPage::createNew);
	connect(m_duplicate, &QPushButton::clicked, this, &ScenesPage::duplicateSelected);
	connect(m_rename, &QPushButton::clicked, this, &ScenesPage::renameSelected);
	connect(m_remove, &QPushButton::clicked, this, &ScenesPage::removeSelected);
	connect(m_list, &QListWidget::itemDoubleClicked, this, &ScenesPage::openSelected);
	connect(m_list, &QListWidget::currentRowChanged, this, [this]() {
		const QString name = selectedName();
		const bool active = name == m_studio->activeCollection();
		m_open->setEnabled(!name.isEmpty() && !active);
		m_duplicate->setEnabled(!name.isEmpty());
		m_rename->setEnabled(!name.isEmpty());
		m_remove->setEnabled(!name.isEmpty() && !active);
		m_remove->setToolTip(active ? QStringLiteral("Open another collection before removing this one")
					    : QStringLiteral("Move this collection to the recoverable removed folder"));
	});
	connect(folder, &QPushButton::clicked, this,
		[]() { QDesktopServices::openUrl(QUrl::fromLocalFile(paths::collectionsDir())); });
	connect(importButton, &QPushButton::clicked, this, [this]() {
		MigrationDialog dlg(m_studio, window());
		applyDarkTitleBar(&dlg);
		dlg.exec();
		refresh();
	});

	connect(studio, &Studio::collectionsChanged, this, &ScenesPage::refresh);
	connect(studio, &Studio::activeCollectionChanged, this, &ScenesPage::refresh);
	BroadcastEngine *engine = studio->engine();
	connect(engine, &BroadcastEngine::scenesChanged, this, &ScenesPage::refreshDetails);
	connect(engine, &BroadcastEngine::sceneItemsChanged, this, &ScenesPage::refreshDetails);
	connect(engine, &BroadcastEngine::collectionLoaded, this, &ScenesPage::refreshDetails);
	refresh();
}

QString ScenesPage::selectedName() const
{
	const QListWidgetItem *item = m_list->currentItem();
	return item ? item->data(Qt::UserRole).toString() : QString();
}

void ScenesPage::refresh()
{
	const QString previous = selectedName();
	const QString active = m_studio->activeCollection();
	m_list->clear();
	for (const QString &name : m_studio->collections()) {
		auto *item = new QListWidgetItem(icon(QStringLiteral("scenes")),
						 name == active ? name + QStringLiteral("  · open") : name, m_list);
		item->setData(Qt::UserRole, name);
		if (name == (previous.isEmpty() ? active : previous))
			m_list->setCurrentItem(item);
	}
	refreshDetails();
}

void ScenesPage::refreshDetails()
{
	BroadcastEngine *engine = m_studio->engine();
	const QString active = m_studio->activeCollection();
	m_activeName->setText(active.isEmpty() ? QStringLiteral("None") : active);
	int items = 0;
	const QVector<SceneInfo> scenes = engine->scenes();
	for (const SceneInfo &s : scenes)
		items += engine->sceneItems(s.uuid).size();
	m_activeStats->setText(QStringLiteral("%1 scene(s) · %2 scene item(s)").arg(scenes.size()).arg(items));
	m_activePath->setText(active.isEmpty() ? QString() : QDir::toNativeSeparators(m_studio->collectionPath(active)));
	m_missing->clear();
	const QVector<MissingAsset> missing = engine->missingAssets();
	for (const MissingAsset &m : missing)
		m_missing->addItem(QStringLiteral("%1 — %2").arg(m.sourceName, QDir::toNativeSeparators(m.path)));
	m_missingTitle->setText(missing.isEmpty() ? QStringLiteral("Missing media: none")
						  : QStringLiteral("Missing media (%1)").arg(missing.size()));
	m_missing->setVisible(!missing.isEmpty());

	m_kept->clear();
	const QVector<PreservedData> kept = engine->preservedData();
	for (const PreservedData &k : kept) {
		QString text;
		switch (k.kind) {
		case PreservedData::Kind::Source:
			text = QStringLiteral("Source “%1” (%2)").arg(k.name, k.typeId);
			break;
		case PreservedData::Kind::SceneItem:
			text = QStringLiteral("Item “%1” in scene “%2”").arg(k.name, k.owner);
			break;
		case PreservedData::Kind::Filter:
			text = QStringLiteral("Filter “%1” (%2) on “%3”").arg(k.name, k.typeId, k.owner);
			break;
		case PreservedData::Kind::GlobalDevice:
			text = QStringLiteral("Global device “%1” (%2)").arg(k.name, k.typeId);
			break;
		}
		m_kept->addItem(text);
	}
	m_keptTitle->setText(kept.isEmpty() ? QStringLiteral("Kept, not loaded: none")
					    : QStringLiteral("Kept unchanged, not loaded (%1)").arg(kept.size()));
	m_kept->setVisible(!kept.isEmpty());
}

void ScenesPage::openSelected()
{
	const QString name = selectedName();
	if (name.isEmpty() || name == m_studio->activeCollection())
		return;
	QString error;
	if (!m_studio->openCollection(name, &error))
		showError(this, QStringLiteral("Collection not opened"), error);
}

void ScenesPage::createNew()
{
	QDialog dlg(this);
	dlg.setWindowTitle(QStringLiteral("New collection"));
	auto *lay = new QVBoxLayout(&dlg);
	lay->setContentsMargins(20, 18, 20, 16);
	lay->setSpacing(10);
	lay->addWidget(label(QStringLiteral("Collection name"), "Muted", &dlg));
	auto *name = new QLineEdit(QStringLiteral("New collection"), &dlg);
	name->selectAll();
	name->setMinimumWidth(320);
	lay->addWidget(name);
	auto *test = new QCheckBox(QStringLiteral("Add the generated test scenes"), &dlg);
	lay->addWidget(test);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Create and open"));
	buttons->button(QDialogButtonBox::Ok)->setProperty("variant", QStringLiteral("primary"));
	connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	lay->addWidget(buttons);
	applyDarkTitleBar(&dlg);
	if (dlg.exec() != QDialog::Accepted)
		return;
	QString error;
	if (!m_studio->createCollection(name->text(), test->isChecked(), &error))
		showError(this, QStringLiteral("Collection not created"), error);
}

void ScenesPage::duplicateSelected()
{
	const QString from = selectedName();
	if (from.isEmpty())
		return;
	const QString to = askText(this, QStringLiteral("Duplicate collection"), QStringLiteral("Name for the copy"),
				   from + QStringLiteral(" copy"));
	if (to.isEmpty())
		return;
	QString error;
	if (!m_studio->duplicateCollection(from, to, &error))
		showError(this, QStringLiteral("Collection not duplicated"), error);
}

void ScenesPage::renameSelected()
{
	const QString from = selectedName();
	if (from.isEmpty())
		return;
	const QString to = askText(this, QStringLiteral("Rename collection"), QStringLiteral("Collection name"), from);
	if (to.isEmpty() || to == from)
		return;
	QString error;
	if (!m_studio->renameCollection(from, to, &error))
		showError(this, QStringLiteral("Collection not renamed"), error);
}

void ScenesPage::removeSelected()
{
	const QString name = selectedName();
	if (name.isEmpty())
		return;
	if (!confirm(this, QStringLiteral("Remove collection"),
		     QStringLiteral("Remove “%1” from Spindle Studio? The file is moved to collections\\.removed and can "
				    "be recovered from there.")
			     .arg(name),
		     QStringLiteral("Remove collection")))
		return;
	QString error;
	if (!m_studio->removeCollection(name, &error))
		showError(this, QStringLiteral("Collection not removed"), error);
}

} // namespace spindle::ui
