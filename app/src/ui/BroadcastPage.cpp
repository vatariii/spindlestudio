// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/BroadcastPage.hpp"

#include "app/Studio.hpp"
#include "ui/Icons.hpp"
#include "ui/InspectorPanel.hpp"
#include "ui/MixerPanel.hpp"
#include "ui/OutputBar.hpp"
#include "ui/ScenesPanel.hpp"
#include "ui/SourcesPanel.hpp"
#include "ui/Widgets.hpp"

#include <QActionGroup>
#include <QComboBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedLayout>
#include <QTabBar>
#include <QTabWidget>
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
	toolbar->addWidget(label(QStringLiteral("Program"), "PanelTitle", center));
	m_sceneTitle = elidedLabel(QString(), center);
	m_sceneTitle->setObjectName(QStringLiteral("SectionTitle"));
	m_sceneTitle->setMinimumWidth(60);
	toolbar->addWidget(m_sceneTitle, 1);
	m_canvasLabel = label(QString(), "ReadoutMuted", center);
	m_canvasLabel->setToolTip(QStringLiteral("Program canvas. Resizing panels only rescales the preview; the canvas "
						 "never changes."));
	m_canvasLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
	toolbar->addWidget(m_canvasLabel);
	// In a narrow centre column the canvas readout gives way to the scene name.
	center->installEventFilter(this);
	m_center = center;
	toolbar->addSpacing(6);
	toolbar->addWidget(vline(center));

	auto *transIcon = new QLabel(center);
	transIcon->setPixmap(icon(QStringLiteral("transition")).pixmap(QSize(18, 18)));
	transIcon->setToolTip(QStringLiteral("Scene transition"));
	toolbar->addWidget(transIcon);
	m_transition = new QComboBox(center);
	m_transition->setAccessibleName(QStringLiteral("Scene transition"));
	m_transition->setToolTip(QStringLiteral("Transition used when you switch scenes. A scene can override it."));
	m_transition->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_transition->setMinimumContentsLength(10);
	m_transition->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	toolbar->addWidget(m_transition);
	m_transitionMs = new QSpinBox(center);
	m_transitionMs->setRange(50, 20000);
	m_transitionMs->setSingleStep(50);
	m_transitionMs->setSuffix(QStringLiteral(" ms"));
	m_transitionMs->setKeyboardTracking(false);
	m_transitionMs->setAccessibleName(QStringLiteral("Transition duration"));
	m_transitionMs->setMaximumWidth(96);
	toolbar->addWidget(m_transitionMs);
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
	toolbar->addWidget(m_transitionMenu);
	toolbar->addWidget(vline(center));

	m_zoom = new QComboBox(center);
	m_zoom->addItem(QStringLiteral("Fit"), QStringLiteral("fit"));
	m_zoom->addItem(QStringLiteral("50 %"), QStringLiteral("50"));
	m_zoom->addItem(QStringLiteral("100 %"), QStringLiteral("100"));
	m_zoom->addItem(QStringLiteral("200 %"), QStringLiteral("200"));
	m_zoom->setAccessibleName(QStringLiteral("Preview zoom"));
	m_zoom->setSizeAdjustPolicy(QComboBox::AdjustToContents);
	m_zoom->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	m_zoom->setToolTip(QStringLiteral("Preview zoom (preview only). Middle-drag pans when zoomed."));
	toolbar->addWidget(m_zoom);
	m_safe = toolButton(QStringLiteral("safe"), QStringLiteral("Safe-area guides (preview only, never recorded)"), center);
	m_safe->setCheckable(true);
	toolbar->addWidget(m_safe);
	m_previewToggle = toolButton(QStringLiteral("preview-off"), QStringLiteral("Pause the preview to save GPU time"), center);
	m_previewToggle->setCheckable(true);
	toolbar->addWidget(m_previewToggle);
	toolbar->addWidget(vline(center));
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

	m_previewFrame = new QFrame(center);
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
	centerLay->addWidget(m_previewFrame, 1);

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

	connect(m_zoom, &QComboBox::currentIndexChanged, this, [this]() {
		const QString z = m_zoom->currentData().toString();
		m_preview->setZoom(z == QLatin1String("fit") ? 0.0f : z.toFloat() / 100.0f);
		m_studio->settings().workspace.previewZoom = z;
	});
	connect(m_safe, &QToolButton::toggled, this, [this](bool on) {
		m_preview->setSafeAreas(on);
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
	updateSceneTitle();
	loadTransition();
	syncToggles();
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
	setElidedText(m_sceneTitle, name.isEmpty() ? QStringLiteral("No scene") : name);
	m_sceneTitle->setToolTip(name);
	const VideoConfig &v = m_studio->settings().profile().video;
	const double fps = v.fpsDen ? double(v.fpsNum) / double(v.fpsDen) : 0.0;
	m_canvasLabel->setText(QStringLiteral("%1×%2 · %3 fps")
				       .arg(v.baseWidth)
				       .arg(v.baseHeight)
				       .arg(QString::number(fps, 'f', fps == qRound(fps) ? 0 : 2)));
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
		m_canvasLabel->setVisible(m_center->width() >= 820);
	if (m_preview && obj == m_preview->widget() &&
	    (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)) {
		m_previewFrame->setProperty("focused", event->type() == QEvent::FocusIn);
		repolish(m_previewFrame);
	}
	return QWidget::eventFilter(obj, event);
}

void BroadcastPage::setPreviewEnabled(bool on)
{
	m_preview->setRenderingEnabled(on);
	m_previewStack->setCurrentIndex(on ? 0 : 1);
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
}

void BroadcastPage::setZoom(const QString &zoom)
{
	const int index = m_zoom->findData(zoom);
	m_zoom->setCurrentIndex(index < 0 ? 0 : index);
	const QString z = m_zoom->currentData().toString();
	m_preview->setZoom(z == QLatin1String("fit") ? 0.0f : z.toFloat() / 100.0f);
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
	if (!w || w->isHidden() == !visible)
		return;
	QSplitter *split = panel == QLatin1String("mixer") ? m_vsplit : m_hsplit;
	const int index = split->indexOf(w);
	const QString key = QStringLiteral("broadcast.size.") + panel;
	if (visible) {
		// Give the panel back its last size (or the preset's) out of the
		// centre, so the preview shrinks and nothing else moves.
		const PresetSizes d = presetSizes(m_preset);
		const QByteArray stored = m_studio->settings().workspace.splitters.value(key);
		int want = stored.isEmpty() ? 0 : stored.toInt();
		if (want <= 0)
			want = panel == QLatin1String("left") ? d.left : panel == QLatin1String("side") ? 320 : d.mixer;
		w->show();
		const int centre = split == m_vsplit ? 0 : 1;
		QList<int> sizes = split->sizes();
		sizes[index] = want;
		sizes[centre] = qMax(200, sizes[centre] - want);
		split->setSizes(sizes);
	} else {
		m_studio->settings().workspace.splitters.insert(key, QByteArray::number(split->sizes().value(index)));
		w->hide();
	}
	m_studio->settings().workspace.panels.insert(QStringLiteral("broadcast.") + panel, visible);
	syncToggles();
}

void BroadcastPage::syncToggles()
{
	const QSignalBlocker b1(m_leftToggle);
	const QSignalBlocker b2(m_sideToggle);
	const QSignalBlocker b3(m_mixerToggle);
	m_leftToggle->setChecked(!m_leftColumn->isHidden());
	m_sideToggle->setChecked(!m_sideColumn->isHidden());
	m_mixerToggle->setChecked(!m_mixer->isHidden());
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
	m_applying = false;
	syncToggles();
	setZoom(ws.previewZoom);
	setSafeAreas(ws.safeAreas);
	setPreviewEnabled(ws.previewEnabled);
	setLowImpact(ws.lowImpactMode);
}

void BroadcastPage::saveLayout()
{
	auto &ws = m_studio->settings().workspace;
	ws.splitters.insert(QStringLiteral("broadcast.h"), m_hsplit->saveState());
	ws.splitters.insert(QStringLiteral("broadcast.v"), m_vsplit->saveState());
	ws.splitters.insert(QStringLiteral("broadcast.left"), m_leftSplit->saveState());
	ws.panels.insert(QStringLiteral("broadcast.left"), !m_leftColumn->isHidden());
	ws.panels.insert(QStringLiteral("broadcast.side"), !m_sideColumn->isHidden());
	ws.panels.insert(QStringLiteral("broadcast.mixer"), !m_mixer->isHidden());
}

} // namespace spindle::ui
