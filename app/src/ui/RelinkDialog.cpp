// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/RelinkDialog.hpp"

#include "app/Studio.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "engine/BroadcastEngine.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QSet>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <Windows.h>

#include <algorithm>

namespace spindle::ui {

using namespace engine;

struct RelinkDialog::ScanResult {
	QHash<QString, QStringList> found; // lower-case file name -> paths
	int visited = 0;
	bool truncated = false;
	bool cancelled = false;
};

namespace {

constexpr int kMaxMatchesPerName = 32;

// Folders that never hold a user's media and are slow or protected.
bool skipFolder(const QString &name)
{
	static const QSet<QString> skip = {QStringLiteral("$recycle.bin"), QStringLiteral("system volume information"),
					   QStringLiteral("node_modules"), QStringLiteral(".git"),
					   QStringLiteral("windows"), QStringLiteral("$windows.~bt")};
	return skip.contains(name.toLower());
}

// Breadth-first, bounded, no links or junctions followed (no loops).
void scan(const QString &root, const QSet<QString> &names, RelinkDialog::ScanResult *out,
	  const std::shared_ptr<std::atomic_bool> &cancel, const std::shared_ptr<std::atomic_int> &visited)
{
	QList<QPair<QString, int>> queue{{root, 0}};
	while (!queue.isEmpty()) {
		if (cancel->load()) {
			out->cancelled = true;
			return;
		}
		const auto [dir, depth] = queue.takeFirst();
		const QFileInfoList entries =
			QDir(dir).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden, QDir::Name);
		for (const QFileInfo &fi : entries) {
			if (cancel->load()) {
				out->cancelled = true;
				return;
			}
			if (++out->visited >= RelinkDialog::kMaxEntries) {
				out->truncated = true;
				visited->store(out->visited);
				return;
			}
			if ((out->visited & 0xFF) == 0)
				visited->store(out->visited);
			if (fi.isSymLink() || fi.isJunction() || fi.isShortcut())
				continue;
			if (fi.isDir()) {
				if (depth < RelinkDialog::kMaxDepth && !skipFolder(fi.fileName()))
					queue.append({fi.absoluteFilePath(), depth + 1});
				continue;
			}
			const QString key = fi.fileName().toLower();
			if (!names.contains(key))
				continue;
			QStringList &list = out->found[key];
			if (list.size() < kMaxMatchesPerName)
				list.append(QDir::cleanPath(fi.absoluteFilePath()));
		}
	}
	visited->store(out->visited);
}

// How many trailing folder names a candidate shares with the old path: a
// file found in ".../Stream/Overlays/logo.png" for a missing
// "D:/Stream/Overlays/logo.png" beats one in ".../Downloads/logo.png".
int closeness(const QString &oldPath, const QString &candidate)
{
	const QStringList a = QDir::cleanPath(QDir::fromNativeSeparators(oldPath)).split(QLatin1Char('/'));
	const QStringList b = QDir::cleanPath(candidate).split(QLatin1Char('/'));
	int n = 0;
	for (int i = a.size() - 2, j = b.size() - 2; i >= 0 && j >= 0; --i, --j) {
		if (a.at(i).compare(b.at(j), Qt::CaseInsensitive) != 0)
			break;
		++n;
	}
	return n;
}

QString ownerText(const MissingAsset &m)
{
	switch (m.owner) {
	case MissingAsset::Owner::Filter:
		return QStringLiteral("Filter “%1” on “%2”").arg(m.filterName, m.sourceName);
	case MissingAsset::Owner::Transition:
		return QStringLiteral("Transition “%1”").arg(m.sourceName);
	case MissingAsset::Owner::Source:
		break;
	}
	return QStringLiteral("“%1”").arg(m.sourceName);
}

// A missing file's old folder, or the nearest of its parents that still
// exists. Runs on the UI thread, so a path on another machine (UNC or a
// mapped network drive) is never probed: an unreachable host would block
// for the network timeout (UIB-3).
QString nearestExistingFolder(const QString &path)
{
	const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(path));
	if (clean.startsWith(QStringLiteral("//")))
		return QDir::homePath();
	if (clean.size() >= 2 && clean.at(1) == QLatin1Char(':')) {
		const std::wstring root = (clean.left(2) + QStringLiteral("\\")).toStdWString();
		const UINT type = GetDriveTypeW(root.c_str());
		if (type == DRIVE_REMOTE || type == DRIVE_NO_ROOT_DIR || type == DRIVE_UNKNOWN)
			return QDir::homePath();
	}
	// Walk up by string: QDir::cdUp() refuses to move to a parent that does
	// not exist, so it never climbed more than one level.
	QString dir = QFileInfo(clean).path();
	for (int i = 0; i < 32 && !dir.isEmpty(); ++i) {
		if (QFileInfo(dir).isDir())
			return dir;
		const QString up = QFileInfo(dir).path();
		if (up == dir)
			break;
		dir = up;
	}
	return QDir::homePath();
}

} // namespace

