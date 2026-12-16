// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/BroadcastPage.hpp"

#include "app/Studio.hpp"
#include "ui/Icons.hpp"
#include "ui/InspectorPanel.hpp"
#include "ui/MixerPanel.hpp"
#include "ui/OutputBar.hpp"
#include "ui/ScenesPanel.hpp"
#include "ui/SourcesPanel.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QActionGroup>
#include <QComboBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedLayout>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace spindle::ui {

using namespace engine;

namespace {

// Column widths and mixer height of the two presets, in logical pixels.
struct PresetSizes {
	int left;
	int side;
	int mixer;
	bool showLeft;
	bool showSide;
	bool showMixer;
};

PresetSizes presetSizes(const QString &preset)
{
	if (preset == QLatin1String("compact"))
		return {232, 0, 150, true, false, true};
	return {276, 320, 214, true, true, true};
}

QFrame *vline(QWidget *parent)
{
	auto *f = new QFrame(parent);
	f->setObjectName(QStringLiteral("Divider"));
	f->setFixedWidth(1);
	f->setFixedHeight(20);
	return f;
}

} // namespace

BroadcastPage::BroadcastPage(Studio *studio, QWidget *parent) : QWidget(parent), m_studio(studio)
{
	auto *root = new QHBoxLayout(this);
	root->setContentsMargins(12, 12, 12, 10);
	root->setSpacing(0);

	m_hsplit = new QSplitter(Qt::Horizontal, this);
	m_hsplit->setChildrenCollapsible(false);
	root->addWidget(m_hsplit);

	// Left column: scenes over sources.
	m_leftColumn = new QWidget(m_hsplit);
	auto *leftLay = new QVBoxLayout(m_leftColumn);
	leftLay->setContentsMargins(0, 0, 0, 0);
	m_leftSplit = new QSplitter(Qt::Vertical, m_leftColumn);
	m_leftSplit->setChildrenCollapsible(false);
	m_scenes = new ScenesPanel(studio, m_leftSplit);
	m_sources = new SourcesPanel(studio, m_leftSplit);
	m_leftSplit->addWidget(m_scenes);
	m_leftSplit->addWidget(m_sources);
	m_leftSplit->setStretchFactor(0, 2);
	m_leftSplit->setStretchFactor(1, 3);
	leftLay->addWidget(m_leftSplit);
	// No fixed minimum: the panels' own headers (title plus tool buttons) set
	// it, so the splitter can never squeeze them into clipping at any scale.

	// Centre: editing toolbar, preview, mixer.
	m_vsplit = new QSplitter(Qt::Vertical, m_hsplit);
	m_vsplit->setChildrenCollapsible(false);
	auto *center = new QWidget(m_vsplit);
	auto *centerLay = new QVBoxLayout(center);
	centerLay->setContentsMargins(0, 0, 0, 0);
	centerLay->setSpacing(8);

	// The toolbar edits the preview and the scene switch only; recording and
	// streaming live in the studio header above every page.
	auto *toolbar = new QHBoxLayout;
	toolbar->setContentsMargins(0, 0, 0, 0);
	toolbar->setSpacing(6);
	m_leftToggle = toolButton(QStringLiteral("panel-left"), QStringLiteral("Show or hide scenes and sources"), center);
	m_leftToggle->setCheckable(true);
	toolbar->addWidget(m_leftToggle);
	toolbar->addSpacing(4);
	// The program scene's name is in the studio header above every page; the
	// toolbar does not repeat it (the preview's accessible name carries it).
	m_programLabel = label(QStringLiteral("Program"), "PanelTitle", center);
	toolbar->addWidget(m_programLabel);
	toolbar->addSpacing(4);
	m_studioToggle = button(QStringLiteral("Studio Mode"), QStringLiteral("ghost"), center);
	m_studioToggle->setProperty("toggle", true);
	m_studioToggle->setCheckable(true);
	m_studioToggle->setAccessibleName(QStringLiteral("Studio Mode"));
	m_studioToggle->setToolTip(QStringLiteral("Prepare a scene in Preview, then put it on Program with Transition. "
						  "Turning Studio Mode off leaves Program as it is."));
	holdCheckedWidth(m_studioToggle);
	toolbar->addWidget(m_studioToggle);
	toolbar->addStretch(1);
	m_toolbar = toolbar;
	m_canvasLabel = label(QString(), "ReadoutMuted", center);
	m_canvasLabel->setToolTip(QStringLiteral("Program canvas. Resizing panels only rescales the preview; the canvas "
						 "never changes."));
	m_canvasLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
	toolbar->addWidget(m_canvasLabel);
	// In a narrow centre column the canvas readout gives way (fitToolbar).
	center->installEventFilter(this);
	m_center = center;
	toolbar->addSpacing(6);
	m_toolGroup = new QWidget(center);
	m_toolGroup->setObjectName(QStringLiteral("PreviewToolGroup"));
	auto *groupLay = new QHBoxLayout(m_toolGroup);
	groupLay->setContentsMargins(0, 0, 0, 0);
	groupLay->setSpacing(6);
	m_groupLead = vline(m_toolGroup);
	groupLay->addWidget(m_groupLead);

	auto *transIcon = new QLabel(center);
	transIcon->setPixmap(icon(QStringLiteral("transition")).pixmap(QSize(18, 18)));
	transIcon->setToolTip(QStringLiteral("Scene transition"));
	groupLay->addWidget(transIcon);
	m_transition = new QComboBox(center);
	m_transition->setAccessibleName(QStringLiteral("Scene transition"));
	m_transition->setToolTip(QStringLiteral("Transition used when you switch scenes. A scene can override it."));
	m_transition->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_transition->setMinimumContentsLength(10);
	m_transition->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	groupLay->addWidget(m_transition);
	m_transitionMs = new QSpinBox(center);
	m_transitionMs->setRange(50, 20000);
	m_transitionMs->setSingleStep(50);
	m_transitionMs->setSuffix(QStringLiteral(" ms"));
	m_transitionMs->setKeyboardTracking(false);
	m_transitionMs->setAccessibleName(QStringLiteral("Transition duration"));
	m_transitionMs->setMaximumWidth(96);
	groupLay->addWidget(m_transitionMs);
	m_transitionMenu = toolButton(QStringLiteral("more"), QStringLiteral("Transition options"), center);
	m_transitionMenu->setPopupMode(QToolButton::InstantPopup);
	auto *tmenu = new QMenu(m_transitionMenu);
	QAction *tprops = tmenu->addAction(icon(QStringLiteral("settings")), QStringLiteral("Transition properties…"));
	QAction *tmanage = tmenu->addAction(icon(QStringLiteral("transition")), QStringLiteral("Manage transitions…"));
	m_transitionMenu->setMenu(tmenu);
	connect(tmenu, &QMenu::aboutToShow, this, [this, tprops]() {
		const QString cur = m_studio->engine()->currentTransition();
		bool configurable = false;
		for (const TransitionInfo &t : m_studio->engine()->transitions())
			if (t.name == cur)
				configurable = t.configurable;
		tprops->setEnabled(configurable);
		tprops->setText(configurable ? QStringLiteral("Properties of %1…").arg(cur)
					     : QStringLiteral("%1 has no properties").arg(cur));
	});
	connect(tprops, &QAction::triggered, this, [this]() {
		m_studio->engine()->openTransitionProperties(this, m_studio->engine()->currentTransition());
	});
	connect(tmanage, &QAction::triggered, this,
		[this]() { emit openSettingsSection(QStringLiteral("transitions")); });
	groupLay->addWidget(m_transitionMenu);
	groupLay->addWidget(vline(m_toolGroup));

	m_zoom = new QComboBox(center);
	m_zoom->addItem(QStringLiteral("Fit"), QStringLiteral("fit"));
	m_zoom->addItem(QStringLiteral("50 %"), QStringLiteral("50"));
	m_zoom->addItem(QStringLiteral("100 %"), QStringLiteral("100"));
	m_zoom->addItem(QStringLiteral("200 %"), QStringLiteral("200"));
	m_zoom->setAccessibleName(QStringLiteral("Preview zoom"));
	m_zoom->setSizeAdjustPolicy(QComboBox::AdjustToContents);
	m_zoom->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	m_zoom->setToolTip(QStringLiteral("Preview zoom (preview only). Middle-drag pans when zoomed."));
	groupLay->addWidget(m_zoom);
	m_safe = toolButton(QStringLiteral("safe"), QStringLiteral("Safe-area guides (preview only, never recorded)"), center);
	m_safe->setCheckable(true);
	groupLay->addWidget(m_safe);
	m_previewToggle = toolButton(QStringLiteral("preview-off"), QStringLiteral("Pause the preview to save GPU time"), center);
	m_previewToggle->setCheckable(true);
	groupLay->addWidget(m_previewToggle);
	m_groupTail = vline(m_toolGroup);
	groupLay->addWidget(m_groupTail);
	toolbar->addWidget(m_toolGroup);
	m_mixerToggle = toolButton(QStringLiteral("panel-bottom"), QStringLiteral("Show or hide the mixer"), center);
	m_mixerToggle->setCheckable(true);
	toolbar->addWidget(m_mixerToggle);
	m_sideToggle = toolButton(QStringLiteral("panel-right"), QStringLiteral("Show or hide the inspector and docks"), center);
	m_sideToggle->setCheckable(true);
	toolbar->addWidget(m_sideToggle);
	m_layoutButton = toolButton(QStringLiteral("layout"), QStringLiteral("Workspace layout"), center);
	m_layoutButton->setPopupMode(QToolButton::InstantPopup);
	auto *menu = new QMenu(m_layoutButton);
	auto *group = new QActionGroup(menu);
	QAction *focused = menu->addAction(QStringLiteral("Broadcast focused"));
	focused->setToolTip(QStringLiteral("Scenes, sources, inspector and mixer all visible"));
	QAction *compact = menu->addAction(QStringLiteral("Compact (monitor-friendly)"));
	compact->setToolTip(QStringLiteral("Largest preview: inspector hidden, slimmer columns, short mixer"));
	for (QAction *a : {focused, compact}) {
		a->setCheckable(true);
		group->addAction(a);
	}
	menu->addSeparator();
	QAction *reset = menu->addAction(icon(QStringLiteral("reset")), QStringLiteral("Reset layout"));
	menu->addSeparator();
	QAction *detachNote = menu->addAction(QStringLiteral("Panels cannot be detached in this version"));
	detachNote->setEnabled(false);
	m_layoutButton->setMenu(menu);
	connect(menu, &QMenu::aboutToShow, this, [this, focused, compact]() {
		focused->setChecked(m_preset == QLatin1String("focused"));
		compact->setChecked(m_preset == QLatin1String("compact"));
	});
	connect(focused, &QAction::triggered, this, [this]() { applyPreset(QStringLiteral("focused")); });
	connect(compact, &QAction::triggered, this, [this]() { applyPreset(QStringLiteral("compact")); });
	connect(reset, &QAction::triggered, this, &BroadcastPage::resetLayout);
	toolbar->addWidget(m_layoutButton);
	centerLay->addLayout(toolbar);
	// A narrow centre column puts the transition and view controls here (fitToolbar).
	m_toolRow2 = new QHBoxLayout;
	m_toolRow2->setContentsMargins(0, 0, 0, 0);
	m_toolRow2->setSpacing(6);
	m_toolRow2->addStretch(1);
	centerLay->addLayout(m_toolRow2);

	// Preview area: the program display and, in Studio Mode, the preview
	// display with the transition controls between them (or between the rows
	// when the column is too narrow for two displays side by side).
	m_previewArea = new QWidget(center);
	m_previewBox = new QBoxLayout(QBoxLayout::LeftToRight, m_previewArea);
	m_previewBox->setContentsMargins(0, 0, 0, 0);
	m_previewBox->setSpacing(8);
	m_previewArea->installEventFilter(this);

	auto captionRow = [](QWidget *parent, const QString &title, QLabel **name, QLabel **state) {
		auto *row = new QWidget(parent);
		auto *rowLay = new QHBoxLayout(row);
		rowLay->setContentsMargins(2, 0, 2, 0);
		rowLay->setSpacing(6);
		rowLay->addWidget(label(title, "PanelTitle", row));
		*name = elidedLabel(QString(), row);
		(*name)->setObjectName(QStringLiteral("Muted"));
		rowLay->addWidget(*name, 1);
		*state = chip(QString(), QStringLiteral("live"), row);
		(*state)->hide();
		rowLay->addWidget(*state);
		return row;
	};

	m_studioColumn = new QWidget(m_previewArea);
	auto *studioLay = new QVBoxLayout(m_studioColumn);
	studioLay->setContentsMargins(0, 0, 0, 0);
	studioLay->setSpacing(4);
	studioLay->addWidget(captionRow(m_studioColumn, QStringLiteral("Preview"), &m_previewSceneName, &m_previewState));
	m_studioFrame = new QFrame(m_studioColumn);
	m_studioFrame->setObjectName(QStringLiteral("PreviewFrame"));
	m_studioFrame->setMinimumSize(160, 90);
	m_studioFrame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	m_studioStack = new QStackedLayout(m_studioFrame);
	m_studioStack->setContentsMargins(1, 1, 1, 1);
	m_studioPaused = label(QStringLiteral("Preview paused to save GPU time."), "Muted", m_studioFrame);
	m_studioPaused->setAlignment(Qt::AlignCenter);
	m_studioPaused->setWordWrap(true);
	m_studioStack->addWidget(m_studioPaused);
	studioLay->addWidget(m_studioFrame, 1);
	m_studioColumn->hide();
	m_previewBox->addWidget(m_studioColumn, 1);

	m_transitionColumn = new QWidget(m_previewArea);
	m_transitionBox = new QBoxLayout(QBoxLayout::TopToBottom, m_transitionColumn);
	m_transitionBox->setContentsMargins(0, 0, 0, 0);
	m_transitionBox->setSpacing(6);
	m_transitionGo = button(QStringLiteral("Transition"), QStringLiteral("primary"), m_transitionColumn);
	{
		// Dark on the lilac fill; light grey when there is nothing to commit.
		QIcon go;
		go.addPixmap(icon(QStringLiteral("transition"), theme::onAccent).pixmap(QSize(36, 36)), QIcon::Normal);
		go.addPixmap(icon(QStringLiteral("transition"), theme::text2).pixmap(QSize(36, 36)), QIcon::Disabled);
		m_transitionGo->setIcon(go);
	}
	m_transitionGo->setAccessibleName(QStringLiteral("Transition Preview to Program"));
	m_cutGo = button(QStringLiteral("Cut"), QString(), m_transitionColumn);
	m_cutGo->setAccessibleName(QStringLiteral("Cut Preview to Program"));
	m_cutGo->setToolTip(QStringLiteral("Put the preview scene on Program at once, without the transition"));
	m_transitionNote = label(QString(), "Hint", m_transitionColumn);
	m_transitionNote->setWordWrap(true);
	m_transitionNote->setAlignment(Qt::AlignCenter);
	m_transitionNote->setTextFormat(Qt::PlainText);
	m_transitionBox->addStretch(1);
	m_transitionBox->addWidget(m_transitionGo);
	m_transitionBox->addWidget(m_cutGo);
	m_transitionBox->addWidget(m_transitionNote);
	m_transitionBox->addStretch(1);
	m_transitionColumn->hide();
	m_previewBox->addWidget(m_transitionColumn, 0);

	auto *programColumn = new QWidget(m_previewArea);
	auto *programLay = new QVBoxLayout(programColumn);
	programLay->setContentsMargins(0, 0, 0, 0);
	programLay->setSpacing(4);
	m_programCaption = captionRow(programColumn, QStringLiteral("Program"), &m_programSceneName, &m_programState);
	m_programCaption->hide();
	programLay->addWidget(m_programCaption);

	m_previewFrame = new QFrame(programColumn);
	m_previewFrame->setObjectName(QStringLiteral("PreviewFrame"));
	m_previewFrame->setMinimumSize(320, 180);
	m_previewFrame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	m_previewStack = new QStackedLayout(m_previewFrame);
	m_previewStack->setContentsMargins(1, 1, 1, 1);
	m_preview = studio->engine()->createProgramPreview(m_previewFrame);
	QWidget *previewWidget = m_preview->widget();
	previewWidget->setAccessibleName(QStringLiteral("Program preview"));
	previewWidget->setAccessibleDescription(QStringLiteral(
		"Click a source to select it, drag to move it, arrow keys nudge it, Escape clears the selection."));
	previewWidget->setFocusPolicy(Qt::StrongFocus);
	previewWidget->installEventFilter(this);
	m_previewStack->addWidget(previewWidget);
	m_previewPaused = label(QStringLiteral("Preview paused to save GPU time.\nRecording, streaming and audio are not "
					       "affected."),
				"Muted", m_previewFrame);
	m_previewPaused->setAlignment(Qt::AlignCenter);
	m_previewStack->addWidget(m_previewPaused);
	programLay->addWidget(m_previewFrame, 1);
	m_previewBox->addWidget(programColumn, 1);
	centerLay->addWidget(m_previewArea, 1);

	m_mixer = new MixerPanel(studio, m_vsplit);
	m_vsplit->addWidget(center);
	m_vsplit->addWidget(m_mixer);
	m_vsplit->setStretchFactor(0, 4);
	m_vsplit->setStretchFactor(1, 1);

	// Side column: the inspector first, then docks added by the window.
	m_sideColumn = new QFrame(m_hsplit);
	m_sideColumn->setObjectName(QStringLiteral("Panel"));
	auto *sideLay = new QVBoxLayout(m_sideColumn);
	sideLay->setContentsMargins(6, 8, 6, 6);
	sideLay->setSpacing(0);
	m_side = new QTabWidget(m_sideColumn);
	m_side->setDocumentMode(true);
	m_side->setUsesScrollButtons(false);
	m_inspector = new InspectorPanel(studio, m_side);
	m_side->addTab(m_inspector, QStringLiteral("Inspector"));
	m_sideKeys << QStringLiteral("inspector");
	sideLay->addWidget(m_side);
	m_sideColumn->setMinimumWidth(260);

	m_hsplit->addWidget(m_leftColumn);
	m_hsplit->addWidget(m_vsplit);
	m_hsplit->addWidget(m_sideColumn);
	m_hsplit->setStretchFactor(0, 0);
	m_hsplit->setStretchFactor(1, 1);
	m_hsplit->setStretchFactor(2, 0);
	m_hsplit->setSizes({276, 1000, 320});
	m_vsplit->setSizes({700, 214});
	// A narrow window hides an outer column instead of clipping (fitColumns).
	m_hsplit->installEventFilter(this);

	connect(m_zoom, &QComboBox::currentIndexChanged, this, [this]() {
		const QString z = m_zoom->currentData().toString();
		const float zoom = z == QLatin1String("fit") ? 0.0f : z.toFloat() / 100.0f;
		m_preview->setZoom(zoom);
		if (m_studioPreview)
			m_studioPreview->setZoom(zoom);
		m_studio->settings().workspace.previewZoom = z;
	});
	connect(m_safe, &QToolButton::toggled, this, [this](bool on) {
		m_preview->setSafeAreas(on);
		if (m_studioPreview)
			m_studioPreview->setSafeAreas(on);
		m_studio->settings().workspace.safeAreas = on;
	});
	connect(m_previewToggle, &QToolButton::toggled, this, [this](bool paused) { setPreviewEnabled(!paused); });
	connect(m_leftToggle, &QToolButton::toggled, this, [this](bool on) {
		setPanelVisible(QStringLiteral("left"), on);
		markCustom();
	});
	connect(m_sideToggle, &QToolButton::toggled, this, [this](bool on) {
		setPanelVisible(QStringLiteral("side"), on);
		markCustom();
	});
	connect(m_mixerToggle, &QToolButton::toggled, this, [this](bool on) {
		setPanelVisible(QStringLiteral("mixer"), on);
		markCustom();
	});
	connect(m_hsplit, &QSplitter::splitterMoved, this, &BroadcastPage::markCustom);
	connect(m_vsplit, &QSplitter::splitterMoved, this, &BroadcastPage::markCustom);
	connect(m_side, &QTabWidget::currentChanged, this, [this](int index) {
		if (index >= 0 && index < m_sideKeys.size())
			m_studio->settings().workspace.broadcastSideTab = m_sideKeys.at(index);
	});
	connect(m_inspector, &InspectorPanel::addSourceRequested, this, [this]() {
		setPanelVisible(QStringLiteral("left"), true);
		m_sources->showAddMenu();
	});
	connect(m_inspector, &InspectorPanel::manageTransitionsRequested, this,
		[this]() { emit openSettingsSection(QStringLiteral("transitions")); });
	connect(m_inspector, &InspectorPanel::missingMediaRequested, this,
		[this]() { emit pageRequested(QStringLiteral("scenes")); });
	connect(m_inspector, &InspectorPanel::hideRequested, this, [this]() {
		setPanelVisible(QStringLiteral("side"), false);
		markCustom();
	});
	// Selecting a source brings the inspector forward.
	connect(studio->engine(), &BroadcastEngine::selectionChanged, this,
		[this]() { showSideTab(QStringLiteral("inspector")); });

	connect(m_transition, &QComboBox::activated, this, &BroadcastPage::applyTransitionFromToolbar);
	connect(m_transitionMs, &QSpinBox::valueChanged, this, &BroadcastPage::applyTransitionFromToolbar);
	connect(studio->engine(), &BroadcastEngine::transitionsChanged, this, &BroadcastPage::loadTransition);
	connect(studio, &Studio::profileChanged, this, &BroadcastPage::updateSceneTitle);

	BroadcastEngine *engine = studio->engine();
	connect(engine, &BroadcastEngine::currentSceneChanged, this, &BroadcastPage::updateSceneTitle);
	connect(engine, &BroadcastEngine::scenesChanged, this, &BroadcastPage::updateSceneTitle);
	connect(engine, &BroadcastEngine::videoConfigChanged, this, &BroadcastPage::updateSceneTitle);

	connect(m_studioToggle, &QPushButton::toggled, this, &BroadcastPage::setStudioMode);
	connect(m_transitionGo, &QPushButton::clicked, this, [this]() { commitPreview(false); });
	connect(m_cutGo, &QPushButton::clicked, this, [this]() { commitPreview(true); });
	connect(engine, &BroadcastEngine::studioModeChanged, this, &BroadcastPage::applyStudioLayout);
	connect(engine, &BroadcastEngine::previewSceneChanged, this, &BroadcastPage::updateStudioState);
	connect(engine, &BroadcastEngine::currentSceneChanged, this, &BroadcastPage::updateStudioState);
	connect(engine, &BroadcastEngine::programTransitionFinished, this, &BroadcastPage::updateStudioState);
	connect(engine, &BroadcastEngine::scenesChanged, this, &BroadcastPage::updateStudioState);
	connect(engine, &BroadcastEngine::transitionsChanged, this, &BroadcastPage::updateStudioState);
	connect(engine, &BroadcastEngine::streamingStatusChanged, this, &BroadcastPage::updateStudioState);
	connect(engine, &BroadcastEngine::recordingStatusChanged, this, &BroadcastPage::updateStudioState);
	connect(engine, &BroadcastEngine::videoConfigChanged, this, &BroadcastPage::orientPreviews);
	updateSceneTitle();
	loadTransition();
	syncToggles();
	applyStudioLayout();
}

