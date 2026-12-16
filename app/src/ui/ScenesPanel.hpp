// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QFrame>

class QListWidget;
class QToolButton;

namespace spindle {
class Studio;
}

namespace spindle::ui {

// Scene list for the active collection: create, rename, duplicate, reorder,
// switch and delete (with confirmation). Every action goes to the engine.
class ScenesPanel final : public QFrame {
	Q_OBJECT

public:
	explicit ScenesPanel(Studio *studio, QWidget *parent = nullptr);

	void addScene();
	void duplicateScene();
	void renameScene();
	void removeScene();
	void moveScene(int delta);

private:
	void refresh();
	void syncCurrent();
	void updateTally();
	QString selectedUuid() const;
	void updateActions();

	Studio *m_studio;
	QListWidget *m_list;
	QToolButton *m_add;
	QToolButton *m_duplicate;
	QToolButton *m_rename;
	QToolButton *m_remove;
	QToolButton *m_up;
	QToolButton *m_down;
	bool m_updating = false;
};

} // namespace spindle::ui
