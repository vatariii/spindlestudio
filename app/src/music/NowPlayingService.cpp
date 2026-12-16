// SPDX-License-Identifier: GPL-2.0-or-later
#include "music/NowPlayingService.hpp"

#include "music/GsmtcReader.hpp"

#include <QDateTime>
#include <QMetaObject>
#include <QTimer>
#include <QTimeZone>

#include <cstring>

namespace spindle::music {

namespace {

NowPlaying::PlaybackStatus toStatus(GsmtcStatus status)
{
	switch (status) {
	case GsmtcStatus::Stopped:
		return NowPlaying::Stopped;
	case GsmtcStatus::Playing:
		return NowPlaying::Playing;
	case GsmtcStatus::Paused:
		return NowPlaying::Paused;
	case GsmtcStatus::Changing:
		return NowPlaying::Changing;
	case GsmtcStatus::Closed:
		return NowPlaying::Closed;
	case GsmtcStatus::Unknown:
		break;
	}
	return NowPlaying::Unknown;
}

QString qs(const std::wstring &s)
{
	return QString::fromStdWString(s);
}

} // namespace

NowPlayingService::NowPlayingService(QObject *parent) : QObject(parent)
{
	qRegisterMetaType<NowPlaying>();
	m_current.reason = QStringLiteral("Not reading Windows media controls yet.");
	m_reader = std::make_unique<GsmtcReader>([this](const GsmtcSnapshot &snap) { onSnapshot(snap); });
}

NowPlayingService::~NowPlayingService()
{
	// Join the reader thread before any member goes away: its callback uses
	// m_artworkSource / m_artworkImage and posts to this object.
	if (m_reader)
		m_reader->stop();
}

void NowPlayingService::start()
{
	if (m_reader->start())
		return;
	// The last run is still ending: ask again shortly instead of waiting on
	// the UI thread (MUS-1).
	QTimer::singleShot(100, this, [this]() {
		if (!m_viewers.isEmpty() && !isRunning())
			start();
	});
}

void NowPlayingService::stop()
{
	// The reader winds down on its own thread; the UI never waits for
	// Windows here (the destructor joins it, or the next start() once it ended).
	m_reader->requestStop();
}

void NowPlayingService::setWanted(const void *viewer, bool wanted)
{
	if (wanted)
		m_viewers.insert(viewer);
	else
		m_viewers.remove(viewer);
	if (!m_viewers.isEmpty() && !isRunning())
		start();
	else if (m_viewers.isEmpty() && isRunning())
		stop();
	if (wanted)
		refreshNow();
}

bool NowPlayingService::isRunning() const
{
	return m_reader && m_reader->running();
}

qint64 NowPlayingService::displayPositionMs() const
{
	return m_current.positionAt(QDateTime::currentDateTimeUtc());
}

bool NowPlayingService::canTogglePlayPause() const
{
	if (!m_current.available)
		return false;
	const NowPlayingControls &c = m_current.controls;
	if (c.playPauseToggle)
		return true;
	return m_current.status == NowPlaying::Playing ? c.pause : c.play;
}

void NowPlayingService::togglePlayPause()
{
	if (m_fixtureActive)
		return;
	if (!isRunning() || !canTogglePlayPause())
		return;
	m_reader->sendCommand(GsmtcCommand::TogglePlayPause, m_current.sourceAppId.toStdWString());
}

void NowPlayingService::next()
{
	if (m_fixtureActive)
		return;
	if (!isRunning() || !canNext())
		return;
	m_reader->sendCommand(GsmtcCommand::Next, m_current.sourceAppId.toStdWString());
}

void NowPlayingService::previous()
{
	if (m_fixtureActive)
		return;
	if (!isRunning() || !canPrevious())
		return;
	m_reader->sendCommand(GsmtcCommand::Previous, m_current.sourceAppId.toStdWString());
}

void NowPlayingService::refreshNow()
{
	if (isRunning())
		m_reader->refreshNow();
}

void NowPlayingService::onSnapshot(const GsmtcSnapshot &s)
{
	// Reader thread. QImage and QString are reentrant; nothing here touches
	// a widget or this object's main-thread state.
	NowPlaying np;
	np.available = s.available;
	np.reason = qs(s.reason);
	np.sourceAppId = qs(s.appId);
	np.sourceAppName = qs(s.appName);
	np.title = qs(s.title);
	np.artist = qs(s.artist);
	np.album = qs(s.album);
	np.albumArtist = qs(s.albumArtist);
	np.positionMs = s.positionMs;
	np.durationMs = s.durationMs;
	if (s.positionUpdatedUnixMs > 0)
		np.positionUpdated = QDateTime::fromMSecsSinceEpoch(s.positionUpdatedUnixMs, QTimeZone::UTC);
	np.status = toStatus(s.status);
	np.rate = s.rate;
	np.controls.playPauseToggle = s.canPlayPauseToggle;
	np.controls.play = s.canPlay;
	np.controls.pause = s.canPause;
	np.controls.next = s.canNext;
	np.controls.previous = s.canPrevious;
	np.trackSerial = s.trackSerial;

	// The reader keeps the same artwork pointer while the cover is unchanged,
	// so the conversion runs once per cover, not once per update.
	if (s.artwork != m_artworkSource) {
		m_artworkSource = s.artwork;
		m_artworkImage = QImage();
		const GsmtcArtwork *art = s.artwork.get();
		if (art && art->width > 0 && art->height > 0 &&
		    art->pixels.size() == static_cast<size_t>(art->width) * art->height * 4) {
			QImage image(static_cast<int>(art->width), static_cast<int>(art->height),
				     QImage::Format_ARGB32_Premultiplied);
			if (!image.isNull()) {
				// Premultiplied BGRA bytes are Format_ARGB32_Premultiplied on
				// little-endian Windows.
				const size_t rowBytes = static_cast<size_t>(art->width) * 4;
				for (uint32_t y = 0; y < art->height; ++y)
					std::memcpy(image.scanLine(static_cast<int>(y)), art->pixels.data() + y * rowBytes,
						    rowBytes);
				m_artworkImage = image;
			}
		}
	}
	np.artwork = m_artworkImage;

	QMetaObject::invokeMethod(this, [this, np]() { apply(np); }, Qt::QueuedConnection);
}

void NowPlayingService::setFixture(const NowPlaying *fixture)
{
	if (fixture) {
		if (!m_fixtureActive)
			m_real = m_current;
		m_fixtureActive = true;
		NowPlaying np = *fixture;
		np.trackSerial = m_current.trackSerial + 1;
		m_current = np;
		emit trackChanged();
		emit changed();
		return;
	}
	if (!m_fixtureActive)
		return;
	m_fixtureActive = false;
	NowPlaying real = m_real;
	real.trackSerial = m_current.trackSerial + 1;
	m_current = real;
	emit trackChanged();
	emit changed();
}

void NowPlayingService::apply(const NowPlaying &np)
{
	if (m_fixtureActive) {
		m_real = np;
		return;
	}
	const bool track = np.available != m_current.available || np.trackSerial != m_current.trackSerial ||
			   np.sourceAppId != m_current.sourceAppId;
	m_current = np;
	if (track)
		emit trackChanged();
	emit changed();
}

} // namespace spindle::music
