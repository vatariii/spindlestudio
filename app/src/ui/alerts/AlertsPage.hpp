// SPDX-License-Identifier: GPL-2.0-or-later
//
// The Alerts workspace: a private audition stage, the alert queue, and the
// settings for the pack, each alert, placement and the on-stream setup.
#pragma once

#include <QDialog>
#include <QElapsedTimer>
#include <QFrame>
#include <QCheckBox>
#include <QHash>
#include <QLabel>
#include <QPointer>
#include <QStringList>
#include <QTimer>

#include <memory>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QFontComboBox;
class QGridLayout;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QSlider;
class QSpinBox;
class QTabWidget;
class QToolButton;
class QVBoxLayout;

namespace spindle::engine {
class AlertStage;
}
namespace spindle::alerts {
class AlertEngine;
}

namespace spindle::ui {

class AlertsPage final : public QFrame {
	Q_OBJECT

public:
	explicit AlertsPage(alerts::AlertEngine *engine, QWidget *parent = nullptr);
	~AlertsPage() override;

	// QA and keyboard use.
	bool audition(const QString &kindKey, QString *error);
	void stopAudition();
	bool auditionPlaying() const;
	QWidget *auditionWidget() const;
	QString selectedKind() const { return m_kind; }
	void openKindEditor(const QString &kindKey);

protected:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private:
	QFrame *buildStageCard();
	QFrame *buildQueueCard();
	QFrame *buildStreamCard();
	QFrame *buildPackCard();
	QFrame *buildKindsCard();
	QFrame *buildPlacementCard();

	void ensureStage();
	void fitStage();
	void setStageText(QLabel *label, const QString &text);
	void refresh();
	void refreshQueue();
	void refreshKinds();
	void refreshPlacement();
	void pollAudition();
	void loadAudition(quint64 token, const QString &kindKey);
	void playAuditionWhenReady(quint64 token);
	void updateAudible();
	void choosePack();
	void toggleOnStream();
	void switchToStudio();
	void testOnStream();
	void applyPlacement();

	alerts::AlertEngine *m_engine;
	std::unique_ptr<engine::AlertStage> m_stage;
	QString m_stageError;
	QString m_kind = QStringLiteral("follow");
	bool m_auditionPlaying = false;
	bool m_auditionPending = false;
	quint64 m_auditionToken = 0; // a stop or a new audition makes earlier steps give up
	QElapsedTimer m_auditionLoadedAt;
	QTimer m_auditionTimer;
	QTimer m_progressTimer;
	bool m_soundWhileLive = false;
	bool m_updatingPlacement = false;

	// header
	QLabel *m_chip = nullptr;
	QPushButton *m_onStream = nullptr;
	// stage card
	QScrollArea *m_leftScroll = nullptr;
	QFrame *m_stageCard = nullptr;
	QFrame *m_queueCard = nullptr;
	QFrame *m_stageHost = nullptr;
	bool m_fitPending = false;
	QVBoxLayout *m_stageLayout = nullptr;
	QLabel *m_stageNote = nullptr;
	QLabel *m_stageCaption = nullptr;
	QButtonGroup *m_kindGroup = nullptr;
	QPushButton *m_play = nullptr;
	QPushButton *m_stop = nullptr;
	QPushButton *m_test = nullptr;
	// Play, Stop and Test on stream: beside the kinds, or below them when the card is narrow.
	QWidget *m_auditionActions = nullptr;
	QHBoxLayout *m_auditionRow = nullptr;
	QHBoxLayout *m_auditionRow2 = nullptr;
	bool m_auditionOneRow = true;
	QCheckBox *m_sound = nullptr;
	// queue card
	QLabel *m_nowTitle = nullptr;
	QLabel *m_nowDetail = nullptr;
	QProgressBar *m_progress = nullptr;
	QPushButton *m_skip = nullptr;
	QPushButton *m_pause = nullptr;
	QPushButton *m_clear = nullptr;
	QLabel *m_queueCounts = nullptr;
	QListWidget *m_pendingList = nullptr;
	QListWidget *m_historyList = nullptr;
	// What the Recent list last showed: it is rebuilt only when that changes,
	// not on every 200 ms progress tick (UIA-7).
	QString m_historySignature;
	QPushButton *m_replay = nullptr;
	// stream card
	QLabel *m_streamText = nullptr;
	QPushButton *m_sceneAction = nullptr;
	QToolButton *m_addToScene = nullptr;
	QFrame *m_twitchBanner = nullptr;
	QLabel *m_twitchText = nullptr;
	QPushButton *m_twitchAction = nullptr;
	QSlider *m_volume = nullptr;
	QLabel *m_volumeValue = nullptr;
	QCheckBox *m_monitor = nullptr;
	QSpinBox *m_hold = nullptr;
	// pack card
	QLabel *m_packName = nullptr;
	QLabel *m_packSummary = nullptr;
	QLabel *m_packProblems = nullptr;
	QPushButton *m_choosePack = nullptr;
	QTabWidget *m_inspector = nullptr;
	// kinds card
	QVBoxLayout *m_kindRows = nullptr;
	// One row per alert kind, updated in place while the kinds stay the same:
	// a row is never deleted inside its own checkbox's signal (UIA-2).
	struct KindRow {
		QPointer<QCheckBox> box;
		QPointer<QLabel> info;
	};
	QStringList m_kindKeys;
	QHash<QString, KindRow> m_kindWidgets;
	// placement card
	QButtonGroup *m_anchorGroup = nullptr;
	QSlider *m_scale = nullptr;
	QLabel *m_scaleValue = nullptr;
	QSlider *m_margin = nullptr;
	QLabel *m_marginValue = nullptr;
	QCheckBox *m_captionOn = nullptr;
	QFontComboBox *m_font = nullptr;
	QSpinBox *m_fontSize = nullptr;
	QPushButton *m_color = nullptr;
	QPushButton *m_outline = nullptr;
	QSlider *m_captionOffset = nullptr;
};

// Edits one alert kind: clip, sound, volume, threshold, caption, length.
class AlertKindDialog final : public QDialog {
	Q_OBJECT

public:
	AlertKindDialog(alerts::AlertEngine *engine, const QString &kindKey, QWidget *parent = nullptr);

signals:
	void auditionRequested(const QString &kindKey);

private:
	void updateInfo();
	void save();

	alerts::AlertEngine *m_engine;
	QString m_key;
	QString m_video;
	QString m_audio;
	QCheckBox *m_enabled = nullptr;
	QLabel *m_videoName = nullptr;
	QLabel *m_videoInfo = nullptr;
	QLabel *m_audioName = nullptr;
	QLabel *m_audioInfo = nullptr;
	QPushButton *m_ownSound = nullptr;
	QSlider *m_volume = nullptr;
	QLabel *m_volumeValue = nullptr;
	QSpinBox *m_min = nullptr;
	QLineEdit *m_caption = nullptr;
	QLabel *m_captionPreview = nullptr;
	QSpinBox *m_maxSeconds = nullptr;
};

} // namespace spindle::ui