RelinkDialog::RelinkDialog(Studio *studio, QWidget *parent)
	: QDialog(parent),
	  m_studio(studio),
	  m_progress(new QTimer(this)),
	  m_cancel(std::make_shared<std::atomic_bool>(false)),
	  m_visited(std::make_shared<std::atomic_int>(0))
{
	setWindowTitle(QStringLiteral("Relink missing media"));
	setObjectName(QStringLiteral("RelinkDialog"));
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(22, 20, 22, 18);
	lay->setSpacing(12);
	lay->addWidget(label(QStringLiteral("Relink missing media"), "SectionTitle", this));
	auto *intro = label(QStringLiteral("Choose the folder the files are in now. Spindle Studio looks for files with the "
					   "same names in it and its subfolders and shows what it found. Nothing changes "
					   "until you relink; relinked files are saved with the collection."),
			    "Muted", this);
	intro->setWordWrap(true);
	lay->addWidget(intro);

	auto *folderRow = new QHBoxLayout;
	folderRow->setSpacing(8);
	m_folderField = new QLineEdit(this);
	m_folderField->setReadOnly(true);
	m_folderField->setPlaceholderText(QStringLiteral("No folder chosen"));
	m_folderField->setAccessibleName(QStringLiteral("Folder to search"));
	folderRow->addWidget(m_folderField, 1);
	m_chooseFolder = button(QStringLiteral("Choose folder…"), QString(), this);
	m_chooseFolder->setIcon(icon(QStringLiteral("folder")));
	folderRow->addWidget(m_chooseFolder);
	lay->addLayout(folderRow);

	m_table = new QTreeWidget(this);
	m_table->setObjectName(QStringLiteral("RelinkTable"));
	m_table->setHeaderLabels({QStringLiteral("Used by"), QStringLiteral("Missing file"), QStringLiteral("New location")});
	m_table->setRootIsDecorated(false);
	m_table->setUniformRowHeights(true);
	m_table->setSelectionMode(QAbstractItemView::SingleSelection);
	m_table->setAllColumnsShowFocus(true);
	m_table->setTextElideMode(Qt::ElideMiddle);
	m_table->header()->setStretchLastSection(true);
	m_table->header()->setSectionsMovable(false);
	m_table->header()->setSectionResizeMode(0, QHeaderView::Interactive);
	m_table->header()->setSectionResizeMode(1, QHeaderView::Interactive);
	m_table->setAccessibleName(QStringLiteral("Missing files and where they were found"));
	m_table->setMinimumHeight(200);
	lay->addWidget(m_table, 1);

	auto *rowActions = new QHBoxLayout;
	rowActions->setSpacing(8);
	m_chooseFile = button(QStringLiteral("Choose file…"), QStringLiteral("ghost"), this);
	m_chooseFile->setToolTip(QStringLiteral("Pick the new file for the selected row yourself"));
	rowActions->addWidget(m_chooseFile);
	m_status = label(QString(), "Hint", this);
	m_status->setWordWrap(true);
	m_status->setTextFormat(Qt::PlainText);
	rowActions->addWidget(m_status, 1);
	lay->addLayout(rowActions);

	auto *buttons = new QDialogButtonBox(this);
	m_close = buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole);
	m_apply = buttons->addButton(QStringLiteral("Relink"), QDialogButtonBox::AcceptRole);
	m_apply->setProperty("variant", QStringLiteral("primary"));
	lay->addWidget(buttons);

	connect(m_chooseFolder, &QPushButton::clicked, this, &RelinkDialog::chooseFolder);
	connect(m_chooseFile, &QPushButton::clicked, this, [this]() { chooseFileFor(m_table->currentItem()); });
	connect(m_table, &QTreeWidget::itemDoubleClicked, this,
		[this](QTreeWidgetItem *item) { chooseFileFor(item); });
	connect(m_table, &QTreeWidget::itemChanged, this, [this]() {
		if (!m_updating)
			updateButtons();
	});
	connect(m_table, &QTreeWidget::currentItemChanged, this, [this]() { updateButtons(); });
	connect(m_close, &QPushButton::clicked, this, &QDialog::reject);
	connect(m_apply, &QPushButton::clicked, this, &RelinkDialog::apply);
	connect(m_progress, &QTimer::timeout, this, [this]() {
		setStatus(QStringLiteral("Searching… %1 files and folders looked at")
				  .arg(QLocale().toString(m_visited->load())));
	});
	m_progress->setInterval(200);

	reload();
	resize(860, 520);
	setMinimumSize(640, 400);
}

