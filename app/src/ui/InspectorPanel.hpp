// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "engine/EngineTypes.hpp"

#include <QFrame>

class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QStackedWidget;

namespace spindle {
class Studio;
}

namespace spindle::ui {

// Contextual inspector for the selected scene item: position, scale,
// rotation and crop are read from and written to the engine directly.
class InspectorPanel final : public QFrame {
	Q_OBJECT

public:
	explicit InspectorPanel(Studio *studio, QWidget *parent = nullptr);

signals:
	void addSourceRequested();
	void hideRequested();
	void manageTransitionsRequested();
	void missingMediaRequested();

private:
	void onSelection(const QString &scene, qint64 itemId);
	void reload();
	void reloadSceneDetails();
	void apply();

	Studio *m_studio;
	QString m_scene;
	int64_t m_item = 0;
	bool m_updating = false;

	QStackedWidget *m_stack;
	QLabel *m_emptyHint;
	// Nothing selected: the scene being edited.
	QLabel *m_sceneName = nullptr;
	QLabel *m_sceneStats = nullptr;
	QLabel *m_sceneTransition = nullptr;
	QLabel *m_sceneIssues = nullptr;
	QPushButton *m_sceneMissing = nullptr;
	QLabel *m_name;
	QLabel *m_type;
	QLabel *m_state;
	QLabel *m_size;
	QLabel *m_lockedNote;
	QFrame *m_review;
	QLabel *m_reviewText;
	QPushButton *m_allowPage;
	QString m_sourceUuid;
	QDoubleSpinBox *m_posX;
	QDoubleSpinBox *m_posY;
	QDoubleSpinBox *m_scaleX;
	QDoubleSpinBox *m_scaleY;
	QDoubleSpinBox *m_rotation;
	QSpinBox *m_cropL;
	QSpinBox *m_cropT;
	QSpinBox *m_cropR;
	QSpinBox *m_cropB;
	QPushButton *m_reset;
	QPushButton *m_fit;
	QPushButton *m_props;
	QPushButton *m_filters;
	QCheckBox *m_visible;
	QCheckBox *m_locked;
	bool m_hasAudio = false;
	bool m_hasVideo = false;
	engine::ItemTransform m_last;
};

} // namespace spindle::ui
