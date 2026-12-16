// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/assets/AssetsPage.hpp"

#include "app/Studio.hpp"
#include "assets/AssetLibrary.hpp"
#include "assets/MetadataWorker.hpp"
#include "core/AppSettings.hpp"
#include "engine/BroadcastEngine.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"
#include "ui/assets/AssetGridView.hpp"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QPointer>
#include <QThread>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QItemSelectionModel>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace spindle::ui {

using assets::Asset;
using assets::AssetKind;
using assets::AssetLibrary;
using assets::AssetQuery;
using assets::FilterCounts;
using assets::LibraryFolder;
using assets::MetadataWorker;
using assets::ProbeResult;
using assets::ProbeState;
using assets::RelinkReport;

namespace {

constexpr int kCountRole = Qt::UserRole + 10;
constexpr int kPathRole = Qt::UserRole + 11;
constexpr int kFilterRole = Qt::UserRole + 12;
const char *const kSplitterKey = "assets";

// List rows with a right-aligned, muted count.
class CountDelegate final : public QStyledItemDelegate {
public:
	using QStyledItemDelegate::QStyledItemDelegate;

	void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		const QVariant count = index.data(kCountRole);
		if (!count.isValid()) {
			QStyledItemDelegate::paint(painter, option, index);
			return;
		}
		QStyleOptionViewItem opt(option);
		initStyleOption(&opt, index);
		const QString text = QLocale().toString(count.toInt());
		const int countWidth = opt.fontMetrics.horizontalAdvance(text) + 18;
		const int iconWidth = opt.icon.isNull() ? 0 : opt.decorationSize.width() + 10;
		const int available = std::max(24, opt.rect.width() - countWidth - iconWidth - 18);
		opt.text = opt.fontMetrics.elidedText(opt.text, Qt::ElideRight, available);
		const QWidget *widget = opt.widget;
		QStyle *style = widget ? widget->style() : QApplication::style();
		style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, widget);
		painter->save();
		painter->setPen(theme::text2);
		painter->drawText(opt.rect.adjusted(0, 0, -12, 0), Qt::AlignRight | Qt::AlignVCenter, text);
		painter->restore();
	}
};

struct SourcePlan {
	QString typeId;
	QString typeLabel;
	QJsonObject settings;
};

SourcePlan sourcePlanFor(const Asset &a)
{
	const QString file = a.nativePath();
	switch (a.kind) {
	case AssetKind::Image:
		return {QStringLiteral("image_source"), QStringLiteral("Image"), QJsonObject{{QStringLiteral("file"), file}}};
	case AssetKind::Video:
	case AssetKind::Audio:
		return {QStringLiteral("ffmpeg_source"), QStringLiteral("Media"),
			QJsonObject{{QStringLiteral("is_local_file"), true},
				    {QStringLiteral("local_file"), file},
				    {QStringLiteral("looping"), false}}};
	case AssetKind::Overlay:
		return {QStringLiteral("browser_source"), QStringLiteral("Browser"),
			QJsonObject{{QStringLiteral("is_local_file"), true},
				    {QStringLiteral("local_file"), file},
				    {QStringLiteral("width"), 1920},
				    {QStringLiteral("height"), 1080},
				    {QStringLiteral("fps"), 60},
				    {QStringLiteral("webpage_control_level"), 1}}};
	case AssetKind::Other:
		break;
	}
	return {};
}

QString nearestExistingDir(const QString &path)
{
	QString dir = path;
	for (int guard = 0; guard < 64; ++guard) {
		const qsizetype slash = dir.lastIndexOf(QLatin1Char('/'));
		if (slash <= 0)
			break;
		dir = dir.left(slash);
		if (QFileInfo(dir).isDir())
			return dir;
	}
	return QDir::homePath();
}

QString dateText(qint64 ms)
{
	if (ms <= 0)
		return QStringLiteral("Unknown");
	return QLocale().toString(QDateTime::fromMSecsSinceEpoch(ms), QLocale::ShortFormat);
}

// Paths have no spaces, so a word-wrapped label cannot break them and would
// widen the panel. A zero-width space after each separator gives it places
// to break; callers keep the exact path in the tooltip.
QString wrappablePath(const QString &path)
{
	QString out = path;
	out.replace(QLatin1Char('\\'), QStringLiteral("\\\u200B"));
	out.replace(QLatin1Char('/'), QStringLiteral("/\u200B"));
	return out;
}

QLabel *valueLabel(QWidget *parent)
{
	QLabel *l = label(QString(), "Value", parent);
	l->setTextFormat(Qt::PlainText);
	l->setWordWrap(true);
	l->setTextInteractionFlags(Qt::TextSelectableByMouse);
	return l;
}

QString supportedFilter()
{
	QStringList patterns;
	for (const QString &ext : AssetLibrary::allExtensions())
		patterns << QStringLiteral("*.") + ext;
	return QStringLiteral("Supported media (%1)").arg(patterns.join(QLatin1Char(' ')));
}

} // namespace

// Construction ---------------------------------------------------------------------------------------

AssetsPage::AssetsPage(Studio *studio, assets::AssetLibrary *library, QWidget *parent)
	: QWidget(parent),
	  m_studio(studio),
	  m_library(library),
	  m_worker(new MetadataWorker(library->storageDir() + QStringLiteral("/thumbs"), this))
{
	m_model = new AssetListModel(this);
	m_delegate = new AssetDelegate(m_model, m_worker, this);

	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(28, 24, 28, 24);
	lay->setSpacing(16);

	auto *header = new QHBoxLayout;
	header->setSpacing(10);
	header->addWidget(label(QStringLiteral("Assets"), "PageTitle", this));
	header->addWidget(chip(QStringLiteral("On this PC"), QStringLiteral("accent"), this), 0, Qt::AlignVCenter);
	header->addStretch(1);
	m_status = label(QString(), "Muted", this);
	m_status->setAccessibleName(QStringLiteral("Asset library activity"));
	header->addWidget(m_status, 0, Qt::AlignVCenter);
	lay->addLayout(header);

	// The index location is in the tooltip, not the text, so screenshots of
	// this page never show the user's folder names.
	auto *intro = label(QStringLiteral("Overlays, videos, images and sounds from folders you choose. Files stay where "
					   "they are: Spindle Studio keeps only references, in its own settings folder, "
					   "and never copies, changes or uploads them."),
			    "Muted", this);
	intro->setWordWrap(true);
	intro->setTextFormat(Qt::PlainText);
	intro->setToolTip(QDir::toNativeSeparators(m_library->libraryFile()));
	lay->addWidget(intro);

	m_splitter = new QSplitter(Qt::Horizontal, this);
	m_splitter->setChildrenCollapsible(false);
	m_splitter->setHandleWidth(12);
	m_splitter->addWidget(buildSidebar());
	m_splitter->addWidget(buildBrowser());
	m_splitter->addWidget(buildInspector());
	m_splitter->setStretchFactor(0, 0);
	m_splitter->setStretchFactor(1, 1);
	m_splitter->setStretchFactor(2, 0);
	m_splitter->setSizes({250, 760, 330});
	const auto &splitters = m_studio->settings().workspace.splitters;
	if (splitters.contains(QLatin1String(kSplitterKey)))
		m_splitter->restoreState(splitters.value(QLatin1String(kSplitterKey)));
	connect(m_splitter, &QSplitter::splitterMoved, this, [this]() {
		m_studio->settings().workspace.splitters.insert(QLatin1String(kSplitterKey), m_splitter->saveState());
	});
	lay->addWidget(m_splitter, 1);

	// Timers: library changes arrive in bursts while folders are scanned and
	// files are read; the view follows in batches.
	m_requeryTimer.setSingleShot(true);
	m_requeryTimer.setInterval(120);
	connect(&m_requeryTimer, &QTimer::timeout, this, [this]() { requery(false); });
	m_countsTimer.setSingleShot(true);
	m_countsTimer.setInterval(200);
	connect(&m_countsTimer, &QTimer::timeout, this, &AssetsPage::refreshCounts);
	m_visibleTimer.setSingleShot(true);
	m_visibleTimer.setInterval(30);
	connect(&m_visibleTimer, &QTimer::timeout, this, &AssetsPage::requestVisible);
	m_noteTimer.setSingleShot(true);
	m_noteTimer.setInterval(800);
	connect(&m_noteTimer, &QTimer::timeout, this, &AssetsPage::commitNote);

	// Library.
	connect(m_library, &AssetLibrary::foldersChanged, this, [this]() {
		rebuildFolders();
		scheduleRequery();
	});
	connect(m_library, &AssetLibrary::assetsAdded, this, &AssetsPage::scheduleRequery);
	connect(m_library, &AssetLibrary::assetsRemoved, this, &AssetsPage::scheduleRequery);
	connect(m_library, &AssetLibrary::assetsChanged, this, &AssetsPage::onAssetsChanged);
	connect(m_library, &AssetLibrary::assetRelinked, this, [this](const QString &oldId, const QString &newId) {
		if (m_currentId == oldId)
			m_currentId = newId;
		if (m_noteId == oldId)
			m_noteId = newId;
		if (m_tagsId == oldId)
			m_tagsId = newId;
	});
	connect(m_library, &AssetLibrary::scanningChanged, this, [this]() {
		updateStatus();
		updateEmptyState();
	});
	connect(m_library, &AssetLibrary::saveFailed, this, [this](const QString &error) {
		notify(QStringLiteral("warn"), QStringLiteral("The asset library could not be saved: %1").arg(error));
	});

	// Worker.
	connect(m_worker, &MetadataWorker::probed, this, [this](const ProbeResult &r) { m_library->applyProbe(r); });
	connect(m_worker, &MetadataWorker::thumbnailReady, this, [this](const QString &id) {
		m_model->touch(id);
		if (id == m_currentId)
			updatePreview();
	});
	connect(m_worker, &MetadataWorker::thumbnailFailed, this, [this](const QString &id) {
		m_model->touch(id);
		if (id == m_currentId)
			updatePreview();
	});
	connect(m_worker, &MetadataWorker::pendingChanged, this, &AssetsPage::updateStatus);

	auto *find = new QShortcut(QKeySequence::Find, this);
	find->setContext(Qt::WidgetWithChildrenShortcut);
	connect(find, &QShortcut::activated, this, [this]() {
		m_search->setFocus(Qt::ShortcutFocusReason);
		m_search->selectAll();
	});

	rebuildFolders();
	requery(true);
	updateStatus();
}