bool BroadcastPage::studioMode() const
{
	return m_studio->engine()->studioMode();
}

QWidget *BroadcastPage::studioPreviewWidget() const
{
	return m_studioPreview ? m_studioPreview->widget() : nullptr;
}

void BroadcastPage::setStudioMode(bool on)
{
	m_studio->settings().workspace.studioMode = on;
	if (m_studio->engine()->studioMode() != on)
		m_studio->engine()->setStudioMode(on); // studioModeChanged lays the page out
	else
		applyStudioLayout();
}

// Follows the engine: Studio Mode can also change from a hotkey.
void BroadcastPage::applyStudioLayout()
{
	BroadcastEngine *engine = m_studio->engine();
	const bool on = engine->studioMode();
	{
		const QSignalBlocker block(m_studioToggle);
		m_studioToggle->setChecked(on);
	}
	m_studio->settings().workspace.studioMode = on;
	if (on && !m_studioPreview) {
		m_studioPreview = engine->createStudioPreview(m_studioFrame);
		QWidget *w = m_studioPreview->widget();
		w->setFocusPolicy(Qt::StrongFocus);
		w->installEventFilter(this);
		m_studioStack->addWidget(w);
		const QString z = m_zoom->currentData().toString();
		m_studioPreview->setZoom(z == QLatin1String("fit") ? 0.0f : z.toFloat() / 100.0f);
		m_studioPreview->setSafeAreas(m_safe->isChecked());
	} else if (!on && m_studioPreview) {
		// The display goes with the widget: nothing draws the preview scene
		// while Studio Mode is off.
		QWidget *w = m_studioPreview->widget();
		m_studioStack->removeWidget(w);
		m_studioPreview = nullptr;
		delete w;
	}
	const bool rendering = m_preview->renderingEnabled();
	if (m_studioPreview) {
		m_studioPreview->setRenderingEnabled(rendering);
		m_studioStack->setCurrentWidget(rendering ? m_studioPreview->widget() : static_cast<QWidget *>(m_studioPaused));
	}
	m_studioColumn->setVisible(on);
	m_transitionColumn->setVisible(on);
	m_programCaption->setVisible(on);
	m_programLabel->setVisible(!on);
	m_previewFrame->setMinimumSize(on ? QSize(160, 90) : QSize(320, 180));
	if (QWidget *w = previewWidget()) {
		// Read-only in Studio Mode: no tab stop that does nothing.
		w->setFocusPolicy(on ? Qt::NoFocus : Qt::StrongFocus);
		w->setAccessibleDescription(
			on ? QStringLiteral("Read-only while Studio Mode is on: what the stream and the recording show.")
			   : QStringLiteral("Click a source to select it, drag to move it, arrow keys nudge it, Escape "
					    "clears the selection."));
	}
	orientPreviews();
	updateStudioState();
	updateSceneTitle();
}

