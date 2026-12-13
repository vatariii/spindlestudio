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

#include <QComboBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QSplitter>
#include <QStackedLayout>
#include <QToolButton>
#include <QVBoxLayout>

namespace spindle::ui {

using namespace engine;

BroadcastPage::BroadcastPage(Studio *studio, QWidget *parent) : QWidget(parent), m_studio(studio)
{
	auto *root = new QHBoxLayout(this);
	root->setContentsMargins(12, 12, 12, 10);
	root->setSpacing(0);

	m_hsplit = new QSplitter(Qt::Horizontal, this);
	m_hsplit->setChildrenCollapsible(false);
	root->addWidget(m_hsplit);

	// Left column: scenes over sources.
	m_leftSplit = new QSplitter(Qt::Vertical, m_hsplit);
	m_leftSplit->setChildrenCollapsible(false);
	m_scenes = new ScenesPanel(studio, m_leftSplit);
	m_sources = new SourcesPanel(studio, m_leftSplit);
	m_leftSplit->addWidget(m_scenes);
	m_leftSplit->addWidget(m_sources);
	m_leftSplit->setStretchFactor(0, 2);
	m_leftSplit->setStretchFactor(1, 3);
	// No fixed minimum: the panels' own headers (title plus tool buttons) set
	// it, so the splitter can never squeeze them into clipping at any scale.

	// Centre: preview column over mixer.
	m_vsplit = new QSplitter(Qt::Vertical, m_hsplit);
	m_vsplit->setChildrenCollapsible(false);
	auto *center = new QWidget(m_vsplit);
	auto *centerLay = new QVBoxLayout(center);
	centerLay->setContentsMargins(0, 0, 0, 0);
	centerLay->setSpacing(8);

	auto *toolbar = new QHBoxLayout;
	toolbar->setContentsMargins(4, 0, 0, 0);
	toolbar->setSpacing(6);
	toolbar->addWidget(label(QStringLiteral("Program"), "PanelTitle", center));
	m_sceneTitle = label(QString(), "SectionTitle", center);
	m_sceneTitle->setTextFormat(Qt::PlainText);
	toolbar->addWidget(m_sceneTitle);
	toolbar->addStretch(1);
	m_zoom = new QComboBox(center);
	m_zoom->addItem(QStringLiteral("Fit"), QStringLiteral("fit"));
	m_zoom->addItem(QStringLiteral("50 %"), QStringLiteral("50"));
	m_zoom->addItem(QStringLiteral("100 %"), QStringLiteral("100"));
	m_zoom->addItem(QStringLiteral("200 %"), QStringLiteral("200"));
	m_zoom->setAccessibleName(QStringLiteral("Preview zoom"));
	m_zoom->setToolTip(QStringLiteral("Preview zoom. Middle-drag pans when zoomed."));
	toolbar->addWidget(m_zoom);
	m_safe = toolButton(QStringLiteral("safe"), QStringLiteral("Safe-area guides (preview only, never recorded)"), center);
	m_safe->setCheckable(true);
	toolbar->addWidget(m_safe);
	m_previewToggle = toolButton(QStringLiteral("preview-off"), QStringLiteral("Pause the preview to save GPU time"), center);
	m_previewToggle->setCheckable(true);
	toolbar->addWidget(m_previewToggle);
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
	m_previewPaused = label(QStringLiteral("Preview paused to save GPU time.\nRecording and audio are not affected."),
				"Muted", m_previewFrame);
	m_previewPaused->setAlignment(Qt::AlignCenter);
	m_previewStack->addWidget(m_previewPaused);
	centerLay->addWidget(m_previewFrame, 1);

	m_output = new OutputBar(studio, center);
	centerLay->addWidget(m_output);

	m_mixer = new MixerPanel(studio, m_vsplit);
	m_vsplit->addWidget(center);
	m_vsplit->addWidget(m_mixer);
	m_vsplit->setStretchFactor(0, 4);
	m_vsplit->setStretchFactor(1, 1);

	m_inspector = new InspectorPanel(studio, m_hsplit);
	m_inspector->setMinimumWidth(250);

	m_hsplit->addWidget(m_leftSplit);
	m_hsplit->addWidget(m_vsplit);
	m_hsplit->addWidget(m_inspector);
	m_hsplit->setStretchFactor(0, 0);
	m_hsplit->setStretchFactor(1, 1);
	m_hsplit->setStretchFactor(2, 0);
	m_hsplit->setSizes({285, 1000, 290});
	m_vsplit->setSizes({700, 190});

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

	BroadcastEngine *engine = studio->engine();
	connect(engine, &BroadcastEngine::currentSceneChanged, this, &BroadcastPage::updateSceneTitle);
	connect(engine, &BroadcastEngine::scenesChanged, this, &BroadcastPage::updateSceneTitle);
	updateSceneTitle();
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
	m_sceneTitle->setText(name.isEmpty() ? QStringLiteral("No scene") : name);
}

bool BroadcastPage::eventFilter(QObject *obj, QEvent *event)
{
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

void BroadcastPage::restoreLayout()
{
	const auto &ws = m_studio->settings().workspace;
	if (ws.splitters.contains(QStringLiteral("broadcast.h")))
		m_hsplit->restoreState(ws.splitters.value(QStringLiteral("broadcast.h")));
	if (ws.splitters.contains(QStringLiteral("broadcast.v")))
		m_vsplit->restoreState(ws.splitters.value(QStringLiteral("broadcast.v")));
	if (ws.splitters.contains(QStringLiteral("broadcast.left")))
		m_leftSplit->restoreState(ws.splitters.value(QStringLiteral("broadcast.left")));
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
}

} // namespace spindle::ui