RelinkDialog::~RelinkDialog()
{
	stopSearch();
}

void RelinkDialog::stopSearch()
{
	if (!m_thread)
		return;
	m_cancel->store(true);
	m_progress->stop();
	// The scan checks the flag between entries; a slow network folder may
	// still be inside one call, so it is left to finish on its own.
	if (!m_thread->wait(2000)) {
		m_thread->setParent(nullptr);
		connect(m_thread, &QThread::finished, m_thread, &QObject::deleteLater);
	} else {
		delete m_thread;
	}
	m_thread = nullptr;
}

void RelinkDialog::reload()
{
	m_rows.clear();
	for (const MissingAsset &m : m_studio->engine()->missingAssets())
		m_rows.append({m, QString(), 0, false, false});
	m_updating = true;
	m_table->clear();
	for (int i = 0; i < m_rows.size(); ++i) {
		auto *item = new QTreeWidgetItem(m_table);
		item->setData(0, Qt::UserRole, i);
		refreshRow(i);
	}
	m_updating = false;
	m_table->resizeColumnToContents(0);
	m_table->setColumnWidth(0, std::min(m_table->columnWidth(0) + 24, 300));
	m_table->setColumnWidth(1, 200);
	if (m_table->topLevelItemCount() > 0)
		m_table->setCurrentItem(m_table->topLevelItem(0));
	setStatus(m_rows.isEmpty() ? QStringLiteral("Nothing is missing in this collection.")
				   : QStringLiteral("%1 missing. Choose the folder they are in now.")
					     .arg(m_rows.size() == 1 ? QStringLiteral("1 file is")
								     : QStringLiteral("%1 files are").arg(m_rows.size())));
	updateButtons();
}

void RelinkDialog::refreshRow(int index)
{
	QTreeWidgetItem *item = m_table->topLevelItem(index);
	if (!item || index < 0 || index >= m_rows.size())
		return;
	const Row &r = m_rows.at(index);
	const bool was = m_updating;
	m_updating = true;
	item->setText(0, ownerText(r.asset));
	item->setText(1, QFileInfo(r.asset.path).fileName());
	item->setToolTip(1, QStringLiteral("Was: %1").arg(paths::forDisplay(r.asset.path)));
	Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
	// Inside the searched folder (shown above the table) the path is shown
	// from that folder down, so the part that tells files apart stays visible.
	auto shown = [this](const QString &path) {
		if (!m_folder.isEmpty() && path.startsWith(m_folder + QLatin1Char('/'), Qt::CaseInsensitive))
			return QDir::toNativeSeparators(path.mid(m_folder.size() + 1));
		return paths::forDisplay(path);
	};
	if (r.done) {
		item->setText(2, QStringLiteral("Relinked: %1").arg(shown(r.newPath)));
		item->setToolTip(2, paths::forDisplay(r.newPath));
		item->setForeground(2, theme::ok);
		item->setData(0, Qt::CheckStateRole, QVariant());
	} else if (r.newPath.isEmpty()) {
		item->setText(2, m_folder.isEmpty() ? QStringLiteral("—") : QStringLiteral("Not found in this folder"));
		item->setToolTip(2, QStringLiteral("Double-click to choose the file yourself"));
		item->setForeground(2, theme::text2);
		item->setData(0, Qt::CheckStateRole, QVariant());
	} else {
		QString text = shown(r.newPath);
		if (r.ambiguous)
			text = QStringLiteral("Check: %1 (%2 files have this name)").arg(text).arg(r.matches);
		item->setText(2, text);
		item->setToolTip(2, r.ambiguous ? QStringLiteral("%1\nSeveral files have this name. Check this is the right "
								 "one and tick it, or double-click to choose another.")
							  .arg(paths::forDisplay(r.newPath))
						: paths::forDisplay(r.newPath));
		item->setForeground(2, r.ambiguous ? theme::warn : theme::text0);
		flags |= Qt::ItemIsUserCheckable;
		if (!item->data(0, Qt::CheckStateRole).isValid())
			item->setCheckState(0, r.ambiguous ? Qt::Unchecked : Qt::Checked);
	}
	item->setFlags(flags);
	m_updating = was;
}