AssetsPage::~AssetsPage()
{
	// Keep what is being typed; the library saves on its own.
	commitTags();
	commitNote();
}

QWidget *AssetsPage::buildSidebar()
{
	auto *card = panel(this, "Card");
	card->setMinimumWidth(200);
	auto *lay = new QVBoxLayout(card);
	lay->setContentsMargins(14, 14, 14, 14);
	lay->setSpacing(10);

	auto *titleRow = new QHBoxLayout;
	titleRow->addWidget(label(QStringLiteral("Folders"), "PanelTitle", card));
	titleRow->addStretch(1);
	m_rescanButton = toolButton(QStringLiteral("refresh"), QStringLiteral("Rescan folders"), card);
	m_removeFolderButton = toolButton(QStringLiteral("trash"), QStringLiteral("Remove folder from library…"), card);
	titleRow->addWidget(m_rescanButton);
	titleRow->addWidget(m_removeFolderButton);
	lay->addLayout(titleRow);

	m_folderList = new QListWidget(card);
	m_folderList->setAccessibleName(QStringLiteral("Library folders"));
	m_folderList->setItemDelegate(new CountDelegate(m_folderList));
	m_folderList->setContextMenuPolicy(Qt::CustomContextMenu);
	m_folderList->setMinimumHeight(110);
	lay->addWidget(m_folderList, 1);

	auto *add = button(QStringLiteral("Add folder…"), QStringLiteral("primary"), card);
	add->setIcon(icon(QStringLiteral("plus"), theme::onAccent));
	add->setToolTip(QStringLiteral("Choose a folder to index. Only the folders you add are ever read."));
	lay->addWidget(add);

	lay->addWidget(divider(card));
	lay->addWidget(label(QStringLiteral("Show"), "PanelTitle", card));
	m_filterList = new QListWidget(card);
	m_filterList->setAccessibleName(QStringLiteral("Asset filters"));
	m_filterList->setItemDelegate(new CountDelegate(m_filterList));
	struct FilterEntry {
		Filter filter;
		const char *text;
		const char *iconName;
	};
	const FilterEntry filters[] = {
		{Filter::All, "All", "assets"},           {Filter::Images, "Images", "type-image"},
		{Filter::Video, "Video", "film"},         {Filter::Audio, "Audio", "music"},
		{Filter::Overlays, "Overlays", "globe"},  {Filter::Favorites, "Favourites", "star"},
		{Filter::Missing, "Missing", "warning"},
	};
	for (const FilterEntry &f : filters) {
		auto *item = new QListWidgetItem(icon(QLatin1String(f.iconName)), QLatin1String(f.text), m_filterList);
		item->setData(kFilterRole, int(f.filter));
	}
	m_filterList->setCurrentRow(0);
	const int rowHeight = std::max(28, m_filterList->sizeHintForRow(0));
	m_filterList->setFixedHeight(rowHeight * m_filterList->count() + 6);
	m_filterList->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	lay->addWidget(m_filterList);

	connect(add, &QPushButton::clicked, this, &AssetsPage::addFolder);
	connect(m_rescanButton, &QToolButton::clicked, this, &AssetsPage::rescan);
	connect(m_removeFolderButton, &QToolButton::clicked, this, &AssetsPage::removeSelectedFolder);
	connect(m_folderList, &QListWidget::currentRowChanged, this, [this]() {
		m_removeFolderButton->setEnabled(!selectedFolder().isEmpty());
		refreshCounts();
		requery(true);
	});
	connect(m_folderList, &QListWidget::customContextMenuRequested, this, &AssetsPage::showFolderMenu);
	connect(m_filterList, &QListWidget::currentRowChanged, this, [this]() { requery(true); });
	return card;
}

QWidget *AssetsPage::buildBrowser()
{
	auto *card = panel(this, "Card");
	card->setMinimumWidth(300);
	auto *lay = new QVBoxLayout(card);
	lay->setContentsMargins(12, 12, 12, 12);
	lay->setSpacing(10);

	auto *bar = new QHBoxLayout;
	bar->setSpacing(8);
	m_search = new QLineEdit(card);
	m_search->setPlaceholderText(QStringLiteral("Search names, tags and notes; #tag filters by tag"));
	m_search->setClearButtonEnabled(true);
	m_search->setAccessibleName(QStringLiteral("Search assets"));
	m_search->addAction(icon(QStringLiteral("search")), QLineEdit::LeadingPosition);
	bar->addWidget(m_search, 1);
	m_countLabel = label(QString(), "Muted", card);
	bar->addWidget(m_countLabel);
	m_gridButton = toolButton(QStringLiteral("grid"), QStringLiteral("Show as grid"), card);
	m_listButton = toolButton(QStringLiteral("list"), QStringLiteral("Show as list"), card);
	m_gridButton->setCheckable(true);
	m_listButton->setCheckable(true);
	m_gridButton->setChecked(true);
	bar->addWidget(m_gridButton);
	bar->addWidget(m_listButton);
	lay->addLayout(bar);

	m_centerStack = new QStackedWidget(card);
	m_view = new AssetGridView(m_centerStack);
	m_view->setAccessibleName(QStringLiteral("Assets"));
	m_view->setModel(m_model);
	m_view->setAssetDelegate(m_delegate);
	m_centerStack->addWidget(m_view);

	auto *empty = new QWidget(m_centerStack);
	auto *emptyLay = new QVBoxLayout(empty);
	emptyLay->setContentsMargins(24, 24, 24, 24);
	emptyLay->setSpacing(10);
	emptyLay->addStretch(1);
	m_emptyIcon = new QLabel(empty);
	m_emptyIcon->setAlignment(Qt::AlignCenter);
	m_emptyIcon->setPixmap(icon(QStringLiteral("assets"), theme::text2).pixmap(QSize(40, 40)));
	emptyLay->addWidget(m_emptyIcon);
	m_emptyTitle = label(QString(), "SectionTitle", empty);
	m_emptyTitle->setAlignment(Qt::AlignCenter);
	m_emptyTitle->setWordWrap(true);
	emptyLay->addWidget(m_emptyTitle);
	m_emptyBody = label(QString(), "Muted", empty);
	m_emptyBody->setAlignment(Qt::AlignCenter);
	m_emptyBody->setWordWrap(true);
	m_emptyBody->setMaximumWidth(460);
	// No alignment flag: an aligned item is sized from sizeHint(), which
	// ignores word wrap and clipped the text. A centred row keeps
	// height-for-width.
	auto *bodyRow = new QHBoxLayout;
	bodyRow->addStretch(1);
	bodyRow->addWidget(m_emptyBody, 4);
	bodyRow->addStretch(1);
	emptyLay->addLayout(bodyRow);
	m_emptyAction = button(QString(), QStringLiteral("primary"), empty);
	emptyLay->addWidget(m_emptyAction, 0, Qt::AlignHCenter);
	emptyLay->addStretch(2);
	m_centerStack->addWidget(empty);
	lay->addWidget(m_centerStack, 1);

	connect(m_search, &QLineEdit::textChanged, this, [this]() {
		m_worker->beginGeneration();
		m_requeryTimer.start();
	});
	connect(m_gridButton, &QToolButton::clicked, this, [this]() {
		m_gridButton->setChecked(true);
		m_listButton->setChecked(false);
		m_view->setGridMode(true);
	});
	connect(m_listButton, &QToolButton::clicked, this, [this]() {
		m_listButton->setChecked(true);
		m_gridButton->setChecked(false);
		m_view->setGridMode(false);
	});
	connect(m_view, &AssetGridView::visibleRangeChanged, this, [this]() { m_visibleTimer.start(); });
	connect(m_view->selectionModel(), &QItemSelectionModel::currentChanged, this, &AssetsPage::onCurrentChanged);
	connect(m_view, &QWidget::customContextMenuRequested, this, &AssetsPage::showAssetMenu);
	connect(m_view, &QAbstractItemView::doubleClicked, this, [this](const QModelIndex &index) {
		if (const Asset *a = m_model->assetAt(index.row()); a && a->missing)
			relinkCurrent();
	});
	connect(m_emptyAction, &QPushButton::clicked, this, [this]() {
		const QString action = m_emptyAction->property("action").toString();
		if (action == QLatin1String("add"))
			addFolder();
		else if (action == QLatin1String("rescan"))
			rescan();
		else if (action == QLatin1String("clear"))
			clearFilters();
	});
	return card;
}

