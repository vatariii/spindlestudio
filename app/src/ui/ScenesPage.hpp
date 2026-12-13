// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QScrollArea>

class QLabel;
class QListWidget;
class QPushButton;

namespace spindle {
class Studio;
}

namespace spindle::ui {

// Scene collection management (Spindle Studio's own files) and the entry
// point to the review-first OBS Studio import.
class ScenesPage final : public QScrollArea {
	Q_OBJECT

public:
	explicit ScenesPage(Studio *studio, QWidget *parent = nullptr);

private:
	void refresh();
	void refreshDetails();
	QString selectedName() const;
	void openSelected();
	void createNew();
	void duplicateSelected();
	void renameSelected();
	void removeSelected();

	Studio *m_studio;
	QListWidget *m_list;
	QPushButton *m_open;
	QPushButton *m_duplicate;
	QPushButton *m_rename;
	QPushButton *m_remove;
	QLabel *m_activeName;
	QLabel *m_activeStats;
	QLabel *m_activePath;
	QListWidget *m_missing;
	QLabel *m_missingTitle;
	QLabel *m_keptTitle;
	QListWidget *m_kept;
};

} // namespace spindle::ui
