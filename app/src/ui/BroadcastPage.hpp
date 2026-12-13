// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QWidget>

class QComboBox;
class QFrame;
class QLabel;
class QSplitter;
class QStackedLayout;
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
// (which dominates the page) with record controls, the mixer below it and
// the contextual inspector on the right.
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

	OutputBar *outputBar() const { return m_output; }
	ScenesPanel *scenesPanel() const { return m_scenes; }
	SourcesPanel *sourcesPanel() const { return m_sources; }
	QWidget *previewWidget() const;

protected:
	bool eventFilter(QObject *obj, QEvent *event) override;

private:
	void updateSceneTitle();

	Studio *m_studio;
	QSplitter *m_hsplit;
	QSplitter *m_vsplit;
	QSplitter *m_leftSplit;
	ScenesPanel *m_scenes;
	SourcesPanel *m_sources;
	InspectorPanel *m_inspector;
	MixerPanel *m_mixer;
	OutputBar *m_output;
	QFrame *m_previewFrame;
	QStackedLayout *m_previewStack;
	QLabel *m_previewPaused;
	engine::PreviewView *m_preview = nullptr;
	QLabel *m_sceneTitle;
	QComboBox *m_zoom;
	QToolButton *m_safe;
	QToolButton *m_previewToggle;
};

} // namespace spindle::ui