QWidget *AssetsPage::buildInspector()
{
	auto *card = panel(this, "Card");
	card->setMinimumWidth(260);
	auto *outer = new QVBoxLayout(card);
	outer->setContentsMargins(0, 0, 0, 0);
	auto *scroll = new QScrollArea(card);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	outer->addWidget(scroll);

	m_inspectorStack = new QStackedWidget(scroll);
	scroll->setWidget(m_inspectorStack);

	// Nothing selected.
	auto *none = new QWidget(m_inspectorStack);
	auto *noneLay = new QVBoxLayout(none);
	noneLay->setContentsMargins(16, 14, 16, 14);
	noneLay->addWidget(label(QStringLiteral("Details"), "PanelTitle", none));
	auto *noneText = label(QStringLiteral("Select an asset to see its details, tag it or add it to the current "
					      "scene. You can also drag assets onto other apps."),
			       "Muted", none);
	noneText->setWordWrap(true);
	noneLay->addWidget(noneText);
	noneLay->addStretch(1);
	m_inspectorStack->addWidget(none);

	// Details.
	auto *details = new QWidget(m_inspectorStack);
	auto *lay = new QVBoxLayout(details);
	lay->setContentsMargins(16, 14, 16, 14);
	lay->setSpacing(10);

	m_preview = new QLabel(details);
	m_preview->setObjectName(QStringLiteral("PreviewFrame"));
	m_preview->setAlignment(Qt::AlignCenter);
	m_preview->setFixedHeight(176);
	m_preview->setMinimumWidth(200);
	m_preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
	m_preview->setAccessibleName(QStringLiteral("Preview"));
	lay->addWidget(m_preview);
	m_previewHint = label(QString(), "Hint", details);
	m_previewHint->setWordWrap(true);
	lay->addWidget(m_previewHint);

	m_name = label(QString(), "SectionTitle", details);
	m_name->setTextFormat(Qt::PlainText);
	m_name->setWordWrap(true);
	m_name->setTextInteractionFlags(Qt::TextSelectableByMouse);
	lay->addWidget(m_name);
	auto *chips = new QHBoxLayout;
	chips->setSpacing(6);
	m_kindChip = chip(QString(), QStringLiteral("accent"), details);
	m_stateChip = chip(QString(), QStringLiteral("warn"), details);
	chips->addWidget(m_kindChip);
	chips->addWidget(m_stateChip);
	chips->addStretch(1);
	lay->addLayout(chips);
	m_stateText = label(QString(), "Muted", details);
	m_stateText->setTextFormat(Qt::PlainText);
	m_stateText->setWordWrap(true);
	m_stateText->setTextInteractionFlags(Qt::TextSelectableByMouse);
	lay->addWidget(m_stateText);

	m_addToScene = button(QStringLiteral("Add to current scene"), QStringLiteral("primary"), details);
	m_addToScene->setIcon(icon(QStringLiteral("plus"), theme::onAccent));
	lay->addWidget(m_addToScene);
	auto *actions = new QHBoxLayout;
	actions->setSpacing(6);
	m_showButton = button(QStringLiteral("Show in Explorer"), QStringLiteral("ghost"), details);
	m_showButton->setIcon(icon(QStringLiteral("folder")));
	m_relinkButton = button(QStringLiteral("Relink…"), QString(), details);
	m_relinkButton->setIcon(icon(QStringLiteral("link")));
	m_relinkButton->setToolTip(QStringLiteral("Point this asset at the file in its new place. Nothing on disk "
						  "changes."));
	m_relinkFolderButton = button(QStringLiteral("Relink folder…"), QString(), details);
	m_relinkFolderButton->setToolTip(QStringLiteral("Choose where this file's folder is now; every missing file "
							"found there at the same relative path is relinked."));
	// Two short rows: one row of three buttons was wider than the panel.
	actions->addWidget(m_showButton);
	actions->addStretch(1);
	lay->addLayout(actions);
	auto *relinkRow = new QHBoxLayout;
	relinkRow->setSpacing(6);
	relinkRow->addWidget(m_relinkButton);
	relinkRow->addWidget(m_relinkFolderButton);
	relinkRow->addStretch(1);
	lay->addLayout(relinkRow);

	lay->addWidget(divider(details));
	m_form = new QFormLayout;
	m_form->setHorizontalSpacing(14);
	m_form->setVerticalSpacing(6);
	m_form->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);
	m_form->setRowWrapPolicy(QFormLayout::DontWrapRows);
	m_form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	auto addRow = [this, details](const QString &name) {
		QLabel *value = valueLabel(details);
		m_form->addRow(label(name, "Muted", details), value);
		return value;
	};
	m_pathValue = addRow(QStringLiteral("Path"));
	m_typeValue = addRow(QStringLiteral("Type"));
	m_sizeValue = addRow(QStringLiteral("Size"));
	m_dimensionsValue = addRow(QStringLiteral("Dimensions"));
	m_durationValue = addRow(QStringLiteral("Duration"));
	m_videoValue = addRow(QStringLiteral("Video"));
	m_audioValue = addRow(QStringLiteral("Audio"));
	m_alphaValue = addRow(QStringLiteral("Transparency"));
	m_modifiedValue = addRow(QStringLiteral("Modified"));
	m_addedValue = addRow(QStringLiteral("Added"));
	m_folderValue = addRow(QStringLiteral("Folder"));
	lay->addLayout(m_form);

	lay->addWidget(divider(details));
	lay->addWidget(label(QStringLiteral("Organise"), "PanelTitle", details));
	m_favoriteButton = new QToolButton(details);
	m_favoriteButton->setText(QStringLiteral("Favourite"));
	m_favoriteButton->setIcon(icon(QStringLiteral("star")));
	m_favoriteButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	m_favoriteButton->setCheckable(true);
	m_favoriteButton->setAccessibleName(QStringLiteral("Favourite"));
	lay->addWidget(m_favoriteButton, 0, Qt::AlignLeft);
	m_tagsEdit = new QLineEdit(details);
	m_tagsEdit->setPlaceholderText(QStringLiteral("Tags, separated by commas"));
	m_tagsEdit->setAccessibleName(QStringLiteral("Tags"));
	lay->addWidget(m_tagsEdit);
	m_noteEdit = new QPlainTextEdit(details);
	m_noteEdit->setPlaceholderText(QStringLiteral("Note: where it is used, credits, licence…"));
	m_noteEdit->setAccessibleName(QStringLiteral("Note"));
	m_noteEdit->setTabChangesFocus(true);
	m_noteEdit->setFixedHeight(84);
	lay->addWidget(m_noteEdit);
	lay->addStretch(1);
	m_inspectorStack->addWidget(details);

	// Only the visible page sizes the stack, so the empty page has no scroll
	// bar and the stack never grows wider than the panel.
	auto sizeToCurrent = [this](int index) {
		for (int i = 0; i < m_inspectorStack->count(); ++i)
			m_inspectorStack->widget(i)->setSizePolicy(
				i == index ? QSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred)
					   : QSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored));
		m_inspectorStack->updateGeometry();
	};
	m_inspectorStack->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	connect(m_inspectorStack, &QStackedWidget::currentChanged, this, sizeToCurrent);
	sizeToCurrent(m_inspectorStack->currentIndex());

	connect(m_addToScene, &QPushButton::clicked, this, &AssetsPage::addToScene);
	connect(m_showButton, &QPushButton::clicked, this, [this]() {
		if (const Asset *a = currentAsset())
			showInExplorer(a->nativePath(), true);
	});
	connect(m_relinkButton, &QPushButton::clicked, this, &AssetsPage::relinkCurrent);
	connect(m_relinkFolderButton, &QPushButton::clicked, this, &AssetsPage::relinkCurrentFolder);
	connect(m_favoriteButton, &QToolButton::toggled, this, [this](bool on) {
		if (m_populating)
			return;
		if (const Asset *a = currentAsset())
			m_library->setFavorite(a->id, on);
	});
	connect(m_tagsEdit, &QLineEdit::editingFinished, this, &AssetsPage::commitTags);
	connect(m_noteEdit, &QPlainTextEdit::textChanged, this, [this]() {
		if (!m_populating)
			m_noteTimer.start();
	});
	return card;
}