void BroadcastPage::updateStudioState()
{
	BroadcastEngine *engine = m_studio->engine();
	if (!engine->studioMode())
		return;
	const QVector<SceneInfo> scenes = engine->scenes();
	auto nameOf = [&scenes](const QString &uuid) {
		for (const SceneInfo &s : scenes)
			if (s.uuid == uuid)
				return s.name;
		return QString();
	};
	const QString preview = engine->previewSceneUuid();
	const QString program = engine->currentSceneUuid();
	const QString previewName = nameOf(preview);
	const QString programName = nameOf(program);
	setElidedText(m_previewSceneName, previewName.isEmpty() ? QStringLiteral("no scene") : previewName);
	setElidedText(m_programSceneName, programName.isEmpty() ? QStringLiteral("no scene") : programName);
	if (m_studioPreview)
		m_studioPreview->widget()->setAccessibleName(QStringLiteral("Preview: %1").arg(previewName));

	// Preview tally: a scene that is on Program (the same scene, or nested in
	// it) changes on the stream and the recording as it is edited.
	const bool previewLive = !preview.isEmpty() && engine->sourceOnProgram(preview);
	m_previewState->setVisible(previewLive);
	if (previewLive) {
		m_previewState->setText(QStringLiteral("Edits are live"));
		setTone(m_previewState, QStringLiteral("warn"));
		m_previewState->setToolTip(
			preview == program
				? QStringLiteral("Preview and Program show the same scene, so every change shows on the "
						 "stream and the recording now.")
				: QStringLiteral("This scene is part of Program (nested in it), so changes to it show on the "
						 "stream and the recording now."));
	}

	// Program tally: what the outputs are doing with it.
	const StreamPhase sp = engine->streamingStatus().phase;
	const OutputPhase rp = engine->recordingStatus().phase;
	const bool streaming = sp == StreamPhase::Connecting || sp == StreamPhase::Live ||
			       sp == StreamPhase::Reconnecting || sp == StreamPhase::Stopping;
	const bool recording = rp == OutputPhase::Starting || rp == OutputPhase::Active || rp == OutputPhase::Stopping;
	m_programState->setVisible(streaming || recording);
	if (streaming || recording) {
		m_programState->setText(streaming && recording ? QStringLiteral("On air · Recording")
					: streaming		       ? QStringLiteral("On air")
								       : QStringLiteral("Recording"));
		setTone(m_programState, streaming ? QStringLiteral("live") : QStringLiteral("rec"));
	}

	// The transition a commit would use: the preview scene's override wins.
	int overrideMs = 0;
	const QString overrideName = preview.isEmpty() ? QString() : engine->sceneTransitionOverride(preview, &overrideMs);
	const QString name = overrideName.isEmpty() ? engine->currentTransition() : overrideName;
	TransitionInfo info;
	for (const TransitionInfo &t : engine->transitions())
		if (t.name == name)
			info = t;
	const int ms = !overrideName.isEmpty() && overrideMs > 0 ? overrideMs : engine->transitionDurationMs();
	QString note = info.fixedDuration ? name : QStringLiteral("%1 · %2 ms").arg(name, QString::number(ms));
	if (!overrideName.isEmpty())
		note += QStringLiteral("\nscene override");
	if (info.mediaMissing)
		note += QStringLiteral("\nmedia missing: cuts");
	m_transitionNote->setText(note);

	const bool can = !preview.isEmpty() && preview != program;
	m_transitionGo->setEnabled(can);
	m_cutGo->setEnabled(can);
	const QString why = preview.isEmpty() ? QStringLiteral("There is no preview scene.")
					      : QStringLiteral("Preview and Program show the same scene. Choose another "
							       "scene to prepare it.");
	m_transitionGo->setToolTip(can ? QStringLiteral("Put %1 on Program with %2").arg(previewName, QString(note).replace(QLatin1Char('\n'), QStringLiteral(", ")))
				       : why);
	m_cutGo->setToolTip(can ? QStringLiteral("Put %1 on Program at once, without the transition").arg(previewName)
				: why);
}

