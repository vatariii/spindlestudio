// SPDX-License-Identifier: GPL-2.0-or-later
//
// Now-playing value types shared by the music services and the Music page.
//
// The data comes from Windows' Global System Media Transport Controls
// (GSMTC), read locally by GsmtcReader. Nothing here involves the network.
#pragma once

#include <QDateTime>
#include <QImage>
#include <QMetaType>
#include <QString>

#include <algorithm>

namespace spindle::music {

// What the chosen media session says it can do right now. Controls are only
// ever invoked on an explicit user click, and only when the flag is true.
struct NowPlayingControls {
	bool playPauseToggle = false;
	bool play = false;
	bool pause = false;
	bool next = false;
	bool previous = false;
};

struct NowPlaying {
	enum PlaybackStatus { Stopped, Playing, Paused, Changing, Closed, Unknown };

	// False when Windows reports no media session, or GSMTC itself failed;
	// `reason` then says which, in words for the UI.
	bool available = false;
	QString reason;

	QString sourceAppId;   // AppUserModelID exactly as Windows reports it
	QString sourceAppName; // friendly: "Apple Music", "Spotify", "Google Chrome", ...
	QString title;
	QString artist;
	QString album;
	QString albumArtist;
	QImage artwork; // at most 512 px on the longer side, aspect kept; null when the app gave none

	qint64 positionMs = 0;      // at positionUpdated
	qint64 durationMs = 0;      // 0 when the app does not report a timeline
	QDateTime positionUpdated;  // UTC; when the app last reported positionMs
	PlaybackStatus status = Unknown;
	double rate = 1.0;
	NowPlayingControls controls;

	// Increments whenever the track identity (app, title, artist, album)
	// changes, so views can tell a new song from a progress update.
	quint64 trackSerial = 0;

	bool hasTrack() const { return available && !title.isEmpty(); }

	// Position for display: the reported position plus the time elapsed since
	// it was reported, while playing. Clamped to [0, duration].
	qint64 positionAt(const QDateTime &nowUtc) const
	{
		qint64 pos = positionMs;
		if (status == Playing && positionUpdated.isValid()) {
			const qint64 elapsed = std::max<qint64>(0, positionUpdated.msecsTo(nowUtc));
			pos += static_cast<qint64>(static_cast<double>(elapsed) * (rate > 0.0 ? rate : 1.0));
		}
		if (durationMs > 0)
			pos = std::min(pos, durationMs);
		return std::max<qint64>(0, pos);
	}
};

inline QString playbackStatusText(NowPlaying::PlaybackStatus status)
{
	switch (status) {
	case NowPlaying::Playing:
		return QStringLiteral("Playing");
	case NowPlaying::Paused:
		return QStringLiteral("Paused");
	case NowPlaying::Stopped:
		return QStringLiteral("Stopped");
	case NowPlaying::Changing:
		return QStringLiteral("Changing track");
	case NowPlaying::Closed:
		return QStringLiteral("Closed");
	case NowPlaying::Unknown:
		break;
	}
	return QStringLiteral("Unknown");
}

} // namespace spindle::music

Q_DECLARE_METATYPE(spindle::music::NowPlaying)