// Library -> view -----------------------------------------------------------------------------------

void AssetsPage::scheduleRequery()
{
	if (!m_requeryTimer.isActive())
		m_requeryTimer.start();
	if (!m_countsTimer.isActive())
		m_countsTimer.start();
}

AssetsPage::Filter AssetsPage::currentFilter() const
{
	const QListWidgetItem *item = m_filterList ? m_filterList->currentItem() : nullptr;
	return item ? static_cast<Filter>(item->data(kFilterRole).toInt()) : Filter::All;
}

QString AssetsPage::selectedFolder() const
{
	const QListWidgetItem *item = m_folderList ? m_folderList->currentItem() : nullptr;
	return item ? item->data(kPathRole).toString() : QString();
}

QStringList AssetsPage::selectedIds() const
{
	QStringList ids;
	if (!m_view || !m_view->selectionModel())
		return ids;
	for (const QModelIndex &index : m_view->selectionModel()->selectedIndexes())
		if (const Asset *a = m_model->assetAt(index.row()))
			ids.append(a->id);
	return ids;
}

void AssetsPage::requery(bool userChange)
{
	m_requeryTimer.stop();
	AssetQuery q;
	q.text = m_search ? m_search->text() : QString();
	q.folder = selectedFolder();
	switch (currentFilter()) {
	case Filter::All:
		break;
	case Filter::Images:
		q.kind = AssetKind::Image;
		break;
	case Filter::Video:
		q.kind = AssetKind::Video;
		break;
	case Filter::Audio:
		q.kind = AssetKind::Audio;
		break;
	case Filter::Overlays:
		q.kind = AssetKind::Overlay;
		break;
	case Filter::Favorites:
		q.favoritesOnly = true;
		break;
	case Filter::Missing:
		q.missingOnly = true;
		break;
	}
	const QVector<Asset> rows = m_library->search(q);

	if (userChange)
		m_worker->beginGeneration(); // the old view's queue is no longer wanted
	const QStringList selected = selectedIds();
	const int scroll = m_view->verticalScrollBar()->value();
	m_populating = true;
	const AssetListModel::Update update = m_model->setAssets(rows, !userChange);
	if (update == AssetListModel::Update::Reset) {
		QItemSelection selection;
		for (const QString &id : selected) {
			const int row = m_model->rowOf(id);
			if (row >= 0)
				selection.select(m_model->index(row), m_model->index(row));
		}
		QItemSelectionModel *sm = m_view->selectionModel();
		sm->select(selection, QItemSelectionModel::ClearAndSelect);
		const int currentRow = m_model->rowOf(m_currentId);
		if (currentRow >= 0)
			sm->setCurrentIndex(m_model->index(currentRow), QItemSelectionModel::NoUpdate);
		if (userChange)
			m_view->scrollToTop();
		else
			QTimer::singleShot(0, this, [this, scroll]() { m_view->verticalScrollBar()->setValue(scroll); });
	}
	m_populating = false;

	// The inspector stays on its asset while it is in the library, even when
	// the new filter hides it.
	if (!m_currentId.isEmpty() && !m_library->find(m_currentId))
		m_currentId.clear();
	updateInspector();
	updateCountLabel();
	updateEmptyState();
	m_visibleTimer.start();
}

void AssetsPage::refreshCounts()
{
	m_countsTimer.stop();
	const FilterCounts c = m_library->counts(selectedFolder());
	for (int i = 0; i < m_filterList->count(); ++i) {
		QListWidgetItem *item = m_filterList->item(i);
		int n = 0;
		switch (static_cast<Filter>(item->data(kFilterRole).toInt())) {
		case Filter::All:
			n = c.all;
			break;
		case Filter::Images:
			n = c.images;
			break;
		case Filter::Video:
			n = c.video;
			break;
		case Filter::Audio:
			n = c.audio;
			break;
		case Filter::Overlays:
			n = c.overlays;
			break;
		case Filter::Favorites:
			n = c.favorites;
			break;
		case Filter::Missing:
			n = c.missing;
			break;
		}
		item->setData(kCountRole, n);
	}
	for (int i = 0; i < m_folderList->count(); ++i) {
		QListWidgetItem *item = m_folderList->item(i);
		const QString path = item->data(kPathRole).toString();
		item->setData(kCountRole, path.isEmpty() ? m_library->count() : m_library->assetCountIn(path));
	}
}

void AssetsPage::rebuildFolders()
{
	QString keep = m_pendingFolderSelection.isEmpty() ? selectedFolder() : m_pendingFolderSelection;
	m_pendingFolderSelection.clear();
	{
		const QSignalBlocker block(m_folderList);
		m_folderList->clear();
		auto *all = new QListWidgetItem(icon(QStringLiteral("assets")), QStringLiteral("All folders"), m_folderList);
		all->setData(kPathRole, QString());
		all->setToolTip(QStringLiteral("Every folder in the library"));
		int selectRow = 0;
		const QVector<LibraryFolder> folders = m_library->folders();
		for (const LibraryFolder &f : folders) {
			auto *item = new QListWidgetItem(icon(f.missing ? QStringLiteral("warning") : QStringLiteral("folder")),
							 f.name(), m_folderList);
			item->setData(kPathRole, f.path);
			QString tip = QDir::toNativeSeparators(f.path) + QLatin1Char('\n') +
				      (f.recursive ? QStringLiteral("With subfolders") : QStringLiteral("This folder only"));
			if (f.missing)
				tip += QStringLiteral("\nNot found: moved, renamed or on a drive that is not connected. Right-click "
						      "to locate it.");
			if (f.truncated)
				tip += QStringLiteral("\nStopped at %1 files: add subfolders separately to index more.")
					       .arg(QLocale().toString(AssetLibrary::kMaxFiles));
			item->setToolTip(tip);
			if (AssetLibrary::normalizedKey(f.path) == AssetLibrary::normalizedKey(keep) && !keep.isEmpty())
				selectRow = m_folderList->count() - 1;
		}
		m_folderList->setCurrentRow(selectRow);
	}
	m_removeFolderButton->setEnabled(!selectedFolder().isEmpty());
	m_rescanButton->setEnabled(!m_library->folders().isEmpty());
	refreshCounts();
}

