// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QList>
#include <QWidget>

class QBoxLayout;
class QComboBox;
class QFrame;
class QHBoxLayout;
class QLabel;
class QPushButton;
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
	// Studio Mode: Preview and Program side by side with explicit transition
	// controls. Saved with the workspace; off by default.
	void setStudioMode(bool on);
	bool studioMode() const;
	QWidget *studioPreviewWidget() const;
	QPushButton *transitionButton() const { return m_transitionGo; }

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
	void pageRequested(const QString &page);

protected:
	bool eventFilter(QObject *obj, QEvent *event) override;

private:
	void updateSceneTitle();
	void fitToolbar();
	void applyStudioLayout();
	void updateStudioState();
	void orientPreviews();
	void commitPreview(bool cut);
	void loadTransition();
	void applyTransitionFromToolbar();
	void syncToggles();
	QWidget *panelWidget(const QString &panel) const;
	void showPanel(const QString &panel);
	void hidePanel(const QString &panel);
	void fitColumns();
	void queueFitColumns();
	int centreMinimum() const;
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
	QLabel *m_programLabel = nullptr;
	QHBoxLayout *m_toolbar = nullptr;
	// The transition and view controls: in the toolbar row, or on a second
	// row when the centre column is narrow.
	QWidget *m_toolGroup = nullptr;
	QHBoxLayout *m_toolRow2 = nullptr;
	QFrame *m_groupLead = nullptr;
	QFrame *m_groupTail = nullptr;
	bool m_toolbarTwoRows = false;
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
	// "left" or "side" while a narrow window hides it (the saved layout keeps it).
	QString m_autoHidden;
	bool m_keepSide = false; // the side column was the outer column asked for last
	bool m_fitQueued = false;

	// Studio Mode.
	QPushButton *m_studioToggle = nullptr;
	QWidget *m_previewArea = nullptr;
	QBoxLayout *m_previewBox = nullptr;
	QWidget *m_studioColumn = nullptr;
	QFrame *m_studioFrame = nullptr;
	QStackedLayout *m_studioStack = nullptr;
	QLabel *m_studioPaused = nullptr;
	engine::PreviewView *m_studioPreview = nullptr;
	QWidget *m_transitionColumn = nullptr;
	QBoxLayout *m_transitionBox = nullptr;
	QPushButton *m_transitionGo = nullptr;
	QPushButton *m_cutGo = nullptr;
	QLabel *m_transitionNote = nullptr;
	QWidget *m_programCaption = nullptr;
	QLabel *m_previewSceneName = nullptr;
	QLabel *m_previewState = nullptr;
	QLabel *m_programSceneName = nullptr;
	QLabel *m_programState = nullptr;
};

} // namespace spindle::ui
