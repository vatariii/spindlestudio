// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/broadcast/NowPlayingDock.hpp"

#include "music/NowPlayingService.hpp"
#include "music/SpindleQueue.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

namespace spindle::ui {

using music::NowPlaying;

namespace {

QString clock(qint64 ms)
{
	const qint64 s = qMax<qint64>(0, ms / 1000);
	return QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0'));
}

QPixmap rounded(const QImage &image, int side, qreal dpr)
{
	QPixmap out(QSize(side, side) * dpr);
	out.setDevicePixelRatio(dpr);
	out.fill(Qt::transparent);
	QPainter p(&out);
	p.setRenderHint(QPainter::Antialiasing);
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	QPainterPath clip;
	clip.addRoundedRect(QRectF(0, 0, side, side), 8, 8);
	p.setClipPath(clip);
	const QImage scaled = image.scaled(QSize(side, side) * dpr, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
	const QPointF offset((scaled.width() / dpr - side) / 2.0, (scaled.height() / dpr - side) / 2.0);
	QImage s2 = scaled;
	s2.setDevicePixelRatio(dpr);
	p.drawImage(QPointF(-offset.x(), -offset.y()), s2);
	return out;
}

} // namespace

NowPlayingDock::NowPlayingDock(music::NowPlayingService *nowPlaying, music::SpindleQueue *queue, QWidget *parent)
	: QFrame(parent),
	  m_np(nowPlaying),
	  m_queue(queue)
{
	setAccessibleName(QStringLiteral("Now playing"));
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(12, 12, 12, 12);
	lay->setSpacing(12);

	m_trackBox = new QWidget(this);
	auto *track = new QHBoxLayout(m_trackBox);
	track->setContentsMargins(0, 0, 0, 0);
	track->setSpacing(12);
	m_art = new QLabel(m_trackBox);
	m_art->setObjectName(QStringLiteral("Artwork"));
	m_art->setFixedSize(72, 72);
	m_art->setAlignment(Qt::AlignCenter);
	track->addWidget(m_art, 0, Qt::AlignTop);
	auto *texts = new QVBoxLayout;
	texts->setSpacing(2);
	m_title = elidedLabel(QString(), m_trackBox);
	m_title->setObjectName(QStringLiteral("Track"));
	m_artist = elidedLabel(QString(), m_trackBox);
	m_artist->setObjectName(QStringLiteral("Metric"));
	auto *chips = new QHBoxLayout;
	chips->setSpacing(6);
	m_provider = chip(QString(), QStringLiteral("accent"), m_trackBox);
	m_state = chip(QString(), QString(), m_trackBox);
	chips->addWidget(m_provider);
	chips->addWidget(m_state);
	chips->addStretch(1);
	texts->addWidget(m_title);
	texts->addWidget(m_artist);
	texts->addSpacing(4);
	texts->addLayout(chips);
	track->addLayout(texts, 1);
	lay->addWidget(m_trackBox);

	auto *progress = new QHBoxLayout;
	progress->setSpacing(8);
	m_bar = new QProgressBar(this);
	m_bar->setTextVisible(false);
	m_bar->setFixedHeight(6);
	m_bar->setRange(0, 1000);
	m_bar->setAccessibleName(QStringLiteral("Track progress"));
	m_time = label(QString(), "ReadoutMuted", this);
	progress->addWidget(m_bar, 1);
	progress->addWidget(m_time);
	lay->addLayout(progress);

	m_transport = new QWidget(this);
	auto *tr = new QHBoxLayout(m_transport);
	tr->setContentsMargins(0, 0, 0, 0);
	tr->setSpacing(4);
	m_prev = toolButton(QStringLiteral("previous"), QStringLiteral("Previous track"), m_transport);
	m_play = toolButton(QStringLiteral("play"), QStringLiteral("Play or pause"), m_transport);
	m_next = toolButton(QStringLiteral("next"), QStringLiteral("Next track (skips the song in the music app)"), m_transport);
	for (QToolButton *b : {m_prev, m_play, m_next})
		b->setFixedSize(32, 32);
	tr->addStretch(1);
	tr->addWidget(m_prev);
	tr->addWidget(m_play);
	tr->addWidget(m_next);
	tr->addStretch(1);
	lay->addWidget(m_transport);

	m_empty = label(QString(), "Muted", this);
	m_empty->setWordWrap(true);
	lay->addWidget(m_empty);

	lay->addWidget(divider(this));
	m_queueLine = label(QString(), "Hint", this);
	m_queueLine->setWordWrap(true);
	lay->addWidget(m_queueLine);
	auto *open = button(QStringLiteral("Open Music"), QStringLiteral("ghost"), this);
	open->setIcon(icon(QStringLiteral("music")));
	open->setToolTip(QStringLiteral("Requests, Spindle and the Tonearm overlay"));
	lay->addWidget(open, 0, Qt::AlignLeft);
	lay->addStretch(1);

	connect(open, &QPushButton::clicked, this, &NowPlayingDock::openMusicRequested);
	connect(m_prev, &QToolButton::clicked, this, [this]() { m_np->previous(); });
	connect(m_play, &QToolButton::clicked, this, [this]() { m_np->togglePlayPause(); });
	connect(m_next, &QToolButton::clicked, this, [this]() { m_np->next(); });
	if (m_np)
		connect(m_np, &music::NowPlayingService::changed, this, &NowPlayingDock::refresh);
	if (m_queue)
		connect(m_queue, &music::SpindleQueue::changed, this, &NowPlayingDock::refreshQueue);
	m_progress.setInterval(1000);
	connect(&m_progress, &QTimer::timeout, this, &NowPlayingDock::tickProgress);
	refresh();
	refreshQueue();
}

void NowPlayingDock::showEvent(QShowEvent *event)
{
	QFrame::showEvent(event);
	if (m_np)
		m_np->setWanted(this, true);
	if (m_queue)
		m_queue->setWanted(this, true);
	refresh();
	refreshQueue();
}

void NowPlayingDock::hideEvent(QHideEvent *event)
{
	QFrame::hideEvent(event);
	m_progress.stop();
	if (m_np)
		m_np->setWanted(this, false);
	if (m_queue)
		m_queue->setWanted(this, false);
}

void NowPlayingDock::refresh()
{
	if (!m_np)
		return;
	const NowPlaying &np = m_np->current();
	const bool track = np.hasTrack();
	m_trackBox->setVisible(track);
	m_bar->setVisible(track && np.durationMs > 0);
	m_time->setVisible(track);
	m_empty->setVisible(!track);
	if (!track) {
		m_empty->setText(np.available ? QStringLiteral("Nothing is playing in %1.").arg(np.sourceAppName)
					      : (np.reason.isEmpty() ? QStringLiteral("Nothing is playing.") : np.reason));
		m_transport->setVisible(false);
		m_progress.stop();
		return;
	}
	setElidedText(m_title, np.title);
	QStringList by;
	if (!np.artist.isEmpty())
		by << np.artist;
	if (!np.album.isEmpty())
		by << np.album;
	setElidedText(m_artist, by.join(QStringLiteral(" · ")));
	m_provider->setText(np.sourceAppName.isEmpty() ? QStringLiteral("Media app") : np.sourceAppName);
	QString state;
	QString tone;
	switch (np.status) {
	case NowPlaying::Playing:
		state = QStringLiteral("Playing");
		tone = QStringLiteral("live");
		break;
	case NowPlaying::Paused:
		state = QStringLiteral("Paused");
		break;
	case NowPlaying::Changing:
		state = QStringLiteral("Changing");
		break;
	case NowPlaying::Stopped:
	case NowPlaying::Closed:
		state = QStringLiteral("Stopped");
		break;
	case NowPlaying::Unknown:
		state = QStringLiteral("Unknown state");
		break;
	}
	m_state->setText(state);
	setTone(m_state, tone);
	if (np.trackSerial != m_artSerial || m_art->pixmap().isNull() != np.artwork.isNull()) {
		m_artSerial = np.trackSerial;
		if (np.artwork.isNull()) {
			m_art->setPixmap(icon(QStringLiteral("music"), theme::text2).pixmap(QSize(28, 28)));
		} else {
			m_art->setPixmap(rounded(np.artwork, 70, devicePixelRatioF()));
		}
	}
	const bool canPlay = m_np->canTogglePlayPause();
	m_prev->setVisible(m_np->canPrevious());
	m_next->setVisible(m_np->canNext());
	m_play->setVisible(canPlay);
	m_play->setIcon(icon(np.status == NowPlaying::Playing ? QStringLiteral("pause") : QStringLiteral("play")));
	m_play->setToolTip(np.status == NowPlaying::Playing ? QStringLiteral("Pause") : QStringLiteral("Play"));
	m_play->setAccessibleName(m_play->toolTip());
	m_transport->setVisible(canPlay || m_np->canNext() || m_np->canPrevious());
	tickProgress();
	if (np.status == NowPlaying::Playing && isVisible())
		m_progress.start();
	else
		m_progress.stop();
}

void NowPlayingDock::tickProgress()
{
	if (!m_np)
		return;
	const NowPlaying &np = m_np->current();
	const qint64 pos = m_np->displayPositionMs();
	if (np.durationMs > 0) {
		m_bar->setValue(int(1000.0 * double(pos) / double(np.durationMs)));
		m_time->setText(QStringLiteral("%1 / %2").arg(clock(pos), clock(np.durationMs)));
	} else {
		m_time->setText(clock(pos));
	}
}

void NowPlayingDock::refreshQueue()
{
	if (!m_queue) {
		m_queueLine->setText(QStringLiteral("Spindle requests are not available in this build."));
		return;
	}
	using Status = music::SpindleQueueSnapshot::Status;
	const auto &snap = m_queue->snapshot();
	m_queueLine->setToolTip(snap.reason);
	switch (snap.status) {
	case Status::NotInstalled:
		m_queueLine->setText(QStringLiteral("Spindle: not installed on this PC. Requests stay off."));
		return;
	case Status::Unavailable:
		m_queueLine->setText(QStringLiteral("Spindle: the queue cannot be read right now."));
		return;
	case Status::UnsupportedVersion:
		m_queueLine->setText(QStringLiteral("Spindle: this Spindle version's queue is not supported."));
		return;
	case Status::Ok:
		break;
	}
	const int count = snap.active.size();
	QString line = count == 0 ? QStringLiteral("Requests: none in line")
				  : QStringLiteral("Requests: %1 in line").arg(count);
	if (snap.needsLook > 0)
		line += QStringLiteral(" · %1 need a look").arg(snap.needsLook);
	line += snap.spindleRunning ? QStringLiteral(" · Spindle running") : QStringLiteral(" · Spindle closed");
	m_queueLine->setText(line);
}

} // namespace spindle::ui