void AssetsPage::updateCountLabel()
{
	const int shown = m_model->rowCount();
	const int total = m_library->count();
	const QLocale locale;
	if (total == 0)
		m_countLabel->clear();
	else if (shown == total && total == 1)
		m_countLabel->setText(QStringLiteral("1 asset"));
	else if (shown == total)
		m_countLabel->setText(QStringLiteral("%1 assets").arg(locale.toString(total)));
	else
		m_countLabel->setText(QStringLiteral("%1 of %2").arg(locale.toString(shown), locale.toString(total)));
}

void AssetsPage::updateEmptyState()
{
	if (m_model->rowCount() > 0) {
		m_centerStack->setCurrentIndex(0);
		return;
	}
	QString title;
	QString body;
	QString actionText;
	QString action;
	if (m_library->folders().isEmpty()) {
		title = QStringLiteral("Add a folder of overlays, videos or sounds");
		body = QStringLiteral("Spindle Studio indexes files where they are. You choose exactly which folders it "
				      "reads; nothing is copied, moved or uploaded.");
		actionText = QStringLiteral("Add folder…");
		action = QStringLiteral("add");
	} else if (m_library->count() == 0 && m_library->isScanning()) {
		title = QStringLiteral("Scanning your folders…");
		body = QStringLiteral("Files appear here as they are found.");
	} else if (m_library->count() == 0) {
		title = QStringLiteral("No media found in these folders yet");
		body = QStringLiteral("Supported: PNG, JPEG, GIF, BMP, WebP and TGA images; MP4, MOV, MKV, WebM and FLV video; "
				      "WAV, MP3, FLAC, OGG, M4A, AAC and Opus audio; HTML overlays.");
		actionText = QStringLiteral("Rescan");
		action = QStringLiteral("rescan");
	} else if (currentFilter() == Filter::Missing && m_search->text().isEmpty()) {
		title = QStringLiteral("Nothing is missing");
		body = QStringLiteral("Every file in this view is where the library expects it.");
	} else if (currentFilter() == Filter::Favorites && m_search->text().isEmpty()) {
		title = QStringLiteral("No favourites yet");
		body = QStringLiteral("Mark assets you use often as Favourite in the details panel.");
	} else {
		title = QStringLiteral("Nothing matches");
		body = QStringLiteral("Try another search, folder or filter.");
		actionText = QStringLiteral("Clear search and filters");
		action = QStringLiteral("clear");
	}
	m_emptyTitle->setText(title);
	m_emptyBody->setText(body);
	m_emptyAction->setText(actionText);
	m_emptyAction->setProperty("action", action);
	m_emptyAction->setVisible(!actionText.isEmpty());
	m_centerStack->setCurrentIndex(1);
}

void AssetsPage::updateStatus()
{
	QStringList parts;
	if (m_library->isScanning())
		parts << QStringLiteral("Scanning folders…");
	const int pending = m_worker->pendingJobs();
	if (pending > 0)
		parts << (pending == 1 ? QStringLiteral("Reading 1 file…")
				       : QStringLiteral("Reading %1 files…").arg(QLocale().toString(pending)));
	m_status->setText(parts.join(QStringLiteral("  ·  ")));
}

bool AssetsPage::wantsThumbnail(const Asset &a) const
{
	switch (a.kind) {
	case AssetKind::Image:
	case AssetKind::Video:
		return true;
	case AssetKind::Audio:
		return a.probe == ProbeState::Ok && a.hasCoverArt; // album art only
	case AssetKind::Overlay:
	case AssetKind::Other:
		break;
	}
	return false;
}

void AssetsPage::requestVisible()
{
	if (!isVisible())
		return;
	m_worker->beginGeneration();
	auto request = [this](const Asset &a, int priority) {
		// Details first: they decide the badges and what a thumbnail can show.
		if (a.probe == ProbeState::Pending && !a.missing && !a.cloudOnly && AssetLibrary::needsProbe(a.kind))
			m_worker->requestProbe(a, priority + 1);
		if (wantsThumbnail(a) && m_worker->cachedThumbnail(a).isNull() && !m_worker->thumbnailUnavailable(a))
			m_worker->requestThumbnail(a, priority);
	};
	if (const Asset *current = currentAsset())
		request(*current, 6);
	const QPair<int, int> range = m_view->visibleRange();
	if (range.first >= 0) {
		const int count = m_model->rowCount();
		const int span = range.second - range.first + 1;
		for (int row = range.first; row <= range.second; ++row)
			if (const Asset *a = m_model->assetAt(row))
				request(*a, 3);
		// A little ahead (and behind), at lower priority.
		const int from = std::max(0, range.first - span / 2);
		const int to = std::min(count - 1, range.second + span);
		for (int row = range.second + 1; row <= to; ++row)
			if (const Asset *a = m_model->assetAt(row))
				request(*a, 1);
		for (int row = range.first - 1; row >= from; --row)
			if (const Asset *a = m_model->assetAt(row))
				request(*a, 0);
	}
	updateStatus();
}

void AssetsPage::onAssetsChanged(const QStringList &ids)
{
	m_model->refresh(*m_library, ids);
	const Filter filter = currentFilter();
	// Membership can change with state (favourite, missing) or with new
	// details (codec words in the search).
	if (filter == Filter::Favorites || filter == Filter::Missing || !m_search->text().trimmed().isEmpty())
		scheduleRequery();
	else if (!m_countsTimer.isActive())
		m_countsTimer.start();
	if (ids.contains(m_currentId))
		updateInspector();
	// New details can make a thumbnail possible (audio cover art) or stale
	// (the file changed). Ask again for the rows on screen only.
	if (isVisible()) {
		const QPair<int, int> range = m_view->visibleRange();
		for (const QString &id : ids) {
			const int row = m_model->rowOf(id);
			if (row < range.first || row > range.second || row < 0)
				continue;
			const Asset *a = m_model->assetAt(row);
			if (a && wantsThumbnail(*a) && m_worker->cachedThumbnail(*a).isNull() &&
			    !m_worker->thumbnailUnavailable(*a))
				m_worker->requestThumbnail(*a, 3);
		}
	}
}

// Inspector ----------------------------------------------------------------------------------------------

const Asset *AssetsPage::currentAsset() const
{
	return m_currentId.isEmpty() ? nullptr : m_library->find(m_currentId);
}

void AssetsPage::onCurrentChanged()
{
	if (m_populating)
		return;
	const QModelIndex index = m_view->currentIndex();
	const Asset *a = index.isValid() ? m_model->assetAt(index.row()) : nullptr;
	const QString id = a ? a->id : QString();
	if (id == m_currentId)
		return;
	commitTags();
	commitNote();
	m_currentId = id;
	updateInspector();
	if (a) {
		if (a->probe == ProbeState::Pending && !a->missing && !a->cloudOnly)
			m_worker->requestProbe(*a, 7);
	}
}

