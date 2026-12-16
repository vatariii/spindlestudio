// SPDX-License-Identifier: GPL-2.0-or-later
//
// Music page:
//  * Now playing: what Windows' media controls report (read on this PC by
//    NowPlayingService), with the app's own transport controls shown only when
//    the app reports them, and used only when the user clicks one.
//  * Spindle: companion status and, when Spindle offers its control
//    interface (SpindleControl), request admission, cancel/remove, retry,
//    resolve, requests on/off, limits and the explicit-content policy. Every
//    change is a request to Spindle, which owns the queue; irreversible
//    effects are shown before they are sent. Without the control interface
//    the queue is read-only from Spindle's database (SpindleQueue).
//  * Tonearm overlay: native controls with an isolated audition
//    (TonearmPanel); the live overlay changes only on Apply.
//  * Audio routing: where music sources and tracks are set.
//
// The page has two tabs, each scrolling on its own when the window is short:
// "Now playing" (the track, Spindle's companion state, the request queue and
// routing) and "Tonearm" (the overlay workstation). The page itself never
// scrolls, so there is no scroll area inside another one.
//
// Nothing polls while the page is hidden: the progress clock stops, Spindle's
// queue is no longer checked, the control connection is released and the
// Tonearm audition copy is destroyed.
#pragma once

#include <QString>
#include <QTimer>
#include <QWidget>

#include <cstdint>

class QComboBox;
class QLabel;
class QScrollArea;
class QTabWidget;
class QProgressBar;
class QPushButton;
class QToolButton;
class QVBoxLayout;
class QWidget;

namespace spindle {
class Studio;
}

namespace spindle::music {
class NowPlayingService;
class SpindleControl;
class SpindleQueue;
struct ControlItem;
struct SpindleRequest;
} // namespace spindle::music

namespace spindle::ui {

class TonearmPanel;

class MusicPage final : public QWidget {
	Q_OBJECT

public:
	// The services are owned elsewhere and must outlive the page.
	MusicPage(Studio *studio, music::NowPlayingService *nowPlaying, music::SpindleQueue *queue,
		  music::SpindleControl *control, QWidget *parent = nullptr);

	TonearmPanel *tonearm() const { return m_tonearm; }

	// Tab keys: "playing" and "tonearm". Unknown keys are ignored.
	void showTab(const QString &key);
	QString currentTab() const;

signals:
	// Asks the main window to show another page (key "audio").
	void pageRequested(const QString &key);

protected:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private:
	QWidget *buildNowPlaying(QWidget *parent);
	QWidget *buildQueue(QWidget *parent);
	QWidget *buildCompanion(QWidget *parent);
	QWidget *buildOverlay(QWidget *parent);
	QWidget *buildRouting(QWidget *parent);
	QScrollArea *tabScroll(QWidget *content);
	// The Tonearm audition copy exists only while its tab is in view.
	void updateTonearmActive();

	void refreshNowPlaying();
	void refreshProgress();
	void refreshArtwork();
	void updateProgressTimer();

	void refreshQueue();
	QWidget *queueRow(const music::SpindleRequest &request, QWidget *parent) const;
	QWidget *recentRow(const music::SpindleRequest &request, QWidget *parent) const;

	// currentService: the service Spindle uses now; a request of another one says so.
	QWidget *controlRow(const music::ControlItem &item, const QString &currentService, QWidget *parent);
	void refreshCompanion();
	void runAction(const music::ControlItem &item, const QString &action);
	void addRequest();
	void editLimits();

	Studio *m_studio;
	music::NowPlayingService *m_nowPlaying;
	music::SpindleQueue *m_queue;
	music::SpindleControl *m_control;

	// Now playing
	QWidget *m_npTrack = nullptr;
	QWidget *m_npEmpty = nullptr;
	QLabel *m_npEmptyDetail = nullptr;
	QLabel *m_artwork = nullptr;
	QLabel *m_appChip = nullptr;
	QLabel *m_statusChip = nullptr;
	QLabel *m_title = nullptr;
	QLabel *m_artist = nullptr;
	QLabel *m_album = nullptr;
	QWidget *m_progressRow = nullptr;
	QProgressBar *m_progress = nullptr;
	QLabel *m_elapsed = nullptr;
	QLabel *m_duration = nullptr;
	QToolButton *m_previous = nullptr;
	QToolButton *m_playPause = nullptr;
	QToolButton *m_next = nullptr;
	QLabel *m_controlsHint = nullptr;
	QTimer m_progressTimer;
	qint64 m_artworkKey = -1;
	int m_playIconState = -1; // 1 = pause icon shown, 0 = play icon
	qreal m_artworkDpr = 0.0;

	// Request queue
	QLabel *m_runChip = nullptr;
	QLabel *m_dbChip = nullptr;
	QLabel *m_queueStatus = nullptr;
	QLabel *m_queueCounts = nullptr;
	QWidget *m_queueList = nullptr;
	QVBoxLayout *m_queueListLay = nullptr;
	QWidget *m_recentBox = nullptr;
	QVBoxLayout *m_recentLay = nullptr;
	QLabel *m_queueUpdated = nullptr;

	// Spindle companion and control
	QLabel *m_controlChip = nullptr;
	QPushButton *m_controlRetry = nullptr; // only after a refused pipe, which is not retried on its own
	QLabel *m_companionDetail = nullptr;
	QPushButton *m_requestsToggle = nullptr;
	QPushButton *m_limits = nullptr;
	QComboBox *m_policy = nullptr;
	QPushButton *m_addRequest = nullptr;
	QWidget *m_controlBox = nullptr; // the rows above; shown only with a live snapshot
	QLabel *m_lastResult = nullptr;
	QLabel *m_queueSource = nullptr;

	// Tonearm
	TonearmPanel *m_tonearm = nullptr;

	QTabWidget *m_tabs = nullptr;
	QScrollArea *m_playingTab = nullptr;
	QScrollArea *m_tonearmTab = nullptr;
};

} // namespace spindle::ui
