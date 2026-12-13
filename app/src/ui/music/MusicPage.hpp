// SPDX-License-Identifier: GPL-2.0-or-later
//
// Music page:
//  * Now playing: what Windows' media controls report (read on this PC by
//    NowPlayingService), with the app's own transport controls shown only when
//    the app reports them, and used only when the user clicks one.
//  * Request queue: Spindle's song requests, read-only. Spindle owns the
//    queue and its chat commands; playing next, skipping and removing are
//    managed in Spindle, so this page offers no queue-changing controls.
//  * Stream overlay: Tonearm's Now Playing source in the current scene (add
//    one, change its preset and layout, open its properties).
//  * Audio routing: where music sources and tracks are set.
//
// Nothing polls while the page is hidden: the progress clock stops, Spindle's
// queue is no longer checked, and the media-controls reader is stopped again
// if this page was the one that started it.
#pragma once

#include <QScrollArea>
#include <QString>
#include <QTimer>

#include <cstdint>

class QComboBox;
class QLabel;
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
class SpindleQueue;
struct SpindleRequest;
} // namespace spindle::music

namespace spindle::ui {

class MusicPage final : public QScrollArea {
	Q_OBJECT

public:
	// The services are owned elsewhere and must outlive the page.
	MusicPage(Studio *studio, music::NowPlayingService *nowPlaying, music::SpindleQueue *queue,
		  QWidget *parent = nullptr);

signals:
	// Asks the main window to show another page (key "audio").
	void pageRequested(const QString &key);

protected:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private:
	QWidget *buildNowPlaying(QWidget *parent);
	QWidget *buildQueue(QWidget *parent);
	QWidget *buildOverlay(QWidget *parent);
	QWidget *buildRouting(QWidget *parent);

	void refreshNowPlaying();
	void refreshProgress();
	void refreshArtwork();
	void updateProgressTimer();

	void refreshQueue();
	QWidget *queueRow(const music::SpindleRequest &request, QWidget *parent) const;
	QWidget *recentRow(const music::SpindleRequest &request, QWidget *parent) const;

	void scheduleOverlayRefresh();
	void refreshOverlay();
	void loadOverlaySettings();
	void applyOverlaySetting(const QString &key, const QString &value);
	void addOverlay();
	void openOverlayProperties();
	void showOverlayError(const QString &text);

	Studio *m_studio;
	music::NowPlayingService *m_nowPlaying;
	music::SpindleQueue *m_queue;
	bool m_startedNowPlaying = false;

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

	// Stream overlay
	QWidget *m_overlayAvailable = nullptr;
	QWidget *m_overlayMissing = nullptr;
	QLabel *m_overlayScene = nullptr;
	QComboBox *m_overlaySource = nullptr;
	QPushButton *m_addOverlay = nullptr;
	QWidget *m_overlayControls = nullptr;
	QComboBox *m_preset = nullptr;
	QComboBox *m_layout = nullptr;
	QPushButton *m_overlayProperties = nullptr;
	QLabel *m_overlayError = nullptr;
	QTimer m_overlayRefresh;
	QString m_pendingOverlayUuid; // keep this overlay selected after the next refresh
};

} // namespace spindle::ui
