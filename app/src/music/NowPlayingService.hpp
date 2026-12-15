// SPDX-License-Identifier: GPL-2.0-or-later
//
// NowPlayingService: the Qt face of GsmtcReader. Owns the reader thread and
// delivers its snapshots on the Qt main thread (queued), with the cover
// already converted to a QImage off the UI thread.
//
// Source of truth: Windows' media controls (GSMTC), read locally. Tonearm,
// the OBS overlay source, reads the same Windows source on its own and has no
// API for its state, so this service is Spindle Studio's own, independent
// reading. Nothing here uses the network.
//
// Playback controls (play/pause, next, previous) exist only as methods the
// UI calls when the user clicks an explicit control. The service never calls
// them by itself, and the reader refuses them unless the session that is
// shown still reports that control as enabled.
#pragma once

#include "music/NowPlayingTypes.hpp"

#include <QObject>
#include <QSet>

#include <memory>

namespace spindle::music {

class GsmtcReader;
struct GsmtcSnapshot;
struct GsmtcArtwork;

class NowPlayingService final : public QObject {
	Q_OBJECT

public:
	explicit NowPlayingService(QObject *parent = nullptr);
	~NowPlayingService() override; // stops the reader (joins its thread)

	// Starts reading Windows media controls. Idempotent; cheap while nothing
	// changes (event driven, with a 5 s safety refresh).
	void start();
	void stop();
	bool isRunning() const;

	// Shared demand: every view that shows now playing (the Music page, the
	// Broadcast dock) says when it wants the reader. It runs while at least
	// one view wants it and stops when none does, so two visible views share
	// one reader instead of polling twice.
	void setWanted(const void *viewer, bool wanted);
	int viewers() const { return m_viewers.size(); }

	const NowPlaying &current() const { return m_current; }
	// Position for display: the last reported position plus the time since,
	// while playing; clamped to the duration.
	qint64 displayPositionMs() const;

	// Capabilities of the session in current(), as the app reports them.
	bool canTogglePlayPause() const;
	bool canNext() const { return m_current.available && m_current.controls.next; }
	bool canPrevious() const { return m_current.available && m_current.controls.previous; }

	// Explicit user actions only (a click on a visible control). Never called
	// automatically. Each is ignored when the capability above is false.
	void togglePlayPause();
	void next();
	void previous();

	// Asks the reader for an immediate refresh (for example when a page that
	// shows the data becomes visible).
	void refreshNow();

	// QA screenshots only: shows an invented track instead of the real
	// player. While set, real updates are held back and the transport
	// actions do nothing. nullptr returns to the real player.
	void setFixture(const NowPlaying *fixture);
	bool hasFixture() const { return m_fixtureActive; }

signals:
	// Every change: metadata, status, position report, cover or availability.
	void changed();
	// The track identity (app, title, artist, album) changed.
	void trackChanged();

private:
	void onSnapshot(const GsmtcSnapshot &snap); // reader thread
	void apply(const NowPlaying &np);           // main thread

	std::unique_ptr<GsmtcReader> m_reader;
	NowPlaying m_current;
	NowPlaying m_real; // last real snapshot, kept while a fixture is shown
	bool m_fixtureActive = false;
	QSet<const void *> m_viewers;

	// Reader-thread side: the cover converted once per new artwork pointer.
	std::shared_ptr<const GsmtcArtwork> m_artworkSource;
	QImage m_artworkImage;
};

} // namespace spindle::music