void AssetsPage::updateInspector()
{
	const Asset *a = currentAsset();
	if (!a) {
		m_inspectorStack->setCurrentIndex(0);
		m_noteId.clear();
		m_tagsId.clear();
		return;
	}
	m_populating = true;
	m_inspectorStack->setCurrentIndex(1);
	const bool needsProbe = AssetLibrary::needsProbe(a->kind);
	const bool reading = needsProbe && a->probe == ProbeState::Pending && !a->missing && !a->cloudOnly;
	const bool visual = a->kind == AssetKind::Image || a->kind == AssetKind::Video;

	m_name->setText(a->fileName());
	m_kindChip->setText(AssetLibrary::kindLabel(a->kind));
	QString state;
	QString tone;
	QString explanation;
	if (a->missing) {
		state = QStringLiteral("Missing");
		tone = QStringLiteral("error");
		explanation = QStringLiteral("Not found at this path. If it was moved or renamed, relink it; scenes that "
					     "use the old path are not changed.");
	} else if (a->cloudOnly) {
		state = QStringLiteral("Online only");
		tone = QStringLiteral("warn");
		explanation = QStringLiteral("This file is in cloud storage and not on this PC. Spindle Studio does not "
					     "download it to read details; make it available offline to see them.");
	} else if (a->probe == ProbeState::Unreadable) {
		state = QStringLiteral("Unreadable");
		tone = QStringLiteral("warn");
		explanation = a->probeError.isEmpty() ? QStringLiteral("The file could not be read.") : a->probeError;
	} else if (reading) {
		state = QStringLiteral("Reading details…");
		tone = QStringLiteral("accent");
	}
	m_stateChip->setText(state);
	setTone(m_stateChip, tone);
	m_stateChip->setVisible(!state.isEmpty());
	m_stateText->setText(explanation);
	m_stateText->setVisible(!explanation.isEmpty());

	const auto pendingOr = [reading](const QString &text) { return reading ? QStringLiteral("Reading…") : text; };
	m_pathValue->setText(wrappablePath(a->nativePath()));
	m_pathValue->setToolTip(a->nativePath());
	const QString suffix = a->suffix().toUpper();
	m_typeValue->setText(suffix.isEmpty() ? AssetLibrary::kindLabel(a->kind)
					      : AssetLibrary::kindLabel(a->kind) + QStringLiteral(" · ") + suffix);
	m_sizeValue->setText(QStringLiteral("%1 (%2 bytes)").arg(formatFileSize(a->size), QLocale().toString(a->size)));
	m_dimensionsValue->setText(pendingOr(a->width > 0 && a->height > 0
						    ? QStringLiteral("%1 × %2").arg(a->width).arg(a->height)
						    : QStringLiteral("Unknown")));
	m_durationValue->setText(pendingOr(a->durationMs > 0 ? formatClock(a->durationMs) : QStringLiteral("Unknown")));
	m_videoValue->setText(a->videoCodec);
	QString audio = a->audioCodec;
	if (a->audioChannels > 0)
		audio += (audio.isEmpty() ? QString() : QStringLiteral(" · ")) + channelsText(a->audioChannels);
	m_audioValue->setText(a->kind == AssetKind::Video && audio.isEmpty() && a->probe == ProbeState::Ok
				      ? QStringLiteral("No sound")
				      : audio);
	m_alphaValue->setText(pendingOr(a->hasAlpha ? QStringLiteral("Yes: transparent areas stay transparent")
						    : QStringLiteral("No")));
	m_modifiedValue->setText(dateText(a->modifiedMs));
	m_addedValue->setText(dateText(a->addedMs));
	m_folderValue->setText(a->root.isEmpty() ? QStringLiteral("Outside the library folders (relinked file)")
						 : wrappablePath(QDir::toNativeSeparators(a->root)));
	m_folderValue->setToolTip(a->root.isEmpty() ? QString() : QDir::toNativeSeparators(a->root));

	m_form->setRowVisible(m_dimensionsValue, visual);
	m_form->setRowVisible(m_durationValue, a->kind == AssetKind::Video || a->kind == AssetKind::Audio);
	m_form->setRowVisible(m_videoValue, a->kind == AssetKind::Video && !a->videoCodec.isEmpty());
	m_form->setRowVisible(m_audioValue, (a->kind == AssetKind::Audio || a->kind == AssetKind::Video) &&
						    !m_audioValue->text().isEmpty());
	m_form->setRowVisible(m_alphaValue, visual);

	m_favoriteButton->setChecked(a->favorite);
	if (m_tagsId != a->id || !m_tagsEdit->hasFocus()) {
		m_tagsEdit->setText(a->tags.join(QStringLiteral(", ")));
		m_tagsId = a->id;
	}
	if (m_noteId != a->id) {
		m_noteEdit->setPlainText(a->note);
		m_noteId = a->id;
	}

	// Actions.
	const SourcePlan plan = sourcePlanFor(*a);
	engine::BroadcastEngine *engine = m_studio->engine();
	const bool typeAvailable = engine && !plan.typeId.isEmpty() && engine->isSourceTypeAvailable(plan.typeId);
	m_addToScene->setEnabled(!a->missing && typeAvailable);
	if (a->missing)
		m_addToScene->setToolTip(QStringLiteral("Relink the file first."));
	else if (!typeAvailable)
		m_addToScene->setToolTip(QStringLiteral("The %1 source is not available in this build.").arg(plan.typeLabel));
	else if (a->kind == AssetKind::Overlay)
		m_addToScene->setToolTip(QStringLiteral("Adds a Browser source at 1920 × 1080, 60 fps, with page access "
							"limited to read-only."));
	else if (a->kind == AssetKind::Image)
		m_addToScene->setToolTip(QStringLiteral("Adds an Image source to the current scene."));
	else
		m_addToScene->setToolTip(QStringLiteral("Adds a Media source (not looping). It plays, with sound, as soon "
							"as it is in the scene."));
	m_showButton->setEnabled(!a->missing);
	m_relinkButton->setVisible(a->missing);
	m_relinkFolderButton->setVisible(a->missing);

	switch (a->kind) {
	case AssetKind::Video:
		m_previewHint->setText(QStringLiteral("Still frame; nothing is played here."));
		break;
	case AssetKind::Audio:
		m_previewHint->setText(a->hasCoverArt ? QStringLiteral("Embedded cover picture; nothing is played here.")
						      : QStringLiteral("Nothing is played here."));
		break;
	case AssetKind::Overlay:
		m_previewHint->setText(QStringLiteral("HTML overlays render once they are added to a scene."));
		break;
	case AssetKind::Image:
	case AssetKind::Other:
		m_previewHint->clear();
		break;
	}
	m_previewHint->setVisible(!m_previewHint->text().isEmpty());
	m_populating = false;
	updatePreview();
}

void AssetsPage::updatePreview()
{
	const Asset *a = currentAsset();
	if (!a)
		return;
	const QImage image = m_worker->cachedThumbnail(*a);
	if (!image.isNull()) {
		const qreal dpr = m_preview->devicePixelRatio();
		const QSize box = m_preview->contentsRect().size() - QSize(12, 12);
		const QSize deviceBox(std::max(1, int(box.width() * dpr)), std::max(1, int(box.height() * dpr)));
		QSize target = image.size().scaled(deviceBox, Qt::KeepAspectRatio);
		if (target.width() > image.width() * 2) // small pictures are not blown up
			target = image.size() * 2;
		QPixmap pm = QPixmap::fromImage(image.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation));
		pm.setDevicePixelRatio(dpr);
		m_preview->setPixmap(pm);
		return;
	}
	m_preview->setPixmap(icon(kindIconName(a->kind), theme::text2).pixmap(QSize(40, 40)));
	if (wantsThumbnail(*a) && !m_worker->thumbnailUnavailable(*a))
		m_worker->requestThumbnail(*a, 6);
}

void AssetsPage::commitTags()
{
	// Only what the user typed is written back (setText() clears isModified()).
	if (m_tagsId.isEmpty() || !m_tagsEdit || !m_tagsEdit->isModified() || !m_library->find(m_tagsId))
		return;
	QStringList tags;
	for (const QString &part : m_tagsEdit->text().split(QLatin1Char(','), Qt::SkipEmptyParts))
		tags << part.trimmed();
	m_library->setTags(m_tagsId, tags);
	if (const Asset *a = m_library->find(m_tagsId))
		m_tagsEdit->setText(a->tags.join(QStringLiteral(", "))); // normalized: no '#', no duplicates
}

void AssetsPage::commitNote()
{
	m_noteTimer.stop();
	if (m_noteId.isEmpty() || !m_noteEdit || !m_library->find(m_noteId))
		return;
	m_library->setNote(m_noteId, m_noteEdit->toPlainText());
}

// Actions ------------------------------------------------------------------------------------------------

void AssetsPage::notify(const QString &level, const QString &text)
{
	emit m_studio->notify(level, text);
}

void AssetsPage::addFolder()
{
	const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Add a folder of media"), QString(),
							      QFileDialog::ShowDirsOnly);
	if (dir.isEmpty())
		return;
	bool recursive = true;
	const bool hasSubfolders = !QDir(dir).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty();
	if (hasSubfolders) {
		QMessageBox box(this);
		box.setWindowTitle(QStringLiteral("Include subfolders?"));
		box.setIcon(QMessageBox::Question);
		box.setText(QStringLiteral("“%1” has subfolders.").arg(QDir(dir).dirName()));
		box.setInformativeText(
			QStringLiteral("Spindle Studio can index them too, up to %1 levels deep and %2 files. Hidden and "
				       "system folders and links to other places are always skipped.")
				.arg(AssetLibrary::kMaxDepth)
				.arg(QLocale().toString(AssetLibrary::kMaxFiles)));
		QPushButton *withSubfolders = box.addButton(QStringLiteral("Include subfolders"), QMessageBox::AcceptRole);
		QPushButton *thisOnly = box.addButton(QStringLiteral("This folder only"), QMessageBox::AcceptRole);
		box.addButton(QMessageBox::Cancel);
		box.setDefaultButton(withSubfolders);
		box.exec();
		if (box.clickedButton() == withSubfolders)
			recursive = true;
		else if (box.clickedButton() == thisOnly)
			recursive = false;
		else
			return;
	}
	QString error;
	m_pendingFolderSelection = AssetLibrary::cleanPath(dir);
	if (!m_library->addFolder(dir, recursive, &error)) {
		m_pendingFolderSelection.clear();
		showError(this, QStringLiteral("Folder not added"), error);
	}
}

