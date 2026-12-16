// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "engine/EngineTypes.hpp"

#include <QFrame>

class QLabel;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QToolButton;

namespace spindle {
class Studio;
}

namespace spindle::ui {

// Items of the current scene, top-most first. Visibility, lock, order,
// rename, remove (with confirmation) and the upstream properties dialog all
// change real engine state.
class SourcesPanel final : public QFrame {
	Q_OBJECT

public:
	explicit SourcesPanel(Studio *studio, QWidget *parent = nullptr);

	int64_t selectedItem() const;
	void removeSelected();
	void renameSelected();
	void openProperties();
	void moveSelected(int delta);
	void toggleVisible();
	// Opens the add-source menu under its button (for the inspector's empty
	// state).
	void showAddMenu();

private:
	void refresh();
	void syncSelection();
	void updateActions();
	void populateAddMenu();
	void addSourceOfType(const engine::SourceTypeInfo &type);
	QWidget *rowWidget(const engine::SceneItemInfo &info);
	const engine::SceneItemInfo *infoFor(int64_t id) const;

	Studio *m_studio;
	QString m_scene;
	QVector<engine::SceneItemInfo> m_items;
	QListWidget *m_list;
	QLabel *m_kept;
	QLabel *m_editNote = nullptr;
	void updateEditNote();
	QMenu *m_addMenu;
	QToolButton *m_add;
	QToolButton *m_remove;
	QToolButton *m_props;
	QToolButton *m_up;
	QToolButton *m_down;
	bool m_updating = false;
};

} // namespace spindle::ui