void RelinkDialog::chooseFolder()
{
	QString start = m_folder;
	if (start.isEmpty() && !m_rows.isEmpty())
		start = nearestExistingFolder(m_rows.first().asset.path);
	const QString folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Folder the media is in now"), start);
	if (!folder.isEmpty())
		searchFolder(folder);
}

void RelinkDialog::searchFolder(const QString &folder)
{
	stopSearch();
	m_folder = QDir::cleanPath(folder);
	m_folderField->setText(paths::forDisplay(m_folder));
	QSet<QString> names;
	for (const Row &r : m_rows)
		if (!r.done)
			names.insert(QFileInfo(r.asset.path).fileName().toLower());
	if (names.isEmpty())
		return;
	m_cancel = std::make_shared<std::atomic_bool>(false);
	m_visited = std::make_shared<std::atomic_int>(0);
	auto result = std::make_shared<ScanResult>();
	QPointer<RelinkDialog> self(this);
	const QString root = m_folder;
	auto cancel = m_cancel;
	auto visited = m_visited;
	const int generation = ++m_generation;
	m_thread = QThread::create([root, names, result, cancel, visited, self, generation]() {
		scan(root, names, result.get(), cancel, visited);
		QMetaObject::invokeMethod(
			QCoreApplication::instance(),
			[self, result, generation]() {
				// A result from a search that was replaced or cancelled is dropped.
				if (self && !result->cancelled && generation == self->m_generation)
					self->finishSearch(result);
			},
			Qt::QueuedConnection);
	});
	m_thread->setObjectName(QStringLiteral("relink-search"));
	m_thread->start(QThread::LowPriority);
	m_progress->start();
	setStatus(QStringLiteral("Searching…"));
	updateButtons();
}

void RelinkDialog::finishSearch(const std::shared_ptr<ScanResult> &result)
{
	m_progress->stop();
	if (m_thread) {
		m_thread->wait();
		delete m_thread;
		m_thread = nullptr;
	}
	int found = 0, ambiguous = 0, missing = 0;
	for (int i = 0; i < m_rows.size(); ++i) {
		Row &r = m_rows[i];
		if (r.done)
			continue;
		const QStringList candidates = result->found.value(QFileInfo(r.asset.path).fileName().toLower());
		r.matches = int(candidates.size());
		r.newPath.clear();
		r.ambiguous = false;
		if (QTreeWidgetItem *item = m_table->topLevelItem(i))
			item->setData(0, Qt::CheckStateRole, QVariant()); // re-decided below
		if (candidates.isEmpty()) {
			++missing;
		} else {
			int best = -1, bestCount = 0;
			QString bestPath;
			for (const QString &c : candidates) {
				const int score = closeness(r.asset.path, c);
				if (score > best) {
					best = score;
					bestCount = 1;
					bestPath = c;
				} else if (score == best) {
					++bestCount;
				}
			}
			r.newPath = bestPath;
			r.ambiguous = bestCount > 1;
			r.ambiguous ? ++ambiguous : ++found;
		}
		refreshRow(i);
	}
	QString text = QStringLiteral("Found %1 of %2.").arg(found + ambiguous).arg(found + ambiguous + missing);
	if (ambiguous > 0)
		text += QStringLiteral(" %1 had several files with the same name: check them before relinking.")
				.arg(ambiguous);
	if (result->truncated)
		text += QStringLiteral(" The search stopped after %1 entries; choose a folder closer to the files.")
				.arg(QLocale().toString(RelinkDialog::kMaxEntries));
	setStatus(text, ambiguous > 0 || result->truncated || missing > 0 ? QStringLiteral("warn") : QStringLiteral("ok"));
	log::info("[scenes] relink search: %d found, %d ambiguous, %d not found, %d entries looked at%s", found, ambiguous,
		  missing, result->visited, result->truncated ? " (limit reached)" : "");
	updateButtons();
	emit searchFinished();
}