void AssetsPage::removeSelectedFolder()
{
	const QString path = selectedFolder();
	const LibraryFolder *f = path.isEmpty() ? nullptr : m_library->folder(path);
	if (!f)
		return;
	const int n = m_library->assetCountIn(path);
	const QString shown = QDir::toNativeSeparators(f->path);
	if (!confirm(this, QStringLiteral("Remove folder from library?"),
		     QStringLiteral("“%1” leaves the library with its %2 asset reference(s), including their tags, "
				    "favourites and notes.\n\nThe files stay where they are: nothing is deleted or changed "
				    "on disk.")
			     .arg(shown, QLocale().toString(n)),
		     QStringLiteral("Remove from library")))
		return;
	QString error;
	int removed = 0;
	if (!m_library->removeFolder(path, &removed, &error))
		showError(this, QStringLiteral("Folder not removed"), error);
	else
		notify(QStringLiteral("info"), QStringLiteral("Removed “%1” from the asset library. No files were touched.")
						       .arg(QDir(path).dirName()));
}

void AssetsPage::locateFolder(const QString &path)
{
	const LibraryFolder *f = m_library->folder(path);
	if (!f)
		return;
	const QString oldPath = f->path;
	const QString chosen = QFileDialog::getExistingDirectory(
		this, QStringLiteral("Where is “%1” now?").arg(f->name()), nearestExistingDir(oldPath + QStringLiteral("/x")),
		QFileDialog::ShowDirsOnly);
	if (chosen.isEmpty())
		return;
	const RelinkReport r = m_library->relinkFolder(oldPath, AssetLibrary::cleanPath(chosen));
	if (r.relinked == 0 && m_library->folder(oldPath)) {
		showError(this, QStringLiteral("Nothing relinked"),
			  QStringLiteral("None of the missing files from “%1” were found in “%2” at the same relative "
					 "paths.")
				  .arg(QDir::toNativeSeparators(oldPath), QDir::toNativeSeparators(chosen)));
		return;
	}
	m_pendingFolderSelection = AssetLibrary::cleanPath(chosen);
	rebuildFolders();
	m_library->rescanFolder(AssetLibrary::cleanPath(chosen));
	notify(QStringLiteral("info"),
	       r.notFound > 0 ? QStringLiteral("Relinked %1 file(s); %2 are still missing.").arg(r.relinked).arg(r.notFound)
			      : QStringLiteral("Relinked %1 file(s).").arg(r.relinked));
}

void AssetsPage::rescan()
{
	m_worker->forgetFailures();
	m_library->rescan();
	updateStatus();
}

void AssetsPage::addToScene()
{
	const Asset *a = currentAsset();
	if (!a || a->missing)
		return;
	const Asset asset = *a; // the library may change while a dialog is open
	engine::BroadcastEngine *engine = m_studio->engine();
	const SourcePlan plan = sourcePlanFor(asset);
	if (!engine || plan.typeId.isEmpty())
		return;
	if (!engine->isSourceTypeAvailable(plan.typeId)) {
		showError(this, QStringLiteral("Cannot add this file"),
			  QStringLiteral("The %1 source is not available in this build, so “%2” cannot be added.")
				  .arg(plan.typeLabel, asset.fileName()));
		return;
	}
	// The scene being edited: the preview in Studio Mode, otherwise Program.
	const QString scene = engine->editSceneUuid();
	if (scene.isEmpty()) {
		showError(this, QStringLiteral("No scene is open"),
			  QStringLiteral("Open or create a scene on the Broadcast page first."));
		return;
	}
	if ((asset.kind == AssetKind::Video || asset.kind == AssetKind::Audio) && engine->outputsActive() &&
	    engine->sourceOnProgram(scene) &&
	    !confirm(this, QStringLiteral("Add media while live?"),
		     QStringLiteral("You are streaming or recording. “%1” starts playing as soon as it is in the current "
				    "scene, and its sound goes out with the stream or recording.")
			     .arg(asset.fileName()),
		     QStringLiteral("Add and play"), false))
		return;
	if (asset.cloudOnly &&
	    !confirm(this, QStringLiteral("Add an online-only file?"),
		     QStringLiteral("“%1” is in cloud storage and not on this PC. When the scene uses it, Windows "
				    "downloads it first.")
			     .arg(asset.fileName()),
		     QStringLiteral("Add anyway"), false))
		return;

	QString base = QFileInfo(asset.path).completeBaseName().trimmed();
	if (base.isEmpty())
		base = asset.fileName();
	const QString name = engine->uniqueSourceName(base);
	QString error;
	const QString settings = QString::fromUtf8(QJsonDocument(plan.settings).toJson(QJsonDocument::Compact));
	const int64_t item = engine->addSource(scene, plan.typeId, name, settings, &error);
	if (item <= 0) {
		showError(this, QStringLiteral("“%1” was not added").arg(asset.fileName()),
			  error.isEmpty() ? QStringLiteral("The source could not be created.") : error);
		return;
	}
	// Larger than the canvas: fit it. Smaller pictures keep their own size.
	const engine::VideoConfig &video = m_studio->settings().profile().video;
	if (asset.kind != AssetKind::Overlay && asset.width > 0 && asset.height > 0 &&
	    (uint32_t(asset.width) > video.baseWidth || uint32_t(asset.height) > video.baseHeight))
		engine->fitItemToScreen(scene, item);
	engine->selectItem(scene, item);
	m_studio->markDirty();
	QString sceneName;
	for (const engine::SceneInfo &s : engine->scenes())
		if (s.uuid == scene)
			sceneName = s.name;
	notify(QStringLiteral("info"), sceneName.isEmpty()
					       ? QStringLiteral("Added “%1” to the current scene.").arg(name)
					       : QStringLiteral("Added “%1” to “%2”.").arg(name, sceneName));
}

void AssetsPage::showInExplorer(const QString &nativePath, bool select)
{
	if (nativePath.isEmpty())
		return;
	const QStringList args = select ? QStringList{QStringLiteral("/select,"), nativePath} : QStringList{nativePath};
	if (!QProcess::startDetached(QStringLiteral("explorer.exe"), args))
		showError(this, QStringLiteral("File Explorer did not open"),
			  QStringLiteral("The location is %1").arg(nativePath));
}

void AssetsPage::relinkCurrent()
{
	const Asset *a = currentAsset();
	if (!a)
		return;
	const Asset old = *a;
	QStringList filters;
	const QString ext = old.suffix();
	if (!ext.isEmpty())
		filters << QStringLiteral("%1 files (*.%2)").arg(ext.toUpper(), ext);
	filters << supportedFilter();
	const QString chosen = QFileDialog::getOpenFileName(this, QStringLiteral("Relink “%1”").arg(old.fileName()),
							    nearestExistingDir(old.path), filters.join(QStringLiteral(";;")));
	if (chosen.isEmpty())
		return;
	QString error;
	const QString newId = m_library->relink(old.id, chosen, &error);
	if (newId.isEmpty()) {
		showError(this, QStringLiteral("Not relinked"), error);
		return;
	}
	m_currentId = newId;
	offerFolderRelink(old.path, AssetLibrary::cleanPath(chosen));
	scheduleRequery();
	updateInspector();
}