// Side by side or stacked, whichever gives the two displays more room.
void BroadcastPage::orientPreviews()
{
	if (!m_previewArea || !m_previewBox)
		return;
	if (!m_studio->engine()->studioMode()) {
		m_previewBox->setDirection(QBoxLayout::LeftToRight);
		return;
	}
	const VideoConfig &v = m_studio->settings().profile().video;
	const double cw = double(qMax(1, int(v.baseWidth)));
	const double ch = double(qMax(1, int(v.baseHeight)));
	const double w = m_previewArea->width();
	const double h = m_previewArea->height();
	const int spacing = m_previewBox->spacing();
	const double caption = m_programCaption->sizeHint().height() + 4;
	const double column = qMax(m_transitionGo->sizeHint().width(), m_cutGo->sizeHint().width()) + 2 * spacing;
	const double row = m_transitionGo->sizeHint().height() + 2 * spacing;
	const double sideScale = qMin((w - column) / 2.0 / cw, (h - caption) / ch);
	const double stackScale = qMin(w / cw, (h - row - 2.0 * caption) / 2.0 / ch);
	const bool sideBySide = sideScale >= stackScale;
	m_previewBox->setDirection(sideBySide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
	m_transitionBox->setDirection(sideBySide ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
	m_transitionColumn->setMaximumWidth(sideBySide ? int(column) + 24 : QWIDGETSIZE_MAX);
	m_transitionNote->setAlignment(sideBySide ? Qt::AlignCenter : Qt::AlignLeft | Qt::AlignVCenter);
}

void BroadcastPage::commitPreview(bool cut)
{
	QString error;
	if (!m_studio->engine()->transitionToProgram(cut, &error))
		emit m_studio->notify(QStringLiteral("warn"), error);
}

QWidget *BroadcastPage::previewWidget() const
{
	return m_preview ? m_preview->widget() : nullptr;
}

void BroadcastPage::updateSceneTitle()
{
	const QString current = m_studio->engine()->currentSceneUuid();
	QString name;
	for (const SceneInfo &s : m_studio->engine()->scenes())
		if (s.uuid == current)
			name = s.name;
	const QString scene = name.isEmpty() ? QStringLiteral("no scene") : name;
	m_programLabel->setToolTip(QStringLiteral("Program scene: %1").arg(scene));
	if (QWidget *w = previewWidget())
		w->setAccessibleName(QStringLiteral("Program preview: %1").arg(scene));
	const VideoConfig &v = m_studio->settings().profile().video;
	const double fps = v.fpsDen ? double(v.fpsNum) / double(v.fpsDen) : 0.0;
	m_canvasLabel->setText(QStringLiteral("%1×%2 · %3 fps")
				       .arg(v.baseWidth)
				       .arg(v.baseHeight)
				       .arg(QString::number(fps, 'f', fps == qRound(fps) ? 0 : 2)));
	fitToolbar();
}

namespace {

// Width of the transition and view group with its two dividers, whether they show now or not.
int groupWidth(QWidget *group, QWidget *lead)
{
	const int spacing = group->layout() ? group->layout()->spacing() : 0;
	return group->minimumSizeHint().width() + (lead->isHidden() ? 2 * (1 + spacing) : 0);
}

int columnMinimum(const QWidget *w)
{
	return std::max(w->minimumWidth(), w->minimumSizeHint().width());
}

} // namespace

// Every toolbar control stays whole at any width and display scale: in a
// narrow centre column the transition and view controls move to a second
// row, and the canvas readout shows only where it fits.
void BroadcastPage::fitToolbar()
{
	if (!m_toolbar || !m_center || !m_toolGroup)
		return;
	const int avail = m_center->contentsRect().width();
	const int spacing = m_toolbar->spacing();
	const int group = groupWidth(m_toolGroup, m_groupLead);
	const int canvas = m_canvasLabel->sizeHint().width() + spacing;
	// The first row without the group and the readout.
	int base = m_toolbar->minimumSize().width();
	if (!m_toolbarTwoRows)
		base -= m_toolGroup->minimumSizeHint().width() + spacing;
	if (!m_canvasLabel->isHidden())
		base -= canvas;
	// A few pixels of slack before the group comes back, so a width on the
	// boundary does not flip it back and forth.
	const bool oneRow = base + spacing + group + (m_toolbarTwoRows ? 8 : 0) <= avail;
	if (oneRow == m_toolbarTwoRows) {
		m_toolbarTwoRows = !oneRow;
		if (oneRow) {
			m_toolRow2->removeWidget(m_toolGroup);
			m_toolbar->insertWidget(m_toolbar->indexOf(m_mixerToggle), m_toolGroup);
		} else {
			m_toolbar->removeWidget(m_toolGroup);
			m_toolRow2->insertWidget(0, m_toolGroup);
		}
		// The dividers set the group apart inside the first row only.
		m_groupLead->setVisible(oneRow);
		m_groupTail->setVisible(oneRow);
	}
	const int used = base + (oneRow ? spacing + group : 0);
	const bool showCanvas = used + canvas <= avail;
	if (showCanvas == m_canvasLabel->isHidden())
		m_canvasLabel->setVisible(showCanvas);
}

// The narrowest the centre column can be: the toolbar on two rows, the
// preview at its minimum, the mixer.
int BroadcastPage::centreMinimum() const
{
	const int spacing = m_toolbar->spacing();
	int base = m_toolbar->minimumSize().width();
	if (!m_toolbarTwoRows)
		base -= m_toolGroup->minimumSizeHint().width() + spacing;
	if (!m_canvasLabel->isHidden())
		base -= m_canvasLabel->sizeHint().width() + spacing;
	int need = std::max(base, groupWidth(m_toolGroup, m_groupLead));
	need = std::max(need, m_previewArea->minimumSizeHint().width());
	if (!m_mixer->isHidden())
		need = std::max(need, m_mixer->minimumSizeHint().width());
	return need;
}

// A window too narrow for scenes and sources, the preview and the side column
// at their minimum widths hides one outer column while it is that narrow,
// instead of clipping all three: the side column, or scenes and sources when
// the side column was the one asked for last. The saved layout keeps both, and
// a wider window brings the hidden one back.
void BroadcastPage::fitColumns()
{
	if (!m_hsplit->isVisible())
		return;
	const auto &panels = m_studio->settings().workspace.panels;
	const bool wantLeft = panels.value(QStringLiteral("broadcast.left"), true);
	const bool wantSide = panels.value(QStringLiteral("broadcast.side"), true);
	const int need = columnMinimum(m_leftColumn) + centreMinimum() + columnMinimum(m_sideColumn) +
			 2 * m_hsplit->handleWidth();
	QString hide;
	if (wantLeft && wantSide && need > m_hsplit->width())
		hide = m_keepSide ? QStringLiteral("left") : QStringLiteral("side");
	m_autoHidden = hide;
	const bool applying = m_applying;
	m_applying = true; // not a layout the user made
	for (const QString &panel : {QStringLiteral("left"), QStringLiteral("side")}) {
		QWidget *w = panelWidget(panel);
		const bool visible = (panel == QLatin1String("left") ? wantLeft : wantSide) && panel != hide;
		if (w->isHidden() != visible)
			continue;
		if (visible)
			showPanel(panel);
		else
			w->hide(); // its saved size stays the one the user gave it
	}
	m_applying = applying;
	syncToggles();
}

void BroadcastPage::queueFitColumns()
{
	if (m_fitQueued)
		return;
	m_fitQueued = true;
	QTimer::singleShot(0, this, [this]() {
		m_fitQueued = false;
		fitColumns();
	});
}

void BroadcastPage::loadTransition()
{
	BroadcastEngine *engine = m_studio->engine();
	const QString current = engine->currentTransition();
	const QSignalBlocker b1(m_transition);
	const QSignalBlocker b2(m_transitionMs);
	m_transition->clear();
	bool fixed = false;
	QString tip = QStringLiteral("Transition used when you switch scenes. A scene can override it.");
	for (const TransitionInfo &t : engine->transitions()) {
		if (!t.available)
			continue; // kept in the collection, but its plugin is not loaded
		QIcon ic = t.mediaMissing ? icon(QStringLiteral("warning")) : QIcon();
		m_transition->addItem(ic, t.name, t.name);
		const int row = m_transition->count() - 1;
		QString itemTip = t.typeName;
		if (t.mediaMissing)
			itemTip += QStringLiteral(" · media file not found, relink it in Manage transitions");
		m_transition->setItemData(row, itemTip, Qt::ToolTipRole);
		if (t.name == current) {
			fixed = t.fixedDuration;
			if (t.mediaMissing)
				tip = QStringLiteral("%1: the media file is missing, so switches fall back to a cut. Relink it in "
						     "Manage transitions.")
					      .arg(t.name);
		}
	}
	const int index = m_transition->findData(current);
	m_transition->setCurrentIndex(index < 0 ? 0 : index);
	m_transition->setToolTip(tip);
	m_transitionMs->setValue(engine->transitionDurationMs());
	m_transitionMs->setEnabled(!fixed);
	m_transitionMs->setToolTip(fixed ? QStringLiteral("This transition sets its own length")
					 : QStringLiteral("Transition duration"));
}

void BroadcastPage::applyTransitionFromToolbar()
{
	BroadcastEngine *engine = m_studio->engine();
	const QString name = m_transition->currentData().toString();
	if (name.isEmpty())
		return;
	QString error;
	if (name != engine->currentTransition() && !engine->setCurrentTransition(name, &error)) {
		emit m_studio->notify(QStringLiteral("error"), error);
		loadTransition();
		return;
	}
	if (m_transitionMs->isEnabled())
		engine->setTransitionDurationMs(m_transitionMs->value());
}

bool BroadcastPage::eventFilter(QObject *obj, QEvent *event)
{
	if (obj == m_center && event->type() == QEvent::Resize)
		fitToolbar();
	if (obj == m_hsplit && (event->type() == QEvent::Resize || event->type() == QEvent::Show))
		queueFitColumns();
	if (obj == m_previewArea && event->type() == QEvent::Resize)
		orientPreviews();
	if (m_preview && obj == m_preview->widget() &&
	    (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)) {
		m_previewFrame->setProperty("focused", event->type() == QEvent::FocusIn);
		repolish(m_previewFrame);
	}
	if (m_studioPreview && obj == m_studioPreview->widget() &&
	    (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)) {
		m_studioFrame->setProperty("focused", event->type() == QEvent::FocusIn);
		repolish(m_studioFrame);
	}
	return QWidget::eventFilter(obj, event);
}

void BroadcastPage::setPreviewEnabled(bool on)
{
	m_preview->setRenderingEnabled(on);
	m_previewStack->setCurrentIndex(on ? 0 : 1);
	if (m_studioPreview) {
		m_studioPreview->setRenderingEnabled(on);
		m_studioStack->setCurrentWidget(on ? m_studioPreview->widget() : static_cast<QWidget *>(m_studioPaused));
	}
	if (m_previewToggle->isChecked() == on) {
		const QSignalBlocker block(m_previewToggle);
		m_previewToggle->setChecked(!on);
	}
	m_previewToggle->setToolTip(on ? QStringLiteral("Pause the preview to save GPU time")
				       : QStringLiteral("Resume the preview"));
	m_studio->settings().workspace.previewEnabled = on;
}

void BroadcastPage::setSafeAreas(bool on)
{
	m_safe->setChecked(on);
	m_preview->setSafeAreas(on);
	if (m_studioPreview)
		m_studioPreview->setSafeAreas(on);
}

void BroadcastPage::setZoom(const QString &zoom)
{
	const int index = m_zoom->findData(zoom);
	m_zoom->setCurrentIndex(index < 0 ? 0 : index);
	const QString z = m_zoom->currentData().toString();
	const float value = z == QLatin1String("fit") ? 0.0f : z.toFloat() / 100.0f;
	m_preview->setZoom(value);
	if (m_studioPreview)
		m_studioPreview->setZoom(value);
}

void BroadcastPage::setLowImpact(bool on)
{
	m_mixer->setLowImpact(on);
}

// --- layout -----------------------------------------------------------------------

QWidget *BroadcastPage::panelWidget(const QString &panel) const
{
	if (panel == QLatin1String("left"))
		return m_leftColumn;
	if (panel == QLatin1String("side"))
		return m_sideColumn;
	if (panel == QLatin1String("mixer"))
		return m_mixer;
	return nullptr;
}

bool BroadcastPage::panelVisible(const QString &panel) const
{
	QWidget *w = panelWidget(panel);
	return w && !w->isHidden();
}

void BroadcastPage::setPanelVisible(const QString &panel, bool visible)
{
	QWidget *w = panelWidget(panel);
	if (!w)
		return;
	if (visible && panel != QLatin1String("mixer"))
		m_keepSide = panel == QLatin1String("side");
	m_studio->settings().workspace.panels.insert(QStringLiteral("broadcast.") + panel, visible);
	if (w->isHidden() == visible) {
		if (visible)
			showPanel(panel);
		else
			hidePanel(panel);
	}
	if (panel != QLatin1String("mixer"))
		fitColumns(); // asking for one outer column in a narrow window hides the other
	syncToggles();
}

// Gives the panel back its last size (or the preset's) out of the centre, so
// the preview shrinks and nothing else moves.
void BroadcastPage::showPanel(const QString &panel)
{
	QWidget *w = panelWidget(panel);
	QSplitter *split = panel == QLatin1String("mixer") ? m_vsplit : m_hsplit;
	const int index = split->indexOf(w);
	const PresetSizes d = presetSizes(m_preset);
	const QByteArray stored = m_studio->settings().workspace.splitters.value(QStringLiteral("broadcast.size.") + panel);
	int want = stored.isEmpty() ? 0 : stored.toInt();
	if (want <= 0)
		want = panel == QLatin1String("left") ? d.left : panel == QLatin1String("side") ? 320 : d.mixer;
	w->show();
	const int centre = split == m_vsplit ? 0 : 1;
	QList<int> sizes = split->sizes();
	sizes[index] = want;
	sizes[centre] = qMax(200, sizes[centre] - want);
	split->setSizes(sizes);
}

void BroadcastPage::hidePanel(const QString &panel)
{
	QWidget *w = panelWidget(panel);
	QSplitter *split = panel == QLatin1String("mixer") ? m_vsplit : m_hsplit;
	m_studio->settings().workspace.splitters.insert(QStringLiteral("broadcast.size.") + panel,
							QByteArray::number(split->sizes().value(split->indexOf(w))));
	w->hide();
}

void BroadcastPage::syncToggles()
{
	const QSignalBlocker b1(m_leftToggle);
	const QSignalBlocker b2(m_sideToggle);
	const QSignalBlocker b3(m_mixerToggle);
	m_leftToggle->setChecked(!m_leftColumn->isHidden());
	m_sideToggle->setChecked(!m_sideColumn->isHidden());
	m_mixerToggle->setChecked(!m_mixer->isHidden());
	m_leftToggle->setToolTip(m_autoHidden == QLatin1String("left")
					 ? QStringLiteral("Scenes and sources are hidden while the window is this narrow. Show "
							  "them here; the inspector and docks then make room.")
					 : QStringLiteral("Show or hide scenes and sources"));
	m_sideToggle->setToolTip(m_autoHidden == QLatin1String("side")
					 ? QStringLiteral("The inspector and docks are hidden while the window is this narrow. "
							  "Show them here; scenes and sources then make room.")
					 : QStringLiteral("Show or hide the inspector and docks"));
}

void BroadcastPage::markCustom()
{
	if (m_applying)
		return;
	m_preset = QStringLiteral("custom");
	m_studio->settings().workspace.broadcastPreset = m_preset;
}

void BroadcastPage::applyPreset(const QString &preset)
{
	m_applying = true;
	const PresetSizes d = presetSizes(preset);
	m_leftColumn->setVisible(d.showLeft);
	m_sideColumn->setVisible(d.showSide);
	m_mixer->setVisible(d.showMixer);
	auto &ws = m_studio->settings().workspace;
	ws.panels.insert(QStringLiteral("broadcast.left"), d.showLeft);
	ws.panels.insert(QStringLiteral("broadcast.side"), d.showSide);
	ws.panels.insert(QStringLiteral("broadcast.mixer"), d.showMixer);
	for (const char *k : {"broadcast.size.left", "broadcast.size.side", "broadcast.size.mixer"})
		ws.splitters.remove(QLatin1String(k));
	const int total = qMax(m_hsplit->width(), 900);
	const int centre = qMax(320, total - (d.showLeft ? d.left : 0) - (d.showSide ? d.side : 0));
	m_hsplit->setSizes({d.showLeft ? d.left : 0, centre, d.showSide ? d.side : 0});
	const int height = qMax(m_vsplit->height(), 500);
	m_vsplit->setSizes({qMax(240, height - (d.showMixer ? d.mixer : 0)), d.showMixer ? d.mixer : 0});
	const int leftHeight = qMax(m_leftSplit->height(), 400);
	m_leftSplit->setSizes({leftHeight * 2 / 5, leftHeight * 3 / 5});
	m_preset = preset;
	ws.broadcastPreset = preset;
	m_autoHidden.clear();
	m_keepSide = false;
	fitColumns();
	syncToggles();
	m_applying = false;
}

void BroadcastPage::resetLayout()
{
	auto &ws = m_studio->settings().workspace;
	for (const char *k : {"broadcast.h", "broadcast.v", "broadcast.left"})
		ws.splitters.remove(QLatin1String(k));
	applyPreset(QStringLiteral("focused"));
	showSideTab(QStringLiteral("inspector"));
}

void BroadcastPage::addSideTab(QWidget *widget, const QString &key, const QString &title)
{
	m_side->addTab(widget, title);
	m_sideKeys << key;
	// The column never gets narrower than its tabs, so no tab is cut off
	// (the tab bar has no scroll buttons).
	m_side->tabBar()->ensurePolished();
	const QMargins m = m_sideColumn->layout()->contentsMargins();
	m_sideColumn->setMinimumWidth(std::max(260, m_side->tabBar()->sizeHint().width() + m.left() + m.right() + 8));
}

void BroadcastPage::showSideTab(const QString &key)
{
	const int index = m_sideKeys.indexOf(key);
	if (index >= 0)
		m_side->setCurrentIndex(index);
}

void BroadcastPage::restoreLayout()
{
	const auto &ws = m_studio->settings().workspace;
	m_applying = true;
	if (ws.splitters.contains(QStringLiteral("broadcast.h")))
		m_hsplit->restoreState(ws.splitters.value(QStringLiteral("broadcast.h")));
	if (ws.splitters.contains(QStringLiteral("broadcast.v")))
		m_vsplit->restoreState(ws.splitters.value(QStringLiteral("broadcast.v")));
	if (ws.splitters.contains(QStringLiteral("broadcast.left")))
		m_leftSplit->restoreState(ws.splitters.value(QStringLiteral("broadcast.left")));
	m_leftColumn->setVisible(ws.panels.value(QStringLiteral("broadcast.left"), true));
	m_sideColumn->setVisible(ws.panels.value(QStringLiteral("broadcast.side"), true));
	m_mixer->setVisible(ws.panels.value(QStringLiteral("broadcast.mixer"), true));
	m_preset = ws.broadcastPreset;
	showSideTab(ws.broadcastSideTab);
	m_autoHidden.clear();
	m_applying = false;
	fitColumns();
	syncToggles();
	setZoom(ws.previewZoom);
	setSafeAreas(ws.safeAreas);
	setPreviewEnabled(ws.previewEnabled);
	setLowImpact(ws.lowImpactMode);
	setStudioMode(ws.studioMode);
}

void BroadcastPage::saveLayout()
{
	auto &ws = m_studio->settings().workspace;
	// A column a narrow window hid stays in the saved layout as the user left it.
	if (m_autoHidden.isEmpty())
		ws.splitters.insert(QStringLiteral("broadcast.h"), m_hsplit->saveState());
	ws.splitters.insert(QStringLiteral("broadcast.v"), m_vsplit->saveState());
	ws.splitters.insert(QStringLiteral("broadcast.left"), m_leftSplit->saveState());
	ws.panels.insert(QStringLiteral("broadcast.left"),
			 !m_leftColumn->isHidden() || m_autoHidden == QLatin1String("left"));
	ws.panels.insert(QStringLiteral("broadcast.side"),
			 !m_sideColumn->isHidden() || m_autoHidden == QLatin1String("side"));
	ws.panels.insert(QStringLiteral("broadcast.mixer"), !m_mixer->isHidden());
}

} // namespace spindle::ui
