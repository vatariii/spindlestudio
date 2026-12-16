// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/ScenesPage.hpp"

#include "app/Studio.hpp"
#include "core/Paths.hpp"
#include "ui/Icons.hpp"
#include "ui/MigrationDialog.hpp"
#include "ui/RelinkDialog.hpp"
#include "ui/SceneStage.hpp"
#include "ui/Widgets.hpp"

#include <QButtonGroup>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QShowEvent>
#include <QTimer>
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
				    .arg(paths::forDisplay(paths::collectionsDir())),
			    "Muted", content);
	intro->setWordWrap(true);
	intro->setTextInteractionFlags(Qt::TextSelectableByMouse);
	lay->addWidget(intro);

	// Stage manager: the open collection's scenes.
	auto *stageCard = panel(content, "Card");
	auto *stageLay = new QVBoxLayout(stageCard);
	stageLay->setContentsMargins(16, 14, 16, 14);
	stageLay->setSpacing(10);
	auto *stageTop = new QHBoxLayout;
	stageTop->setSpacing(6);
	m_stageTitle = label(QStringLiteral("Scenes"), "PanelTitle", stageCard);
	m_stageTitle->setTextFormat(Qt::PlainText);
	stageTop->addWidget(m_stageTitle, 1);
	auto *viewGroup = new QButtonGroup(stageCard);
	viewGroup->setExclusive(true);
	auto viewButton = [&](const QString &text, const QString &iconName, const QString &tip) {
		auto *b = new QPushButton(icon(iconName), text, stageCard);
		b->setProperty("toggle", true);
		b->setCheckable(true);
		holdCheckedWidth(b);
		b->setToolTip(tip);
		b->setAccessibleName(QStringLiteral("Show scenes as %1").arg(text.toLower()));
		viewGroup->addButton(b);
		stageTop->addWidget(b);
		return b;
	};
	m_cardsButton = viewButton(QStringLiteral("Cards"), QStringLiteral("grid"),
				   QStringLiteral("Scene cards with counts, tally and badges"));
	m_listButton = viewButton(QStringLiteral("List"), QStringLiteral("list"),
				  QStringLiteral("One line per scene; easier with a keyboard or screen reader"));
	stageLay->addLayout(stageTop);

	auto *stageTools = new QHBoxLayout;
	stageTools->setSpacing(8);
	m_search = new QLineEdit(stageCard);
	m_search->setPlaceholderText(QStringLiteral("Find a scene"));
	m_search->setClearButtonEnabled(true);
	m_search->addAction(icon(QStringLiteral("search")), QLineEdit::LeadingPosition);
	m_search->setAccessibleName(QStringLiteral("Find a scene by name"));
	m_search->setMaximumWidth(340);
	m_search->setMinimumWidth(160);
	stageTools->addWidget(m_search, 1);
	stageTools->addStretch(0);
	auto *transitions = button(QStringLiteral("Manage transitions…"), QStringLiteral("ghost"), stageCard);
	transitions->setIcon(icon(QStringLiteral("transition")));
	transitions->setToolTip(QStringLiteral("Transitions, durations and each scene's own transition"));
	stageTools->addWidget(transitions);
	m_relink = button(QStringLiteral("Relink missing media…"), QString(), stageCard);
	m_relink->setIcon(icon(QStringLiteral("link")));
	stageTools->addWidget(m_relink);
	stageLay->addLayout(stageTools);

	m_stageHint = label(QString(), "Hint", stageCard);
	m_stageHint->setWordWrap(true);
	stageLay->addWidget(m_stageHint);
	m_stage = new SceneStageList(stageCard);
	m_stage->setContextMenuPolicy(Qt::CustomContextMenu);
	stageLay->addWidget(m_stage);
	m_stageEmpty = label(QString(), "Hint", stageCard);
	m_stageEmpty->setAlignment(Qt::AlignCenter);
	m_stageEmpty->setWordWrap(true);
	m_stageEmpty->setMinimumHeight(56);
	stageLay->addWidget(m_stageEmpty);
	m_stageAttention = label(QString(), "Hint", stageCard);
	m_stageAttention->setWordWrap(true);
	m_stageAttention->setTextFormat(Qt::PlainText);
	stageLay->addWidget(m_stageAttention);
	lay->addWidget(stageCard);

	m_stageTimer = new QTimer(this);
	m_stageTimer->setSingleShot(true);
	m_stageTimer->setInterval(60);
	connect(m_stageTimer, &QTimer::timeout, this, &ScenesPage::refreshStage);
	connect(m_search, &QLineEdit::textChanged, this, [this](const QString &text) {
		m_stage->setFilter(text);
		refreshStage();
	});
	connect(m_cardsButton, &QPushButton::clicked, this, [this]() { setSceneView(true); });
	connect(m_listButton, &QPushButton::clicked, this, [this]() { setSceneView(false); });
	connect(m_stage, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) { chooseScene(m_stage->row(item)); });
	connect(m_stage, &QWidget::customContextMenuRequested, this, &ScenesPage::showStageMenu);
	connect(transitions, &QPushButton::clicked, this,
		[this]() { emit openSettingsSection(QStringLiteral("transitions")); });
	connect(m_relink, &QPushButton::clicked, this, [this]() {
		RelinkDialog dlg(m_studio, window());
		applyDarkTitleBar(&dlg);
		dlg.exec();
		m_studio->engine()->rescanMissingAssets();
	});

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
	m_missing->setTextElideMode(Qt::ElideMiddle);
	m_missing->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	activeLay->addWidget(m_missing);
	m_keptTitle = label(QStringLiteral("Kept, not loaded"), "PanelTitle", activeCard);
	m_keptTitle->setToolTip(QStringLiteral("Sources, scene items and filters whose plugin is not available in this "
					       "build. They are saved back unchanged so nothing is lost."));
	activeLay->addWidget(m_keptTitle);
	m_kept = new QListWidget(activeCard);
	m_kept->setAccessibleName(QStringLiteral("Data kept unchanged because its type is not available"));
	m_kept->setMaximumHeight(140);
	m_kept->setTextElideMode(Qt::ElideMiddle);
	m_kept->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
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
	connect(engine, &BroadcastEngine::missingAssetsChanged, this, &ScenesPage::refreshDetails);
	// The stage follows everything a card shows; coalesced, and only built
	// while the page is on screen.
	for (auto signal : {&BroadcastEngine::scenesChanged, &BroadcastEngine::collectionLoaded,
			    &BroadcastEngine::transitionsChanged, &BroadcastEngine::missingAssetsChanged})
		connect(engine, signal, this, &ScenesPage::scheduleStage);
	connect(engine, &BroadcastEngine::sceneItemsChanged, this, &ScenesPage::scheduleStage);
	connect(engine, &BroadcastEngine::currentSceneChanged, this, &ScenesPage::scheduleStage);
	connect(engine, &BroadcastEngine::previewSceneChanged, this, &ScenesPage::scheduleStage);
	connect(engine, &BroadcastEngine::studioModeChanged, this, &ScenesPage::scheduleStage);
	setSceneView(studio->settings().workspace.sceneView != QLatin1String("list"));
	refresh();
}

