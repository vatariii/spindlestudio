// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QFrame>
#include <QTimer>

class QLabel;
class QProgressBar;
class QPushButton;
class QToolButton;

namespace spindle::music {
class NowPlayingService;
class SpindleQueue;
} // namespace spindle::music

namespace spindle::ui {

// Compact now playing for the Broadcast workspace. It reads the same
// NowPlayingService and SpindleQueue as the Music page (shared demand, one
// reader each), and only while it is visible. Transport buttons appear only
// for the controls the media session reports as available.
class NowPlayingDock final : public QFrame {
	Q_OBJECT

public:
	NowPlayingDock(music::NowPlayingService *nowPlaying, music::SpindleQueue *queue, QWidget *parent = nullptr);

signals:
	void openMusicRequested();

protected:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private:
	void refresh();
	void refreshQueue();
	void tickProgress();

	music::NowPlayingService *m_np;
	music::SpindleQueue *m_queue;
	QTimer m_progress;
	quint64 m_artSerial = ~0ull;

	QLabel *m_art;
	QLabel *m_title;
	QLabel *m_artist;
	QLabel *m_provider;
	QLabel *m_state;
	QProgressBar *m_bar;
	QLabel *m_time;
	QWidget *m_transport;
	QToolButton *m_prev;
	QToolButton *m_play;
	QToolButton *m_next;
	QLabel *m_queueLine;
	QLabel *m_empty;
	QWidget *m_trackBox;
};

} // namespace spindle::ui
