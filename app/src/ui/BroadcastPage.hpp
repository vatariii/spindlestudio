// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QList>
#include <QWidget>

class QComboBox;
class QFrame;
class QLabel;
class QSpinBox;
class QSplitter;
class QStackedLayout;
class QTabWidget;
class QToolButton;

namespace spindle {
class Studio;
}
namespace spindle::engine {
class PreviewView;
}

namespace spindle::ui {

class InspectorPanel;
class MixerPanel;
class OutputBar;
class ScenesPanel;
class SourcesPanel;

// The live workspace: scenes and sources on the left, the program preview
// (which dominates the page) with its own editing toolbar, the mixer below it
// and a side column with the contextual inspector and optional docks (now
// playing, activity). Every column can be hidden and brought back; the
// layout is saved, has two presets and can be reset. Moving panels never
// changes the program canvas: the preview only rescales.
class BroadcastPage final : public QWidget {
	Q_OBJECT

public:
	explicit BroadcastPage(Studio *studio, QWidget *parent = nullptr);

	void restoreLayout();
	void saveLayout();
	void setLowImpact(bool on);
	void setPreviewEnabled(bool on);
	void setSafeAreas(bool on);
	void setZoom(const QString &zoom);

	// Layout. Panel keys: "left" (scenes and sources), "side" (inspector and
	// docks), "mixer". Presets: "focused" (Broadcast focused) and "compact"
	// (compact / monitor-friendly).
	void setPanelVisible(const QString &panel, bool visible);
	bool panelVisible(const QString &panel) const;
	void applyPreset(const QString &preset);
	void resetLayout();
	QString preset() const { return m_preset; }

	// Adds a dock tab to the side column after the inspector.
	void addSideTab(QWidget *widget, const QString &key, const QString &title);
	void showSideTab(const QString &key);

	// The transport lives in the studio header (MainWindow); the page keeps a
	// pointer for callers that reach it through the Broadcast page.
	void setOutputBar(OutputBar *bar) { m_output = bar; }
	OutputBar *outputBar() const { return m_output; }
	ScenesPanel *scenesPanel() const { return m_scenes; }
	SourcesPanel *sourcesPanel() const { return m_sources; }
	InspectorPanel *inspector() const { return m_inspector; }
	QWidget *previewWidget() const;

signals:
	void openSettingsSection(const QString &section);

protected:
	bool eventFilter(QObject *obj, QEvent *event) override;

private:
	void updateSceneTitle();
	void loadTransition();
	void applyTransitionFromToolbar();
	void syncToggles();
	QWidget *panelWidget(const QString &panel) const;
	void markCustom();

	Studio *m_studio;
	QSplitter *m_hsplit;
	QSplitter *m_vsplit;
	QSplitter *m_leftSplit;
	QWidget *m_leftColumn;
	ScenesPanel *m_scenes;
	SourcesPanel *m_sources;
	QFrame *m_sideColumn;
	QTabWidget *m_side;
	QStringList m_sideKeys;
	InspectorPanel *m_inspector;
	MixerPanel *m_mixer;
	OutputBar *m_output = nullptr;
	QFrame *m_previewFrame;
	QStackedLayout *m_previewStack;
	QLabel *m_previewPaused;
	engine::PreviewView *m_preview = nullptr;
	QLabel *m_sceneTitle;
	QLabel *m_canvasLabel;
	QWidget *m_center = nullptr;
	QComboBox *m_transition;
	QSpinBox *m_transitionMs;
	QToolButton *m_transitionMenu;
	QComboBox *m_zoom;
	QToolButton *m_safe;
	QToolButton *m_previewToggle;
	QToolButton *m_leftToggle;
	QToolButton *m_sideToggle;
	QToolButton *m_mixerToggle;
	QToolButton *m_layoutButton;
	QString m_preset = QStringLiteral("focused");
	bool m_applying = false;
};

} // namespace spindle::ui