void AssetsPage::offerFolderRelink(const QString &oldPath, const QString &newPath)
{
	// Same name in another place: the folder it was in may have moved as a
	// whole. Strip the path parts both share at the end to find both roots.
	const QStringList oldParts = oldPath.split(QLatin1Char('/'));
	const QStringList newParts = newPath.split(QLatin1Char('/'));
	int common = 0;
	while (common < oldParts.size() - 2 && common < newParts.size() - 2 &&
	       oldParts.at(oldParts.size() - 1 - common).compare(newParts.at(newParts.size() - 1 - common),
								  Qt::CaseInsensitive) == 0)
		++common;
	if (common == 0)
		return; // renamed file: nothing to infer
	const QString oldRoot = oldParts.mid(0, oldParts.size() - common).join(QLatin1Char('/'));
	const QString newRoot = newParts.mid(0, newParts.size() - common).join(QLatin1Char('/'));
	if (!oldRoot.contains(QLatin1Char('/')) || !newRoot.contains(QLatin1Char('/')))
		return; // never map a whole drive
	const QString prefix = AssetLibrary::normalizedKey(oldRoot) + QLatin1Char('/');
	QStringList targets;
	for (const Asset &x : m_library->assets())
		if (x.missing && AssetLibrary::normalizedKey(x.path).startsWith(prefix))
			targets.append(newRoot + x.path.mid(oldRoot.size()));
	if (targets.isEmpty())
		return;
	// Up to the library's 5000 files, possibly on a slow or network disk:
	// checked off the UI thread, and the offer is made when that is done
	// (UIA-5).
	const QPointer<AssetsPage> self(this);
	QThread *probe = QThread::create([self, targets, oldRoot, newRoot]() {
		int fixable = 0;
		for (const QString &t : targets)
			if (QFileInfo(t).isFile())
				++fixable;
		QMetaObject::invokeMethod(
			qApp,
			[self, fixable, oldRoot, newRoot]() {
				if (!self || fixable == 0)
					return;
				if (!confirm(self, QStringLiteral("Relink the other files too?"),
					     QStringLiteral("%1 other missing file(s) from “%2” were found at the same place in "
							    "“%3”. Relink them too? Nothing on disk changes.")
						     .arg(QLocale().toString(fixable), QDir::toNativeSeparators(oldRoot),
							  QDir::toNativeSeparators(newRoot)),
					     QStringLiteral("Relink %1 more").arg(QLocale().toString(fixable)), false) ||
				    !self)
					return;
				const RelinkReport r = self->m_library->relinkFolder(oldRoot, newRoot);
				self->notify(QStringLiteral("info"), QStringLiteral("Relinked %1 more file(s).").arg(r.relinked));
			},
			Qt::QueuedConnection);
	});
	connect(probe, &QThread::finished, probe, &QObject::deleteLater);
	probe->start(QThread::LowPriority);
}

void AssetsPage::relinkCurrentFolder()
{
	const Asset *a = currentAsset();
	if (!a)
		return;
	const Asset old = *a;
	const QString oldDir = old.path.left(old.path.lastIndexOf(QLatin1Char('/')));
	const QString chosen = QFileDialog::getExistingDirectory(
		this, QStringLiteral("Where is “%1” now?").arg(QDir(oldDir).dirName()), nearestExistingDir(old.path),
		QFileDialog::ShowDirsOnly);
	if (chosen.isEmpty())
		return;
	const QString newRoot = AssetLibrary::cleanPath(chosen);
	const QString oldRoot = m_library->detectRelinkRoot(old.id, newRoot);
	if (oldRoot.isEmpty()) {
		showError(this, QStringLiteral("Not found there"),
			  QStringLiteral("“%1” was not found in “%2” or at the same relative place below it.")
				  .arg(old.fileName(), QDir::toNativeSeparators(newRoot)));
		return;
	}
	const RelinkReport r = m_library->relinkFolder(oldRoot, newRoot);
	const QString newId = m_library->idForPath(newRoot + old.path.mid(oldRoot.size()));
	if (!newId.isEmpty())
		m_currentId = newId;
	notify(QStringLiteral("info"), r.notFound > 0 ? QStringLiteral("Relinked %1 file(s); %2 are still missing.")
								.arg(r.relinked)
								.arg(r.notFound)
						      : QStringLiteral("Relinked %1 file(s).").arg(r.relinked));
	scheduleRequery();
	updateInspector();
}

void AssetsPage::showAssetMenu(const QPoint &pos)
{
	const QModelIndex index = m_view->indexAt(pos);
	const Asset *a = index.isValid() ? m_model->assetAt(index.row()) : nullptr;
	if (!a)
		return;
	// The menu acts on the row under the cursor; it becomes the inspector's asset.
	QItemSelectionModel *sm = m_view->selectionModel();
	sm->setCurrentIndex(index, sm->isSelected(index) ? QItemSelectionModel::NoUpdate
							 : QItemSelectionModel::ClearAndSelect);
	const Asset asset = *a;
	QMenu menu(this);
	QAction *add = menu.addAction(icon(QStringLiteral("plus")), QStringLiteral("Add to current scene"));
	add->setEnabled(m_addToScene->isEnabled() && asset.id == m_currentId);
	QAction *favourite = menu.addAction(icon(QStringLiteral("star")), QStringLiteral("Favourite"));
	favourite->setCheckable(true);
	favourite->setChecked(asset.favorite);
	menu.addSeparator();
	QAction *show = menu.addAction(icon(QStringLiteral("folder")), QStringLiteral("Show in Explorer"));
	show->setEnabled(!asset.missing);
	QAction *copy = menu.addAction(QStringLiteral("Copy path"));
	QAction *relink = nullptr;
	if (asset.missing)
		relink = menu.addAction(icon(QStringLiteral("link")), QStringLiteral("Relink…"));
	QAction *chosen = menu.exec(m_view->viewport()->mapToGlobal(pos));
	if (!chosen)
		return;
	if (chosen == add)
		addToScene();
	else if (chosen == favourite)
		m_library->setFavorite(asset.id, favourite->isChecked());
	else if (chosen == show)
		showInExplorer(asset.nativePath(), true);
	else if (chosen == copy)
		QApplication::clipboard()->setText(asset.nativePath());
	else if (relink && chosen == relink)
		relinkCurrent();
}

void AssetsPage::showFolderMenu(const QPoint &pos)
{
	const QListWidgetItem *item = m_folderList->itemAt(pos);
	const QString path = item ? item->data(kPathRole).toString() : QString();
	const LibraryFolder *f = path.isEmpty() ? nullptr : m_library->folder(path);
	if (!f)
		return;
	const LibraryFolder folder = *f;
	QMenu menu(this);
	QAction *locate = nullptr;
	if (folder.missing)
		locate = menu.addAction(icon(QStringLiteral("link")), QStringLiteral("Locate folder…"));
	QAction *rescanOne = menu.addAction(icon(QStringLiteral("refresh")), QStringLiteral("Rescan"));
	QAction *show = menu.addAction(icon(QStringLiteral("folder")), QStringLiteral("Show in Explorer"));
	show->setEnabled(!folder.missing);
	menu.addSeparator();
	QAction *remove = menu.addAction(icon(QStringLiteral("trash")), QStringLiteral("Remove from library…"));
	QAction *chosen = menu.exec(m_folderList->viewport()->mapToGlobal(pos));
	if (!chosen)
		return;
	if (locate && chosen == locate) {
		locateFolder(folder.path);
	} else if (chosen == rescanOne) {
		m_worker->forgetFailures();
		m_library->rescanFolder(folder.path);
	} else if (chosen == show) {
		showInExplorer(QDir::toNativeSeparators(folder.path), false);
	} else if (chosen == remove) {
		for (int i = 0; i < m_folderList->count(); ++i)
			if (m_folderList->item(i)->data(kPathRole).toString() == folder.path)
				m_folderList->setCurrentRow(i);
		removeSelectedFolder();
	}
}

void AssetsPage::clearFilters()
{
	{
		const QSignalBlocker a(m_search);
		const QSignalBlocker b(m_filterList);
		const QSignalBlocker c(m_folderList);
		m_search->clear();
		m_filterList->setCurrentRow(0);
		m_folderList->setCurrentRow(0);
	}
	m_removeFolderButton->setEnabled(false);
	refreshCounts();
	requery(true);
}

// Visibility -----------------------------------------------------------------------------------------------

void AssetsPage::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	if (m_firstShow) {
		// Pick up files added, changed or removed since the last session.
		m_firstShow = false;
		m_library->rescan();
	}
	updateStatus();
	m_visibleTimer.start();
}

void AssetsPage::hideEvent(QHideEvent *event)
{
	QWidget::hideEvent(event);
	// Nothing keeps reading files for a page nobody looks at.
	m_visibleTimer.stop();
	m_worker->cancelAll();
	commitTags();
	commitNote();
	updateStatus();
}

} // namespace spindle::ui
