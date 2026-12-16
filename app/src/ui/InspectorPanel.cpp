// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/InspectorPanel.hpp"
#include "ui/FilterChain.hpp"

#include "app/Studio.hpp"
#include "ui/Icons.hpp"
#include "ui/Widgets.hpp"

#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <cmath>

namespace spindle::ui {

using namespace engine;

namespace {

QDoubleSpinBox *dspin(double min, double max, int decimals, const QString &suffix, QWidget *parent)
{
	auto *s = new QDoubleSpinBox(parent);
	s->setRange(min, max);
	s->setDecimals(decimals);
	s->setSuffix(suffix);
	s->setKeyboardTracking(false);
	s->setAccelerated(true);
	s->setMinimumWidth(80);
	return s;
}

QSpinBox *ispin(QWidget *parent)
{
	auto *s = new QSpinBox(parent);
	s->setRange(0, 16384);
	s->setSuffix(QStringLiteral(" px"));
	s->setKeyboardTracking(false);
	s->setAccelerated(true);
	s->setMinimumWidth(80);
	return s;
}

} // namespace

InspectorPanel::InspectorPanel(Studio *studio, QWidget *parent) : QFrame(parent), m_studio(studio)
{
	// Lives in the Broadcast side column, whose tab names it.
	setAccessibleName(QStringLiteral("Inspector"));
	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(6, 4, 6, 6);
	outer->setSpacing(8);

	m_stack = new QStackedWidget(this);
	outer->addWidget(m_stack, 1);

	// Nothing selected: details of the scene being edited, then what to do.
	auto *emptyScroll = new QScrollArea(m_stack);
	emptyScroll->setWidgetResizable(true);
	emptyScroll->setFrameShape(QFrame::NoFrame);
	auto *empty = new QWidget(emptyScroll);
	auto *emptyLay = new QVBoxLayout(empty);
	emptyLay->setContentsMargins(0, 4, 4, 0);
	emptyLay->setSpacing(6);
	m_sceneName = label(QString(), "SectionTitle", empty);
	m_sceneName->setWordWrap(true);
	m_sceneName->setTextFormat(Qt::PlainText);
	m_sceneStats = label(QString(), "Muted", empty);
	m_sceneStats->setWordWrap(true);
	m_sceneTransition = label(QString(), "Hint", empty);
	m_sceneTransition->setWordWrap(true);
	m_sceneTransition->setTextFormat(Qt::PlainText);
	m_sceneIssues = label(QString(), "Hint", empty);
	m_sceneIssues->setWordWrap(true);
	m_sceneIssues->setTextFormat(Qt::PlainText);
	setTone(m_sceneIssues, QStringLiteral("warn"));
	emptyLay->addWidget(m_sceneName);
	emptyLay->addWidget(m_sceneStats);
	emptyLay->addWidget(m_sceneTransition);
	emptyLay->addWidget(m_sceneIssues);
	emptyLay->addSpacing(6);
	m_emptyHint = label(QStringLiteral("Select a source in the list, or click it in the preview, to edit its "
					   "position, scale, rotation and crop."),
			    "Muted", empty);
	m_emptyHint->setWordWrap(true);
	emptyLay->addWidget(m_emptyHint);
	emptyLay->addSpacing(8);
	auto *addSource = button(QStringLiteral("Add a source…"), QString(), empty);
	addSource->setIcon(icon(QStringLiteral("plus")));
	auto *transitions = button(QStringLiteral("Transitions…"), QStringLiteral("ghost"), empty);
	transitions->setIcon(icon(QStringLiteral("transition")));
	transitions->setToolTip(QStringLiteral("Manage transitions and this scene's transition override"));
	m_sceneMissing = button(QStringLiteral("Missing media…"), QStringLiteral("ghost"), empty);
	m_sceneMissing->setIcon(icon(QStringLiteral("warning")));
	m_sceneMissing->setToolTip(QStringLiteral("Find and relink the files this collection cannot open"));
	auto *hide = button(QStringLiteral("Hide this column"), QStringLiteral("ghost"), empty);
	hide->setIcon(icon(QStringLiteral("panel-right")));
	hide->setToolTip(QStringLiteral("Gives the preview more room. Bring it back with the panel button above the "
					"preview."));
	emptyLay->addWidget(addSource, 0, Qt::AlignLeft);
	emptyLay->addWidget(transitions, 0, Qt::AlignLeft);
	emptyLay->addWidget(m_sceneMissing, 0, Qt::AlignLeft);
	emptyLay->addWidget(hide, 0, Qt::AlignLeft);
	emptyLay->addStretch(1);
	emptyScroll->setWidget(empty);
	connect(addSource, &QPushButton::clicked, this, &InspectorPanel::addSourceRequested);
	connect(transitions, &QPushButton::clicked, this, &InspectorPanel::manageTransitionsRequested);
	connect(m_sceneMissing, &QPushButton::clicked, this, &InspectorPanel::missingMediaRequested);
	connect(hide, &QPushButton::clicked, this, &InspectorPanel::hideRequested);
	m_stack->addWidget(emptyScroll);

	// Item editor.
	auto *scroll = new QScrollArea(m_stack);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	auto *editor = new QWidget(scroll);
	auto *lay = new QVBoxLayout(editor);
	lay->setContentsMargins(0, 4, 4, 0);
	lay->setSpacing(8);
	m_name = label(QString(), "SectionTitle", editor);
	m_name->setWordWrap(true);
	m_name->setTextFormat(Qt::PlainText);
	m_type = label(QString(), "Muted", editor);
	m_state = label(QString(), "Hint", editor);
	m_state->setWordWrap(true);
	lay->addWidget(m_name);
	lay->addWidget(m_type);
	lay->addWidget(m_state);

	// Imported web page waiting for review (never loaded automatically).
	m_review = panel(editor, "Card");
	auto *reviewLay = new QVBoxLayout(m_review);
	reviewLay->setContentsMargins(12, 10, 12, 10);
	reviewLay->setSpacing(6);
	auto *reviewTitle = label(QStringLiteral("Web page held for review"), "PanelTitle", m_review);
	setTone(reviewTitle, QStringLiteral("warn"));
	m_reviewText = label(QString(), "Hint", m_review);
	m_reviewText->setWordWrap(true);
	m_reviewText->setTextFormat(Qt::PlainText);
	m_allowPage = button(QStringLiteral("Load this page…"), QString(), m_review);
	reviewLay->addWidget(reviewTitle);
	reviewLay->addWidget(m_reviewText);
	reviewLay->addWidget(m_allowPage, 0, Qt::AlignLeft);
	m_review->hide();
	lay->addWidget(m_review);
	lay->addWidget(divider(editor));

	auto *grid = new QGridLayout;
	grid->setHorizontalSpacing(8);
	grid->setVerticalSpacing(6);
	int r = 0;
	auto row2 = [&](const QString &title, QWidget *a, QWidget *b) {
		auto *l = label(title, "Muted", editor);
		l->setBuddy(a);
		grid->addWidget(l, r, 0);
		grid->addWidget(a, r, 1);
		if (b)
			grid->addWidget(b, r, 2);
		++r;
	};
	m_posX = dspin(-100000, 100000, 1, QStringLiteral(" px"), editor);
	m_posY = dspin(-100000, 100000, 1, QStringLiteral(" px"), editor);
	m_posX->setAccessibleName(QStringLiteral("Position X"));
	m_posY->setAccessibleName(QStringLiteral("Position Y"));
	row2(QStringLiteral("&Position"), m_posX, m_posY);
	m_scaleX = dspin(-10000, 10000, 2, QStringLiteral(" %"), editor);
	m_scaleY = dspin(-10000, 10000, 2, QStringLiteral(" %"), editor);
	m_scaleX->setAccessibleName(QStringLiteral("Scale X"));
	m_scaleY->setAccessibleName(QStringLiteral("Scale Y"));
	row2(QStringLiteral("&Scale"), m_scaleX, m_scaleY);
	m_rotation = dspin(-360, 360, 1, QStringLiteral(" °"), editor);
	m_rotation->setAccessibleName(QStringLiteral("Rotation"));
	m_rotation->setWrapping(true);
	row2(QStringLiteral("&Rotation"), m_rotation, nullptr);
	m_cropL = ispin(editor);
	m_cropR = ispin(editor);
	m_cropT = ispin(editor);
	m_cropB = ispin(editor);
	m_cropL->setAccessibleName(QStringLiteral("Crop left"));
	m_cropR->setAccessibleName(QStringLiteral("Crop right"));
	m_cropT->setAccessibleName(QStringLiteral("Crop top"));
	m_cropB->setAccessibleName(QStringLiteral("Crop bottom"));
	row2(QStringLiteral("Crop &L / R"), m_cropL, m_cropR);
	row2(QStringLiteral("Crop &T / B"), m_cropT, m_cropB);
	grid->setColumnStretch(1, 1);
	grid->setColumnStretch(2, 1);
	lay->addLayout(grid);

	m_size = label(QString(), "Hint", editor);
	m_size->setWordWrap(true);
	lay->addWidget(m_size);
	auto *flags = new QHBoxLayout;
	flags->setSpacing(16);
	m_visible = new QCheckBox(QStringLiteral("Visible"), editor);
	m_visible->setToolTip(QStringLiteral("Show or hide this source in the scene (applies to the program now)"));
	m_locked = new QCheckBox(QStringLiteral("Locked"), editor);
	m_locked->setToolTip(QStringLiteral("Locked sources cannot be moved in the preview"));
	flags->addWidget(m_visible);
	flags->addWidget(m_locked);
	flags->addStretch(1);
	lay->addLayout(flags);
	m_lockedNote = label(QStringLiteral("Locked: unlock it to edit the transform."), "Hint", editor);
	m_lockedNote->setWordWrap(true);
	setTone(m_lockedNote, QStringLiteral("warn"));
	lay->addWidget(m_lockedNote);

	auto *buttons = new QGridLayout;
	buttons->setSpacing(6);
	m_fit = button(QStringLiteral("Fit to canvas"), QString(), editor);
	m_reset = button(QStringLiteral("Reset transform"), QString(), editor);
	m_props = button(QStringLiteral("Properties…"), QString(), editor);
	m_filters = button(QStringLiteral("Filters…"), QString(), editor);
	m_filters->setIcon(icon(QStringLiteral("filter")));
	m_filters->setToolTip(QStringLiteral("Video and audio filters of this source"));
	buttons->addWidget(m_fit, 0, 0);
	buttons->addWidget(m_reset, 0, 1);
	buttons->addWidget(m_props, 1, 0);
	buttons->addWidget(m_filters, 1, 1);
	lay->addLayout(buttons);
	lay->addStretch(1);
	scroll->setWidget(editor);
	m_stack->addWidget(scroll);

	for (QDoubleSpinBox *s : {m_posX, m_posY, m_scaleX, m_scaleY, m_rotation})
		connect(s, &QDoubleSpinBox::valueChanged, this, [this]() { apply(); });
	for (QSpinBox *s : {m_cropL, m_cropT, m_cropR, m_cropB})
		connect(s, &QSpinBox::valueChanged, this, [this]() { apply(); });
	connect(m_fit, &QPushButton::clicked, this, [this]() { m_studio->engine()->fitItemToScreen(m_scene, m_item); });
	connect(m_reset, &QPushButton::clicked, this,
		[this]() { m_studio->engine()->resetItemTransform(m_scene, m_item); });
	connect(m_allowPage, &QPushButton::clicked, this, [this]() {
		QString host;
		if (m_sourceUuid.isEmpty() || !m_studio->isHeldWebPage(m_sourceUuid, &host))
			return;
		if (!confirm(window(), QStringLiteral("Load imported web page"),
			     QStringLiteral("This browser source came from an OBS import. Its page on %1 has not been "
					    "opened yet.\n\nLoading it lets the page run scripts and play audio inside your "
					    "scenes, as it did in OBS. Load it now?")
				     .arg(host),
			     QStringLiteral("Load page"), false))
			return;
		QString err;
		if (!m_studio->allowHeldWebPage(m_sourceUuid, &err))
			showError(window(), QStringLiteral("Page not loaded"), err);
		reload();
	});
	connect(m_props, &QPushButton::clicked, this,
		[this]() { m_studio->engine()->openItemProperties(window(), m_scene, m_item); });
	connect(m_filters, &QPushButton::clicked, this, [this]() {
		if (m_sourceUuid.isEmpty())
			return;
		FilterChainDialog dlg(m_studio, m_sourceUuid, m_name->text(), m_hasAudio && !m_hasVideo, window());
		dlg.exec();
	});
	connect(m_visible, &QCheckBox::toggled, this, [this](bool on) {
		if (!m_updating && m_item)
			m_studio->engine()->setItemVisible(m_scene, m_item, on);
	});
	connect(m_locked, &QCheckBox::toggled, this, [this](bool on) {
		if (!m_updating && m_item) {
			m_studio->engine()->setItemLocked(m_scene, m_item, on);
			reload();
		}
	});

	BroadcastEngine *engine = m_studio->engine();
	connect(engine, &BroadcastEngine::selectionChanged, this, &InspectorPanel::onSelection);
	connect(engine, &BroadcastEngine::editSceneChanged, this, [this](const QString &uuid) { onSelection(uuid, 0); });
	// Scene details (nothing selected) and the live notes follow Program,
	// the scene list and the transition settings.
	auto details = [this]() {
		if (m_item == 0)
			reloadSceneDetails();
		else
			reload();
	};
	connect(engine, &BroadcastEngine::currentSceneChanged, this, details);
	connect(engine, &BroadcastEngine::programTransitionFinished, this, details);
	connect(engine, &BroadcastEngine::scenesChanged, this, details);
	connect(engine, &BroadcastEngine::transitionsChanged, this, details);
	connect(engine, &BroadcastEngine::collectionLoaded, this, details);
	connect(engine, &BroadcastEngine::missingAssetsChanged, this, details);
	connect(engine, &BroadcastEngine::itemTransformChanged, this, [this](const QString &scene, qint64 id) {
		if (scene == m_scene && id == m_item)
			reload();
	});
	connect(engine, &BroadcastEngine::sceneItemsChanged, this, [this](const QString &scene) {
		if (scene == m_scene)
			reload();
	});
	onSelection(engine->editSceneUuid(), engine->selectedItem());
}

void InspectorPanel::reloadSceneDetails()
{
	BroadcastEngine *engine = m_studio->engine();
	QString name;
	for (const SceneInfo &s : engine->scenes())
		if (s.uuid == m_scene)
			name = s.name;
	if (name.isEmpty()) {
		m_sceneName->setText(QStringLiteral("No scene"));
		m_sceneStats->setText(QStringLiteral("Add a scene in the scene list to start."));
		m_sceneTransition->hide();
		m_sceneIssues->hide();
		m_sceneMissing->hide();
		return;
	}
	const bool studio = engine->studioMode();
	const bool onProgram = engine->sourceOnProgram(m_scene);
	m_sceneName->setText(name);
	const QVector<SceneItemInfo> items = engine->sceneItems(m_scene);
	int hidden = 0;
	int missing = 0;
	int held = 0;
	int unavailable = 0;
	for (const SceneItemInfo &i : items) {
		if (!i.visible)
			hidden++;
		missing += i.missingFiles;
		if (i.unavailableType)
			unavailable++;
		if (i.typeId.startsWith(QLatin1String("browser_source")) && m_studio->isHeldWebPage(i.sourceUuid))
			held++;
	}
	QStringList stats;
	stats << (items.size() == 1 ? QStringLiteral("1 source") : QStringLiteral("%1 sources").arg(items.size()));
	if (hidden)
		stats << QStringLiteral("%1 hidden").arg(hidden);
	if (studio)
		stats << (onProgram ? QStringLiteral("on Program") : QStringLiteral("in Preview"));
	m_sceneStats->setText(stats.join(QStringLiteral(" · ")));

	int overrideMs = 0;
	const QString overrideName = engine->sceneTransitionOverride(m_scene, &overrideMs);
	if (overrideName.isEmpty())
		m_sceneTransition->setText(QStringLiteral("Switching to this scene uses the current transition (%1).")
						   .arg(engine->currentTransition()));
	else
		m_sceneTransition->setText(
			overrideMs > 0 ? QStringLiteral("Switching to this scene uses its override: %1, %2 ms.")
						 .arg(overrideName)
						 .arg(overrideMs)
				       : QStringLiteral("Switching to this scene uses its override: %1.").arg(overrideName));
	m_sceneTransition->show();

	QStringList issues;
	if (missing)
		issues << (missing == 1 ? QStringLiteral("1 missing file") : QStringLiteral("%1 missing files").arg(missing));
	if (held)
		issues << (held == 1 ? QStringLiteral("1 web page held for review")
				     : QStringLiteral("%1 web pages held for review").arg(held));
	if (unavailable)
		issues << QStringLiteral("%1 source(s) of a type this build does not load").arg(unavailable);
	m_sceneIssues->setText(issues.join(QStringLiteral(" · ")));
	m_sceneIssues->setVisible(!issues.isEmpty());
	m_sceneMissing->setVisible(missing > 0);
}

void InspectorPanel::onSelection(const QString &scene, qint64 itemId)
{
	m_scene = scene;
	m_item = itemId;
	reload();
}

void InspectorPanel::reload()
{
	BroadcastEngine *engine = m_studio->engine();
	ItemTransform t;
	if (m_item == 0 || !engine->itemTransform(m_scene, m_item, &t)) {
		m_item = 0;
		m_stack->setCurrentIndex(0);
		reloadSceneDetails();
		return;
	}
	SceneItemInfo info;
	for (const SceneItemInfo &i : engine->sceneItems(m_scene))
		if (i.id == m_item)
			info = i;

	m_updating = true;
	m_last = t;
	m_stack->setCurrentIndex(1);
	m_name->setText(info.name);
	m_type->setText(info.typeName);
	QStringList state;
	state << (info.visible ? QStringLiteral("Visible") : QStringLiteral("Hidden"));
	if (info.locked)
		state << QStringLiteral("Locked");
	if (info.missingFiles)
		state << QStringLiteral("%1 missing file(s)").arg(info.missingFiles);
	if (info.unavailableType)
		state << QStringLiteral("Type unavailable in this build");
	// Studio Mode: say what reaches Program now (a scene item's layout only
	// when its scene is on Program; a source's own settings wherever it is).
	if (engine->studioMode()) {
		if (engine->sourceOnProgram(m_scene))
			state << QStringLiteral("Scene on Program: changes are live");
		else if (engine->sourceOnProgram(info.sourceUuid))
			state << QStringLiteral("Also on Program: its settings, filters and audio change live");
	}
	m_state->setText(state.join(QStringLiteral(" · ")));
	m_sourceUuid = info.sourceUuid;
	m_hasAudio = info.hasAudio;
	m_hasVideo = info.hasVideo;
	m_visible->setChecked(info.visible);
	m_locked->setChecked(info.locked);
	QString heldHost;
	const bool held = info.typeId.startsWith(QLatin1String("browser_source")) &&
			  m_studio->isHeldWebPage(info.sourceUuid, &heldHost);
	if (held)
		m_reviewText->setText(QStringLiteral("Imported from OBS. The page on %1 stays blank until you choose to "
						     "load it.")
					      .arg(heldHost));
	m_review->setVisible(held);

	m_posX->setValue(t.posX);
	m_posY->setValue(t.posY);
	m_scaleX->setValue(t.scaleX * 100.0);
	m_scaleY->setValue(t.scaleY * 100.0);
	m_rotation->setValue(t.rotation);
	m_cropL->setValue(t.cropLeft);
	m_cropT->setValue(t.cropTop);
	m_cropR->setValue(t.cropRight);
	m_cropB->setValue(t.cropBottom);

	const int w = int(std::lround(std::max(0, int(t.sourceWidth) - t.cropLeft - t.cropRight) * std::abs(t.scaleX)));
	const int h = int(std::lround(std::max(0, int(t.sourceHeight) - t.cropTop - t.cropBottom) * std::abs(t.scaleY)));
	if (t.boundsType != 0)
		m_size->setText(QStringLiteral("Source %1 × %2 px · bounding box %3 × %4 px")
					.arg(t.sourceWidth)
					.arg(t.sourceHeight)
					.arg(t.boundsWidth, 0, 'f', 0)
					.arg(t.boundsHeight, 0, 'f', 0));
	else
		m_size->setText(QStringLiteral("Source %1 × %2 px · on canvas %3 × %4 px")
					.arg(t.sourceWidth)
					.arg(t.sourceHeight)
					.arg(w)
					.arg(h));

	const bool editable = !info.locked;
	for (QWidget *w2 : std::initializer_list<QWidget *>{m_posX, m_posY, m_scaleX, m_scaleY, m_rotation, m_cropL,
							      m_cropT, m_cropR, m_cropB, m_fit, m_reset})
		w2->setEnabled(editable);
	m_lockedNote->setVisible(!editable);
	m_props->setEnabled(true);
	m_updating = false;
}

void InspectorPanel::apply()
{
	if (m_updating || m_item == 0)
		return;
	ItemTransform t = m_last;
	t.posX = m_posX->value();
	t.posY = m_posY->value();
	t.scaleX = m_scaleX->value() / 100.0;
	t.scaleY = m_scaleY->value() / 100.0;
	t.rotation = m_rotation->value();
	t.cropLeft = m_cropL->value();
	t.cropTop = m_cropT->value();
	t.cropRight = m_cropR->value();
	t.cropBottom = m_cropB->value();
	if (m_studio->engine()->setItemTransform(m_scene, m_item, t))
		m_last = t;
}

} // namespace spindle::ui