void ScenesPage::showEvent(QShowEvent *event)
{
	QScrollArea::showEvent(event);
	// Files may have come back (or gone) since the collection loaded.
	m_studio->engine()->rescanMissingAssets();
	if (m_stageStale)
		refreshStage();
}

void ScenesPage::setSceneView(bool cards)
{
	m_cardsButton->setChecked(cards);
	m_listButton->setChecked(!cards);
	if (m_stage->cardView() != cards || m_stage->count() == 0)
		m_stage->setCardView(cards);
	const QString view = cards ? QStringLiteral("cards") : QStringLiteral("list");
	if (m_studio->settings().workspace.sceneView != view) {
		m_studio->settings().workspace.sceneView = view;
		m_studio->saveSettings();
	}
}

void ScenesPage::scheduleStage()
{
	m_stageStale = true;
	if (isVisible())
		m_stageTimer->start();
}

void ScenesPage::refreshStage()
{
	m_stageStale = false;
	BroadcastEngine *engine = m_studio->engine();
	const QString active = m_studio->activeCollection();
	m_stageTitle->setText(active.isEmpty() ? QStringLiteral("Scenes")
					       : QStringLiteral("Scenes in “%1”").arg(active));
	const QVector<SceneCard> cards = buildSceneCards(m_studio);
	m_stage->setCards(cards);
	const bool studio = engine->studioMode();
	m_stageHint->setText(studio ? QStringLiteral("Double-click a scene or press Enter to show it in Preview. "
						     "Transition sends it to Program.")
				    : QStringLiteral("Double-click a scene or press Enter to switch Program to it."));

	const int visible = m_stage->visibleCount();
	m_stage->setVisible(visible > 0);
	m_stageEmpty->setVisible(visible == 0);
	if (cards.isEmpty())
		m_stageEmpty->setText(active.isEmpty() ? QStringLiteral("No collection is open.")
						       : QStringLiteral("This collection has no scenes yet. Add one on the "
									"Broadcast page."));
	else if (visible == 0)
		m_stageEmpty->setText(QStringLiteral("No scene name contains “%1”.").arg(m_search->text().trimmed()));

	// What needs attention, collection-wide.
	int missing = 0, kept = 0, held = 0, scenesWithIssues = 0;
	for (const SceneCard &c : cards) {
		missing += c.missingFiles;
		kept += c.notLoaded;
		held += c.heldPages;
		if (c.missingFiles + c.notLoaded + c.heldPages > 0)
			++scenesWithIssues;
	}
	int transitionMissing = 0;
	const QVector<MissingAsset> assets = engine->missingAssets();
	for (const MissingAsset &m : assets)
		if (m.owner == MissingAsset::Owner::Transition)
			++transitionMissing;
	QStringList notes;
	if (missing > 0)
		notes << (missing == 1 ? QStringLiteral("1 missing file") : QStringLiteral("%1 missing files").arg(missing));
	if (transitionMissing > 0)
		notes << QStringLiteral("%1 for transitions").arg(transitionMissing);
	if (kept > 0)
		notes << QStringLiteral("%1 not loaded (plugin not available, kept unchanged)").arg(kept);
	if (held > 0)
		notes << (held == 1 ? QStringLiteral("1 web page held for review")
				    : QStringLiteral("%1 web pages held for review").arg(held));
	if (notes.isEmpty()) {
		m_stageAttention->setText(cards.isEmpty() ? QString() : QStringLiteral("Nothing needs attention."));
		setTone(m_stageAttention, QStringLiteral("ok"));
	} else {
		m_stageAttention->setText(
			QStringLiteral("Needs attention: %1%2.")
				.arg(notes.join(QStringLiteral(", ")))
				.arg(scenesWithIssues > 0 ? QStringLiteral(" in %1 scene%2").arg(scenesWithIssues).arg(
								     scenesWithIssues == 1 ? QString() : QStringLiteral("s"))
							  : QString()));
		setTone(m_stageAttention, QStringLiteral("warn"));
	}
	m_stageAttention->setVisible(!cards.isEmpty());
	m_relink->setEnabled(!assets.isEmpty());
	m_relink->setToolTip(assets.isEmpty() ? QStringLiteral("Nothing is missing in this collection")
					      : QStringLiteral("Find the %1 missing file(s) in a folder and relink them")
							.arg(assets.size()));
}