void RelinkDialog::chooseFileFor(QTreeWidgetItem *item)
{
	if (!item)
		return;
	const int i = item->data(0, Qt::UserRole).toInt();
	if (i < 0 || i >= m_rows.size() || m_rows.at(i).done)
		return;
	Row &r = m_rows[i];
	const QString suffix = QFileInfo(r.asset.path).suffix();
	const QString filter = suffix.isEmpty() ? QString()
						: QStringLiteral("%1 files (*.%2);;All files (*)").arg(suffix.toUpper(), suffix);
	const QString start = !r.newPath.isEmpty() ? QFileInfo(r.newPath).absolutePath()
			      : !m_folder.isEmpty()  ? m_folder
						     : nearestExistingFolder(r.asset.path);
	const QString file = QFileDialog::getOpenFileName(this, QStringLiteral("New location of %1")
								       .arg(QFileInfo(r.asset.path).fileName()),
							  start, filter);
	if (file.isEmpty())
		return;
	r.newPath = QDir::cleanPath(file);
	r.ambiguous = false;
	r.matches = 1;
	item->setData(0, Qt::CheckStateRole, QVariant());
	refreshRow(i);
	updateButtons();
}

int RelinkDialog::proposedCount() const
{
	int n = 0;
	for (const Row &r : m_rows)
		if (!r.done && !r.newPath.isEmpty())
			++n;
	return n;
}

int RelinkDialog::checkedCount() const
{
	int n = 0;
	for (int i = 0; i < m_table->topLevelItemCount(); ++i) {
		const QTreeWidgetItem *item = m_table->topLevelItem(i);
		const int row = item->data(0, Qt::UserRole).toInt();
		if (row >= 0 && row < m_rows.size() && !m_rows.at(row).done && !m_rows.at(row).newPath.isEmpty() &&
		    item->checkState(0) == Qt::Checked)
			++n;
	}
	return n;
}

QString RelinkDialog::statusText() const
{
	return m_status->text();
}

void RelinkDialog::setStatus(const QString &text, const QString &tone)
{
	m_status->setText(text);
	setTone(m_status, tone);
}

void RelinkDialog::updateButtons()
{
	const int n = checkedCount();
	m_apply->setEnabled(n > 0 && !searching());
	m_apply->setText(n > 1 ? QStringLiteral("Relink %1 files").arg(n) : QStringLiteral("Relink"));
	m_chooseFolder->setEnabled(!searching());
	const QTreeWidgetItem *cur = m_table->currentItem();
	const int row = cur ? cur->data(0, Qt::UserRole).toInt() : -1;
	m_chooseFile->setEnabled(row >= 0 && row < m_rows.size() && !m_rows.at(row).done && !searching());
	bool anyLeft = false;
	for (const Row &r : m_rows)
		anyLeft = anyLeft || !r.done;
	m_close->setText(anyLeft ? QStringLiteral("Cancel") : QStringLiteral("Done"));
}

void RelinkDialog::apply()
{
	BroadcastEngine *engine = m_studio->engine();
	int relinked = 0, failed = 0;
	QStringList reasons;
	for (int i = 0; i < m_table->topLevelItemCount(); ++i) {
		QTreeWidgetItem *item = m_table->topLevelItem(i);
		const int row = item->data(0, Qt::UserRole).toInt();
		if (row < 0 || row >= m_rows.size())
			continue;
		Row &r = m_rows[row];
		if (r.done || r.newPath.isEmpty() || item->checkState(0) != Qt::Checked)
			continue;
		QString error;
		if (engine->relinkMissingFile(r.asset, r.newPath, &error)) {
			r.done = true;
			++relinked;
		} else {
			++failed;
			reasons << QStringLiteral("%1: %2").arg(ownerText(r.asset), error);
		}
		refreshRow(row);
	}
	int left = 0;
	for (const Row &r : m_rows)
		left += r.done ? 0 : 1;
	QString text = relinked == 1 ? QStringLiteral("Relinked 1 file.") : QStringLiteral("Relinked %1 files.").arg(relinked);
	if (failed > 0)
		text += QStringLiteral(" %1 not relinked: %2").arg(failed).arg(reasons.join(QStringLiteral("; ")));
	if (left > 0)
		text += QStringLiteral(" %1 still missing.").arg(left);
	setStatus(text, failed > 0 ? QStringLiteral("error") : left > 0 ? QStringLiteral("warn") : QStringLiteral("ok"));
	log::info("[scenes] relink: %d relinked, %d not relinked, %d still missing", relinked, failed, left);
	updateButtons();
	emit applied(relinked, failed);
}

} // namespace spindle::ui
