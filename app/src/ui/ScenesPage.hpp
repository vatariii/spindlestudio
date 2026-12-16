// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QScrollArea>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTimer;

namespace spindle {
class Studio;
}

namespace spindle::ui {

class RelinkDialog;
class SceneStageList;

// The open collection's scenes (the stage manager: cards or an accessible
// list with tally, transition and attention badges, plus the missing-media
// relink), scene collection management (Spindle Studio's own files) and the
// entry point to the review-first OBS Studio import.
class ScenesPage final : public QScrollArea {
	Q_OBJECT

public:
	explicit ScenesPage(Studio *studio, QWidget *parent = nullptr);

	SceneStageList *stageList() const { return m_stage; }
	QLineEdit *sceneSearch() const { return m_search; }
	QPushButton *relinkButton() const { return m_relink; }
	void setSceneView(bool cards);
	// Opens the relink dialog without blocking (QA); the button runs it modally.
	RelinkDialog *openRelink();

signals:
	void openSettingsSection(const QString &section);
	void pageRequested(const QString &page);

protected:
	void showEvent(QShowEvent *event) override;

private:
	void refresh();
	void scheduleStage();
	void refreshStage();
	void chooseScene(int row);
	void showStageMenu(const QPoint &pos);
	void refreshDetails();
	QString selectedName() const;
	void openSelected();
	void createNew();
	void duplicateSelected();
	void renameSelected();
	void removeSelected();

	Studio *m_studio;
	SceneStageList *m_stage;
	QLabel *m_stageTitle;
	QLabel *m_stageHint;
	QLabel *m_stageEmpty;
	QLabel *m_stageAttention;
	QLineEdit *m_search;
	QPushButton *m_cardsButton;
	QPushButton *m_listButton;
	QPushButton *m_relink;
	QTimer *m_stageTimer;
	bool m_stageStale = true;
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