void ScenesPage::chooseScene(int row)
{
	const QString uuid = m_stage->uuidAt(row);
	if (uuid.isEmpty())
		return;
	m_studio->engine()->selectScene(uuid);
}

void ScenesPage::showStageMenu(const QPoint &pos)
{
	QListWidgetItem *item = m_stage->itemAt(pos);
	if (!item)
		return;
	const int row = m_stage->row(item);
	BroadcastEngine *engine = m_studio->engine();
	const bool studio = engine->studioMode();
	QMenu menu(this);
	QAction *choose = menu.addAction(studio ? QStringLiteral("Show in Preview")
						: QStringLiteral("Switch Program to this scene"));
	QAction *edit = menu.addAction(icon(QStringLiteral("broadcast")), QStringLiteral("Edit on the Broadcast page"));
	edit->setToolTip(studio ? QStringLiteral("Shows the scene in Preview and opens the Broadcast page")
				: QStringLiteral("Switches Program to the scene and opens the Broadcast page"));
	menu.addSeparator();
	QAction *transition = menu.addAction(icon(QStringLiteral("transition")), QStringLiteral("Scene transition…"));
	menu.setToolTipsVisible(true);
	QAction *picked = menu.exec(m_stage->viewport()->mapToGlobal(pos));
	if (picked == choose) {
		chooseScene(row);
	} else if (picked == edit) {
		chooseScene(row);
		emit pageRequested(QStringLiteral("broadcast"));
	} else if (picked == transition) {
		emit openSettingsSection(QStringLiteral("transitions"));
	}
}

RelinkDialog *ScenesPage::openRelink()
{
	auto *dlg = new RelinkDialog(m_studio, window());
	dlg->setAttribute(Qt::WA_DeleteOnClose);
	applyDarkTitleBar(dlg);
	dlg->show();
	return dlg;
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
	m_activePath->setText(active.isEmpty() ? QString() : paths::forDisplay(m_studio->collectionPath(active)));
	m_missing->clear();
	const QVector<MissingAsset> missing = engine->missingAssets();
	for (const MissingAsset &m : missing) {
		QString owner = m.sourceName;
		if (m.owner == MissingAsset::Owner::Filter)
			owner = QStringLiteral("%1 (filter “%2”)").arg(m.sourceName, m.filterName);
		else if (m.owner == MissingAsset::Owner::Transition)
			owner = QStringLiteral("Transition %1").arg(m.sourceName);
		auto *item = new QListWidgetItem(QStringLiteral("%1 — %2").arg(owner, paths::forDisplay(m.path)), m_missing);
		item->setToolTip(item->text());
	}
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
		m_kept->item(m_kept->count() - 1)->setToolTip(text);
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
