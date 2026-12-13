// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/music/MusicPage.hpp"

#include "app/Studio.hpp"
#include "music/NowPlayingService.hpp"
#include "music/SpindleQueue.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace spindle::ui {

using music::NowPlaying;
using music::SpindleQueueSnapshot;
using music::SpindleRequest;

namespace {

constexpr int kArtworkSide = 168;
constexpr int kMaxQueueRows = 50;
constexpr int kRecentRows = 5;
constexpr int kItemIdRole = Qt::UserRole + 1;
const char *const kTonearmType = "tonearm_now_playing";

struct Choice {
	const char *id;
	const char *label;
};

// Tonearm's own preset and layout ids (src/core/style.cpp, src/obs/settings.cpp).
// A value stored on a source that is not listed here (a newer preset, or
// "arcade" from the Arcade build) is added to the list when it is seen.
const Choice kPresets[] = {
	{"glass", "Glass"},         {"minimal", "Minimal"}, {"neon", "Neon"},           {"editorial", "Editorial"},
	{"turntable", "Turntable"}, {"apex", "Apex"},       {"halo", "Halo"},           {"frequency", "Frequency"},
	{"chromatic", "Chromatic"},
};
const Choice kLayouts[] = {
	{"compact", "Compact"},
	{"expanded", "Expanded"},
	{"square", "Square"},
	{"vertical", "Vertical"},
};

QFrame *card(QWidget *parent, const QString &title, QVBoxLayout **body)
{
	auto *c = panel(parent, "Card");
	auto *lay = new QVBoxLayout(c);
	lay->setContentsMargins(16, 14, 16, 14);
	lay->setSpacing(10);
	if (!title.isEmpty())
		lay->addWidget(label(title, "SectionTitle", c));
	*body = lay;
	return c;
}

QLabel *wrapped(const QString &text, const char *objectName, QWidget *parent)
{
	auto *l = label(text, objectName, parent);
	l->setWordWrap(true);
	return l;
}

// m:ss, or h:mm:ss for long tracks.
QString clock(qint64 ms)
{
	const qint64 s = std::max<qint64>(0, ms) / 1000;
	if (s >= 3600)
		return QStringLiteral("%1:%2:%3")
			.arg(s / 3600)
			.arg((s / 60) % 60, 2, 10, QLatin1Char('0'))
			.arg(s % 60, 2, 10, QLatin1Char('0'));
	return QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0'));
}

QString ago(const QDateTime &when)
{
	if (!when.isValid())
		return QString();
	const qint64 secs = when.secsTo(QDateTime::currentDateTimeUtc());
	if (secs < 60)
		return QStringLiteral("just now");
	if (secs < 3600)
		return QStringLiteral("%1 min ago").arg(secs / 60);
	if (secs < 86400)
		return QStringLiteral("%1 h ago").arg(secs / 3600);
	return QLocale().toString(when.toLocalTime().date(), QLocale::ShortFormat);
}

QString statusTone(NowPlaying::PlaybackStatus status)
{
	switch (status) {
	case NowPlaying::Playing:
		return QStringLiteral("live");
	case NowPlaying::Changing:
		return QStringLiteral("accent");
	default:
		return QString();
	}
}

QString stateTone(SpindleRequest::State state)
{
	switch (state) {
	case SpindleRequest::State::InAppleMusic:
	case SpindleRequest::State::Accepted:
		return QStringLiteral("live");
	case SpindleRequest::State::Placing:
	case SpindleRequest::State::Confirming:
		return QStringLiteral("accent");
	case SpindleRequest::State::NeedsLook:
		return QStringLiteral("warn");
	default:
		return QString();
	}
}

QString titleLine(const SpindleRequest &r)
{
	const QString title = r.title.isEmpty() ? QStringLiteral("Untitled") : r.title;
	return r.artist.isEmpty() ? title : title + QStringLiteral(" — ") + r.artist;
}

// The cover scaled to fit a square box with its aspect ratio kept, corners
// rounded to 8 px, rendered at the screen's device pixel ratio.
QPixmap roundedArtwork(const QImage &image, int side, qreal dpr)
{
	const QSize box(qRound(side * dpr), qRound(side * dpr));
	const QSize target = image.size().scaled(box, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
	const QImage scaled = image.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
	QPixmap pixmap(target);
	pixmap.fill(Qt::transparent);
	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setRenderHint(QPainter::SmoothPixmapTransform);
	QPainterPath path;
	path.addRoundedRect(QRectF(QPointF(0, 0), QSizeF(target)), 8.0 * dpr, 8.0 * dpr);
	painter.setClipPath(path);
	painter.drawImage(QPoint(0, 0), scaled);
	painter.end();
	pixmap.setDevicePixelRatio(dpr);
	return pixmap;
}

void clearLayout(QVBoxLayout *lay)
{
	while (QLayoutItem *item = lay->takeAt(0)) {
		if (QWidget *w = item->widget()) {
			w->hide();
			w->deleteLater();
		}
		delete item;
	}
}

QString capitalized(const QString &id)
{
	if (id.isEmpty())
		return id;
	return id.left(1).toUpper() + id.mid(1);
}

} // namespace

MusicPage::MusicPage(Studio *studio, music::NowPlayingService *nowPlaying, music::SpindleQueue *queue, QWidget *parent)
	: QScrollArea(parent),
	  m_studio(studio),
	  m_nowPlaying(nowPlaying),
	  m_queue(queue)
{
	setWidgetResizable(true);
	setFrameShape(QFrame::NoFrame);
	auto *content = new QWidget(this);
	auto *lay = new QVBoxLayout(content);
	lay->setContentsMargins(28, 24, 28, 24);
	lay->setSpacing(16);
	lay->addWidget(label(QStringLiteral("Music"), "PageTitle", content));
	lay->addWidget(wrapped(QStringLiteral("What is playing, Spindle's request queue and the Tonearm overlay. All of it "
					      "is read on this PC; nothing on this page uses the internet."),
			       "Muted", content));
	lay->addWidget(buildNowPlaying(content));
	lay->addWidget(buildQueue(content));
	auto *row = new QHBoxLayout;
	row->setSpacing(14);
	row->addWidget(buildOverlay(content), 3);
	row->addWidget(buildRouting(content), 2);
	lay->addLayout(row);
	lay->addStretch(1);
	setWidget(content);

	m_progressTimer.setInterval(500);
	m_progressTimer.setTimerType(Qt::CoarseTimer);
	connect(&m_progressTimer, &QTimer::timeout, this, &MusicPage::refreshProgress);

	m_overlayRefresh.setSingleShot(true);
	m_overlayRefresh.setInterval(0);
	connect(&m_overlayRefresh, &QTimer::timeout, this, &MusicPage::refreshOverlay);

	if (m_nowPlaying)
		connect(m_nowPlaying, &music::NowPlayingService::changed, this, [this]() {
			if (isVisible())
				refreshNowPlaying();
		});
	if (m_queue)
		connect(m_queue, &music::SpindleQueue::changed, this, [this]() {
			if (isVisible())
				refreshQueue();
		});
	if (engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr) {
		connect(e, &engine::BroadcastEngine::scenesChanged, this, &MusicPage::scheduleOverlayRefresh);
		connect(e, &engine::BroadcastEngine::currentSceneChanged, this, &MusicPage::scheduleOverlayRefresh);
		connect(e, &engine::BroadcastEngine::sceneItemsChanged, this, &MusicPage::scheduleOverlayRefresh);
		connect(e, &engine::BroadcastEngine::collectionLoaded, this, &MusicPage::scheduleOverlayRefresh);
	}
}

// --- visibility ----------------------------------------------------------------

void MusicPage::showEvent(QShowEvent *event)
{
	QScrollArea::showEvent(event);
	if (m_nowPlaying) {
		if (!m_nowPlaying->isRunning()) {
			m_nowPlaying->start();
			m_startedNowPlaying = true;
		}
		m_nowPlaying->refreshNow();
	}
	if (m_queue)
		m_queue->setPollingEnabled(true);
	refreshNowPlaying();
	refreshQueue();
	refreshOverlay();
}

void MusicPage::hideEvent(QHideEvent *event)
{
	QScrollArea::hideEvent(event);
	m_progressTimer.stop();
	m_overlayRefresh.stop();
	if (m_queue)
		m_queue->setPollingEnabled(false);
	if (m_nowPlaying && m_startedNowPlaying) {
		m_nowPlaying->stop();
		m_startedNowPlaying = false;
	}
}

// --- now playing ------------------------------------------------------------------

QWidget *MusicPage::buildNowPlaying(QWidget *parent)
{
	QVBoxLayout *body = nullptr;
	auto *c = card(parent, QStringLiteral("Now playing"), &body);

	m_npTrack = new QWidget(c);
	auto *row = new QHBoxLayout(m_npTrack);
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(18);
	m_artwork = new QLabel(m_npTrack);
	m_artwork->setFixedSize(kArtworkSide, kArtworkSide);
	m_artwork->setAlignment(Qt::AlignCenter);
	m_artwork->setStyleSheet(QStringLiteral("background: %1; border-radius: 8px;").arg(theme::bg2.name()));
	m_artwork->setAccessibleName(QStringLiteral("Cover art"));
	row->addWidget(m_artwork, 0, Qt::AlignTop);

	auto *info = new QVBoxLayout;
	info->setContentsMargins(0, 0, 0, 0);
	info->setSpacing(6);
	auto *chips = new QHBoxLayout;
	chips->setSpacing(6);
	m_appChip = chip(QString(), QString(), m_npTrack);
	m_statusChip = chip(QString(), QString(), m_npTrack);
	chips->addWidget(m_appChip);
	chips->addWidget(m_statusChip);
	chips->addStretch(1);
	info->addLayout(chips);

	m_title = elidedLabel(QString(), m_npTrack);
	m_title->setObjectName(QStringLiteral("SectionTitle"));
	m_artist = elidedLabel(QString(), m_npTrack);
	m_artist->setObjectName(QStringLiteral("Value"));
	m_album = elidedLabel(QString(), m_npTrack);
	m_album->setObjectName(QStringLiteral("Muted"));
	info->addWidget(m_title);
	info->addWidget(m_artist);
	info->addWidget(m_album);
	info->addSpacing(6);

	m_progressRow = new QWidget(m_npTrack);
	auto *progress = new QHBoxLayout(m_progressRow);
	progress->setContentsMargins(0, 0, 0, 0);
	progress->setSpacing(10);
	m_elapsed = label(QStringLiteral("0:00"), "Metric", m_progressRow);
	m_duration = label(QStringLiteral("0:00"), "Metric", m_progressRow);
	const int clockWidth = m_elapsed->fontMetrics().horizontalAdvance(QStringLiteral("00:00:00")) + 4;
	m_elapsed->setMinimumWidth(clockWidth);
	m_elapsed->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	m_duration->setMinimumWidth(clockWidth);
	m_progress = new QProgressBar(m_progressRow);
	m_progress->setRange(0, 1000);
	m_progress->setTextVisible(false);
	m_progress->setFixedHeight(6);
	m_progress->setAccessibleName(QStringLiteral("Track progress"));
	progress->addWidget(m_elapsed);
	progress->addWidget(m_progress, 1);
	progress->addWidget(m_duration);
	info->addWidget(m_progressRow);

	auto *transport = new QHBoxLayout;
	transport->setSpacing(4);
	m_previous = toolButton(QStringLiteral("previous"), QStringLiteral("Previous track"), m_npTrack);
	m_playPause = toolButton(QStringLiteral("play"), QStringLiteral("Play"), m_npTrack);
	m_next = toolButton(QStringLiteral("next"), QStringLiteral("Next track"), m_npTrack);
	m_previous->setIconSize(QSize(20, 20));
	m_playPause->setIconSize(QSize(24, 24));
	m_next->setIconSize(QSize(20, 20));
	// Explicit clicks only; each is ignored unless the app still offers it.
	connect(m_previous, &QToolButton::clicked, this, [this]() {
		if (m_nowPlaying)
			m_nowPlaying->previous();
	});
	connect(m_playPause, &QToolButton::clicked, this, [this]() {
		if (m_nowPlaying)
			m_nowPlaying->togglePlayPause();
	});
	connect(m_next, &QToolButton::clicked, this, [this]() {
		if (m_nowPlaying)
			m_nowPlaying->next();
	});
	transport->addWidget(m_previous);
	transport->addWidget(m_playPause);
	transport->addWidget(m_next);
	transport->addSpacing(8);
	m_controlsHint = label(QString(), "Hint", m_npTrack);
	transport->addWidget(m_controlsHint);
	transport->addStretch(1);
	info->addLayout(transport);
	info->addStretch(1);
	row->addLayout(info, 1);
	body->addWidget(m_npTrack);

	m_npEmpty = new QWidget(c);
	auto *empty = new QHBoxLayout(m_npEmpty);
	empty->setContentsMargins(0, 4, 0, 4);
	empty->setSpacing(14);
	auto *glyph = new QLabel(m_npEmpty);
	glyph->setPixmap(icon(QStringLiteral("music"), theme::text2).pixmap(QSize(28, 28)));
	empty->addWidget(glyph, 0, Qt::AlignTop);
	auto *emptyText = new QVBoxLayout;
	emptyText->setSpacing(4);
	emptyText->addWidget(
		wrapped(QStringLiteral("Nothing is playing in a media app that reports to Windows"), "Value", m_npEmpty));
	m_npEmptyDetail = wrapped(QString(), "Hint", m_npEmpty);
	emptyText->addWidget(m_npEmptyDetail);
	emptyText->addWidget(wrapped(QStringLiteral("Apple Music, Spotify, most browsers and many players report what they "
						    "play to Windows. Spindle Studio reads that on this PC and does not "
						    "contact any music service."),
				     "Muted", m_npEmpty));
	empty->addLayout(emptyText, 1);
	body->addWidget(m_npEmpty);
	m_npTrack->hide();
	return c;
}

void MusicPage::refreshNowPlaying()
{
	if (!m_nowPlaying) {
		m_npTrack->hide();
		m_npEmpty->show();
		m_npEmptyDetail->setText(QStringLiteral("Now playing is not available in this session."));
		return;
	}
	const NowPlaying &np = m_nowPlaying->current();
	const bool track = np.hasTrack();
	m_npTrack->setVisible(track);
	m_npEmpty->setVisible(!track);
	if (!track) {
		QString detail;
		if (np.available && !np.sourceAppName.isEmpty())
			detail = QStringLiteral("%1 is open but does not report a track right now.").arg(np.sourceAppName);
		else if (!np.reason.isEmpty() && !np.reason.startsWith(QLatin1String("Nothing is playing")))
			detail = np.reason;
		m_npEmptyDetail->setText(detail);
		m_npEmptyDetail->setVisible(!detail.isEmpty());
		updateProgressTimer();
		return;
	}

	const QString app = np.sourceAppName.isEmpty() ? QStringLiteral("the media app") : np.sourceAppName;
	m_appChip->setText(np.sourceAppName.isEmpty() ? QStringLiteral("Media app") : np.sourceAppName);
	m_appChip->setToolTip(np.sourceAppId.isEmpty() ? QString()
						       : QStringLiteral("Windows media session: %1").arg(np.sourceAppId));
	m_statusChip->setText(music::playbackStatusText(np.status));
	setTone(m_statusChip, statusTone(np.status));
	setElidedText(m_title, np.title);
	setElidedText(m_artist, np.artist);
	m_artist->setVisible(!np.artist.isEmpty());
	setElidedText(m_album, np.album);
	m_album->setVisible(!np.album.isEmpty());
	refreshArtwork();

	m_progressRow->setVisible(np.durationMs > 0);
	refreshProgress();

	const bool playing = np.status == NowPlaying::Playing;
	if (m_playIconState != (playing ? 1 : 0)) {
		m_playIconState = playing ? 1 : 0;
		m_playPause->setIcon(icon(playing ? QStringLiteral("pause") : QStringLiteral("play")));
	}
	const QString toggleText = playing ? QStringLiteral("Pause %1").arg(app) : QStringLiteral("Play in %1").arg(app);
	m_playPause->setToolTip(toggleText);
	m_playPause->setAccessibleName(toggleText);
	m_previous->setToolTip(QStringLiteral("Previous track in %1").arg(app));
	m_previous->setAccessibleName(m_previous->toolTip());
	m_next->setToolTip(QStringLiteral("Next track in %1").arg(app));
	m_next->setAccessibleName(m_next->toolTip());
	m_playPause->setVisible(m_nowPlaying->canTogglePlayPause());
	m_previous->setVisible(m_nowPlaying->canPrevious());
	m_next->setVisible(m_nowPlaying->canNext());
	const bool anyControl = m_playPause->isVisibleTo(m_npTrack) || m_previous->isVisibleTo(m_npTrack) ||
				m_next->isVisibleTo(m_npTrack);
	m_controlsHint->setText(anyControl ? QStringLiteral("Sent to %1 only when you click.").arg(app)
					   : QStringLiteral("%1 offers no playback controls to Windows.").arg(app));
	updateProgressTimer();
}

void MusicPage::refreshProgress()
{
	if (!m_nowPlaying)
		return;
	const NowPlaying &np = m_nowPlaying->current();
	if (!np.hasTrack() || np.durationMs <= 0)
		return;
	const qint64 position = m_nowPlaying->displayPositionMs();
	m_progress->setValue(static_cast<int>(std::clamp<qint64>(position * 1000 / np.durationMs, 0, 1000)));
	m_elapsed->setText(clock(position));
	m_duration->setText(clock(np.durationMs));
}

void MusicPage::refreshArtwork()
{
	const NowPlaying &np = m_nowPlaying->current();
	const qreal dpr = std::max<qreal>(1.0, devicePixelRatioF());
	const qint64 key = np.artwork.isNull() ? 0 : np.artwork.cacheKey();
	if (key == m_artworkKey && qFuzzyCompare(dpr, m_artworkDpr))
		return;
	m_artworkKey = key;
	m_artworkDpr = dpr;
	if (np.artwork.isNull()) {
		m_artwork->setPixmap(icon(QStringLiteral("music"), theme::text2).pixmap(QSize(44, 44), dpr));
		m_artwork->setToolTip(QStringLiteral("No cover art reported"));
	} else {
		m_artwork->setPixmap(roundedArtwork(np.artwork, kArtworkSide, dpr));
		m_artwork->setToolTip(QString());
	}
}

void MusicPage::updateProgressTimer()
{
	bool run = false;
	if (m_nowPlaying && isVisible()) {
		const NowPlaying &np = m_nowPlaying->current();
		run = np.hasTrack() && np.status == NowPlaying::Playing && np.durationMs > 0;
	}
	if (run && !m_progressTimer.isActive())
		m_progressTimer.start();
	else if (!run)
		m_progressTimer.stop();
}

// --- request queue ------------------------------------------------------------------

QWidget *MusicPage::buildQueue(QWidget *parent)
{
	QVBoxLayout *body = nullptr;
	auto *c = card(parent, QString(), &body);
	auto *head = new QHBoxLayout;
	head->setSpacing(8);
	head->addWidget(label(QStringLiteral("Request queue"), "SectionTitle", c));
	head->addWidget(label(QStringLiteral("from Spindle"), "Muted", c));
	head->addStretch(1);
	m_runChip = chip(QString(), QString(), c);
	m_runChip->setToolTip(QStringLiteral("Detected from Spindle's single-instance pipe on this PC, without "
					     "connecting to it."));
	m_dbChip = chip(QString(), QString(), c);
	head->addWidget(m_runChip);
	head->addWidget(m_dbChip);
	auto *refresh = toolButton(QStringLiteral("refresh"), QStringLiteral("Read Spindle's queue again"), c);
	connect(refresh, &QToolButton::clicked, this, [this]() {
		if (m_queue)
			m_queue->refreshNow();
	});
	head->addWidget(refresh);
	body->addLayout(head);

	body->addWidget(wrapped(QStringLiteral("Managed in Spindle. Spindle owns the queue and answers the chat commands; "
					       "Spindle Studio only reads it. Play a request next, skip it or remove it "
					       "in Spindle."),
				"Muted", c));
	m_queueStatus = wrapped(QString(), "Hint", c);
	body->addWidget(m_queueStatus);
	m_queueCounts = label(QString(), "Metric", c);
	body->addWidget(m_queueCounts);

	m_queueList = new QWidget(c);
	m_queueListLay = new QVBoxLayout(m_queueList);
	m_queueListLay->setContentsMargins(0, 0, 0, 0);
	m_queueListLay->setSpacing(2);
	body->addWidget(m_queueList);

	m_recentBox = new QWidget(c);
	auto *recent = new QVBoxLayout(m_recentBox);
	recent->setContentsMargins(0, 6, 0, 0);
	recent->setSpacing(2);
	recent->addWidget(label(QStringLiteral("Recently played or removed"), "PanelTitle", m_recentBox));
	m_recentLay = new QVBoxLayout;
	m_recentLay->setContentsMargins(0, 0, 0, 0);
	m_recentLay->setSpacing(2);
	recent->addLayout(m_recentLay);
	body->addWidget(m_recentBox);

	m_queueUpdated = label(QString(), "Hint", c);
	body->addWidget(m_queueUpdated);
	return c;
}

void MusicPage::refreshQueue()
{
	using Status = SpindleQueueSnapshot::Status;
	if (!m_queue) {
		m_runChip->hide();
		m_dbChip->hide();
		m_queueStatus->setText(QStringLiteral("Spindle's queue is not available in this session."));
		m_queueCounts->hide();
		m_queueList->hide();
		m_recentBox->hide();
		m_queueUpdated->hide();
		return;
	}
	const SpindleQueueSnapshot &s = m_queue->snapshot();
	// Before the worker's first check, show "Reading" rather than a failure.
	const bool notYet = !s.lastChecked.isValid();

	m_runChip->setText(s.spindleRunning ? QStringLiteral("Spindle running") : QStringLiteral("Spindle not running"));
	setTone(m_runChip, s.spindleRunning ? QStringLiteral("live") : QString());
	m_runChip->setVisible(!notYet);

	QString dbText;
	QString dbTone;
	switch (s.status) {
	case Status::Ok:
		dbText = s.stale ? QStringLiteral("Showing last read") : QStringLiteral("Read-only");
		dbTone = s.stale ? QStringLiteral("warn") : QStringLiteral("accent");
		break;
	case Status::NotInstalled:
		dbText = QStringLiteral("Database not found");
		dbTone = QStringLiteral("warn");
		break;
	case Status::UnsupportedVersion:
		dbText = QStringLiteral("Unsupported version");
		dbTone = QStringLiteral("warn");
		break;
	case Status::Unavailable:
		dbText = QStringLiteral("Not available");
		dbTone = QStringLiteral("error");
		break;
	}
	if (notYet) {
		dbText = QStringLiteral("Reading");
		dbTone.clear();
	}
	m_dbChip->setText(dbText);
	setTone(m_dbChip, dbTone);
	m_dbChip->setToolTip(QDir::toNativeSeparators(s.databasePath));
	m_dbChip->show();

	m_queueStatus->setText(s.reason);
	m_queueStatus->setVisible(!s.reason.isEmpty() && !notYet);
	setTone(m_queueStatus, s.status == Status::Ok && !s.stale ? QString() : QStringLiteral("warn"));

	clearLayout(m_queueListLay);
	clearLayout(m_recentLay);
	const bool ok = s.status == Status::Ok;
	m_queueCounts->setVisible(ok);
	m_queueList->setVisible(ok);
	m_recentBox->setVisible(ok && !s.recent.isEmpty());
	if (ok) {
		int waiting = 0;
		int placing = 0;
		int placed = 0;
		for (const SpindleRequest &r : s.active) {
			switch (r.state()) {
			case SpindleRequest::State::InLine:
				++waiting;
				break;
			case SpindleRequest::State::Placing:
			case SpindleRequest::State::Confirming:
				++placing;
				break;
			case SpindleRequest::State::InAppleMusic:
			case SpindleRequest::State::Accepted:
				++placed;
				break;
			default:
				break;
			}
		}
		QStringList parts;
		parts << (s.active.size() == 1 ? QStringLiteral("1 request")
					       : QStringLiteral("%1 requests").arg(s.active.size()));
		if (waiting)
			parts << QStringLiteral("%1 in line").arg(waiting);
		if (placing)
			parts << QStringLiteral("%1 being placed").arg(placing);
		if (placed)
			parts << QStringLiteral("%1 handed to the player").arg(placed);
		if (s.needsLook)
			parts << QStringLiteral("%1 need a look").arg(s.needsLook);
		const int played = s.statusCounts.value(QStringLiteral("played"));
		if (played)
			parts << QStringLiteral("%1 played in total").arg(played);
		m_queueCounts->setText(parts.join(QStringLiteral(" · ")));

		if (s.active.isEmpty())
			m_queueListLay->addWidget(label(QStringLiteral("The queue is empty."), "Muted", m_queueList));
		const int shown = std::min<int>(s.active.size(), kMaxQueueRows);
		for (int i = 0; i < shown; ++i)
			m_queueListLay->addWidget(queueRow(s.active.at(i), m_queueList));
		if (s.active.size() > shown)
			m_queueListLay->addWidget(label(QStringLiteral("%1 more in Spindle").arg(s.active.size() - shown),
							"Hint", m_queueList));
		const int recent = std::min<int>(s.recent.size(), kRecentRows);
		for (int i = 0; i < recent; ++i)
			m_recentLay->addWidget(recentRow(s.recent.at(i), m_recentBox));
	}

	QStringList footer;
	if (s.lastUpdated.isValid())
		footer << QStringLiteral("Last change read at %1").arg(s.lastUpdated.toString(QStringLiteral("HH:mm:ss")));
	footer << (m_queue->pollingEnabled() ? QStringLiteral("checked every 2 s while this page is open")
					      : QStringLiteral("not checked while this page is hidden"));
	m_queueUpdated->setText(footer.join(QStringLiteral(" · ")));
	m_queueUpdated->show();
}

QWidget *MusicPage::queueRow(const SpindleRequest &r, QWidget *parent) const
{
	auto *row = new QFrame(parent);
	auto *h = new QHBoxLayout(row);
	h->setContentsMargins(0, 4, 0, 4);
	h->setSpacing(10);

	auto *position = label(QString::number(r.position), "Metric", row);
	position->setFixedWidth(row->fontMetrics().horizontalAdvance(QStringLiteral("000")) + 4);
	position->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	h->addWidget(position);

	auto *text = new QVBoxLayout;
	text->setSpacing(0);
	auto *title = elidedLabel(titleLine(r), row);
	title->setObjectName(QStringLiteral("Value"));
	QStringList meta;
	const QString who = r.requesterDisplay();
	if (!who.isEmpty())
		meta << who;
	const QString when = ago(r.createdAt);
	if (!when.isEmpty())
		meta << QStringLiteral("requested %1").arg(when);
	if (r.durationMs > 0)
		meta << clock(r.durationMs);
	auto *sub = elidedLabel(meta.join(QStringLiteral(" · ")), row);
	sub->setObjectName(QStringLiteral("Muted"));
	text->addWidget(title);
	text->addWidget(sub);
	h->addLayout(text, 1);

	if (r.isExplicit()) {
		auto *e = chip(QStringLiteral("E"), QString(), row);
		e->setToolTip(QStringLiteral("Explicit, as listed in the Apple Music catalog"));
		e->setAccessibleName(QStringLiteral("Explicit"));
		h->addWidget(e);
	} else if (r.isCleanVersion()) {
		auto *clean = chip(QStringLiteral("Clean"), QString(), row);
		clean->setToolTip(QStringLiteral("The clean version"));
		h->addWidget(clean);
	}
	if (r.cleanRequested && !r.isCleanVersion()) {
		auto *asked = chip(QStringLiteral("Clean requested"), QString(), row);
		asked->setToolTip(QStringLiteral("The requester asked for the clean version."));
		h->addWidget(asked);
	}
	auto *state = chip(r.stateLabel(), stateTone(r.state()), row);
	state->setToolTip(r.stateDetail());
	h->addWidget(state);

	QStringList tip;
	tip << r.stateDetail();
	tip << QStringLiteral("Stored status: %1%2")
		       .arg(r.status, r.deliveryPhase.isEmpty() ? QString()
							   : QStringLiteral(", phase %1").arg(r.deliveryPhase));
	if (r.provider != QLatin1String("apple_music"))
		tip << QStringLiteral("Player: %1").arg(r.providerName());
	if (r.createdAt.isValid())
		tip << QStringLiteral("Requested %1")
			       .arg(QLocale().toString(r.createdAt.toLocalTime(), QLocale::ShortFormat));
	row->setToolTip(tip.join(QLatin1Char('\n')));
	row->setAccessibleName(QStringLiteral("%1. %2, %3, %4")
				       .arg(r.position)
				       .arg(titleLine(r), who.isEmpty() ? QStringLiteral("no requester") : who,
					    r.stateLabel()));
	return row;
}

QWidget *MusicPage::recentRow(const SpindleRequest &r, QWidget *parent) const
{
	auto *row = new QFrame(parent);
	auto *h = new QHBoxLayout(row);
	h->setContentsMargins(0, 2, 0, 2);
	h->setSpacing(10);
	QString text = titleLine(r);
	const QString who = r.requesterDisplay();
	if (!who.isEmpty())
		text += QStringLiteral(" · ") + who;
	auto *line = elidedLabel(text, row);
	line->setObjectName(QStringLiteral("Muted"));
	h->addWidget(line, 1);
	h->addWidget(chip(r.stateLabel(), QString(), row));
	return row;
}

// --- stream overlay (Tonearm) ---------------------------------------------------------

QWidget *MusicPage::buildOverlay(QWidget *parent)
{
	QVBoxLayout *body = nullptr;
	auto *c = card(parent, QStringLiteral("Stream overlay (Tonearm)"), &body);

	m_overlayAvailable = new QWidget(c);
	auto *lay = new QVBoxLayout(m_overlayAvailable);
	lay->setContentsMargins(0, 0, 0, 0);
	lay->setSpacing(10);
	lay->addWidget(wrapped(QStringLiteral("Tonearm draws the now-playing card on stream. It reads Windows' media "
					      "controls on its own, so it shows the same song as above."),
			       "Muted", m_overlayAvailable));
	m_overlayScene = label(QString(), "PanelTitle", m_overlayAvailable);
	lay->addWidget(m_overlayScene);
	m_overlaySource = new QComboBox(m_overlayAvailable);
	m_overlaySource->setAccessibleName(QStringLiteral("Tonearm overlay in this scene"));
	lay->addWidget(m_overlaySource);

	m_overlayControls = new QWidget(m_overlayAvailable);
	auto *form = new QFormLayout(m_overlayControls);
	form->setContentsMargins(0, 0, 0, 0);
	form->setSpacing(8);
	m_preset = new QComboBox(m_overlayControls);
	m_preset->setAccessibleName(QStringLiteral("Overlay preset"));
	for (const Choice &p : kPresets)
		m_preset->addItem(QString::fromLatin1(p.label), QString::fromLatin1(p.id));
	m_layout = new QComboBox(m_overlayControls);
	m_layout->setAccessibleName(QStringLiteral("Overlay layout"));
	for (const Choice &l : kLayouts)
		m_layout->addItem(QString::fromLatin1(l.label), QString::fromLatin1(l.id));
	form->addRow(label(QStringLiteral("Preset"), "Muted", m_overlayControls), m_preset);
	form->addRow(label(QStringLiteral("Layout"), "Muted", m_overlayControls), m_layout);
	form->addRow(QString(), wrapped(QStringLiteral("Changing the layout resets the overlay's size in the scene."),
					"Hint", m_overlayControls));
	lay->addWidget(m_overlayControls);

	auto *buttons = new QHBoxLayout;
	buttons->setSpacing(8);
	m_addOverlay = button(QString(), QStringLiteral("primary"), m_overlayAvailable);
	m_overlayProperties = button(QStringLiteral("Open properties"), QString(), m_overlayAvailable);
	m_overlayProperties->setIcon(icon(QStringLiteral("properties")));
	buttons->addWidget(m_addOverlay);
	buttons->addWidget(m_overlayProperties);
	buttons->addStretch(1);
	lay->addLayout(buttons);
	m_overlayError = wrapped(QString(), "Hint", m_overlayAvailable);
	setTone(m_overlayError, QStringLiteral("error"));
	m_overlayError->hide();
	lay->addWidget(m_overlayError);
	body->addWidget(m_overlayAvailable);

	m_overlayMissing = new QWidget(c);
	auto *missing = new QVBoxLayout(m_overlayMissing);
	missing->setContentsMargins(0, 0, 0, 0);
	missing->setSpacing(8);
	missing->addWidget(wrapped(QStringLiteral("The Tonearm source is not loaded in this build of Spindle Studio, so "
						  "the overlay cannot be added here. Now playing above works without it."),
				   "Value", m_overlayMissing));
	missing->addWidget(wrapped(QStringLiteral("To add it, build the Tonearm plugin into Spindle Studio from your "
						  "Tonearm checkout, then restart Spindle Studio:"),
				   "Muted", m_overlayMissing));
	auto *command = wrapped(QStringLiteral("powershell -File scripts\\build-tonearm.ps1 -Source "
					       "<path to your Tonearm checkout>"),
				"Value", m_overlayMissing);
	command->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
	command->setTextInteractionFlags(Qt::TextSelectableByMouse);
	missing->addWidget(command);
	body->addWidget(m_overlayMissing);
	body->addStretch(1);

	connect(m_overlaySource, &QComboBox::currentIndexChanged, this, [this]() { loadOverlaySettings(); });
	// activated: user choices only, never the page's own updates.
	connect(m_preset, &QComboBox::activated, this, [this](int index) {
		applyOverlaySetting(QStringLiteral("preset"), m_preset->itemData(index).toString());
	});
	connect(m_layout, &QComboBox::activated, this, [this](int index) {
		applyOverlaySetting(QStringLiteral("layout"), m_layout->itemData(index).toString());
	});
	connect(m_addOverlay, &QPushButton::clicked, this, &MusicPage::addOverlay);
	connect(m_overlayProperties, &QPushButton::clicked, this, &MusicPage::openOverlayProperties);
	m_overlayMissing->hide();
	return c;
}

void MusicPage::scheduleOverlayRefresh()
{
	// Coalesced and deferred: engine signals can arrive in the middle of a
	// change this page made itself.
	if (isVisible())
		m_overlayRefresh.start();
}

void MusicPage::refreshOverlay()
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	const bool available = e && e->isSourceTypeAvailable(QString::fromLatin1(kTonearmType));
	m_overlayAvailable->setVisible(available);
	m_overlayMissing->setVisible(!available);
	if (!available)
		return;

	const QString sceneUuid = e->currentSceneUuid();
	QString sceneName;
	for (const engine::SceneInfo &scene : e->scenes()) {
		if (scene.uuid == sceneUuid) {
			sceneName = scene.name;
			break;
		}
	}

	const QString keep = !m_pendingOverlayUuid.isEmpty() ? m_pendingOverlayUuid
							     : m_overlaySource->currentData().toString();
	m_pendingOverlayUuid.clear();
	{
		const QSignalBlocker block(m_overlaySource);
		m_overlaySource->clear();
		if (!sceneUuid.isEmpty()) {
			for (const engine::SceneItemInfo &item : e->sceneItems(sceneUuid)) {
				if (item.typeId != QLatin1String(kTonearmType))
					continue;
				m_overlaySource->addItem(item.name, item.sourceUuid);
				m_overlaySource->setItemData(m_overlaySource->count() - 1,
							     QVariant::fromValue<qlonglong>(item.id), kItemIdRole);
			}
		}
		const int index = m_overlaySource->findData(keep);
		m_overlaySource->setCurrentIndex(index >= 0 ? index : (m_overlaySource->count() > 0 ? 0 : -1));
	}

	const int count = m_overlaySource->count();
	const QString shortScene = fontMetrics().elidedText(sceneName, Qt::ElideMiddle, 220);
	if (sceneUuid.isEmpty())
		m_overlayScene->setText(QStringLiteral("No scene is open."));
	else if (count == 0)
		m_overlayScene->setText(QStringLiteral("No Tonearm overlay in “%1” yet.").arg(shortScene));
	else if (count == 1)
		m_overlayScene->setText(QStringLiteral("Overlay in “%1”").arg(shortScene));
	else
		m_overlayScene->setText(QStringLiteral("%1 overlays in “%2”").arg(count).arg(shortScene));
	m_overlaySource->setVisible(count > 0);
	m_overlayControls->setVisible(count > 0);
	m_overlayProperties->setVisible(count > 0);
	m_addOverlay->setEnabled(!sceneUuid.isEmpty());
	m_addOverlay->setText(shortScene.isEmpty() ? QStringLiteral("Add Now Playing overlay")
						   : QStringLiteral("Add Now Playing overlay to %1").arg(shortScene));
	const QString variant = count == 0 ? QStringLiteral("primary") : QString();
	if (m_addOverlay->property("variant").toString() != variant) {
		m_addOverlay->setProperty("variant", variant);
		repolish(m_addOverlay);
	}
	loadOverlaySettings();
}

void MusicPage::loadOverlaySettings()
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	const QString uuid = m_overlaySource->currentData().toString();
	if (!e || uuid.isEmpty())
		return;
	// Only values set on the source are stored; Tonearm's defaults are glass
	// and expanded.
	const QJsonObject settings = QJsonDocument::fromJson(e->sourceSettingsJson(uuid).toUtf8()).object();
	auto select = [](QComboBox *combo, QString id, const QString &fallback) {
		if (id.isEmpty())
			id = fallback;
		const QSignalBlocker block(combo);
		int index = combo->findData(id);
		if (index < 0) {
			combo->addItem(capitalized(id), id);
			index = combo->count() - 1;
		}
		combo->setCurrentIndex(index);
	};
	select(m_preset, settings.value(QStringLiteral("preset")).toString(), QStringLiteral("glass"));
	select(m_layout, settings.value(QStringLiteral("layout")).toString(), QStringLiteral("expanded"));
}

void MusicPage::applyOverlaySetting(const QString &key, const QString &value)
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	const QString uuid = m_overlaySource->currentData().toString();
	if (!e || uuid.isEmpty() || value.isEmpty())
		return;
	// Merged into the source's settings: Tonearm applies a preset or layout
	// when it differs from the one it applied last, and keeps everything else.
	const QString patch =
		QString::fromUtf8(QJsonDocument(QJsonObject{{key, value}}).toJson(QJsonDocument::Compact));
	QString error;
	if (!e->updateSourceSettings(uuid, patch, &error)) {
		showOverlayError(QStringLiteral("The overlay was not changed: %1").arg(error));
		loadOverlaySettings();
		return;
	}
	m_overlayError->hide();
	m_pendingOverlayUuid = uuid;
	if (m_studio)
		m_studio->markDirty();
}

void MusicPage::addOverlay()
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	if (!e)
		return;
	const QString sceneUuid = e->currentSceneUuid();
	if (sceneUuid.isEmpty())
		return;
	const QString name = e->uniqueSourceName(QStringLiteral("Now Playing"));
	QString error;
	const int64_t itemId = e->addSource(sceneUuid, QString::fromLatin1(kTonearmType), name,
					    QStringLiteral(R"({"preset":"glass","layout":"expanded"})"), &error);
	if (itemId == 0) {
		showOverlayError(QStringLiteral("The overlay could not be added: %1")
					 .arg(error.isEmpty() ? QStringLiteral("unknown error") : error));
		return;
	}
	m_overlayError->hide();
	e->selectItem(sceneUuid, itemId);
	for (const engine::SceneItemInfo &item : e->sceneItems(sceneUuid)) {
		if (item.id == itemId) {
			m_pendingOverlayUuid = item.sourceUuid;
			break;
		}
	}
	if (m_studio)
		m_studio->markDirty();
	scheduleOverlayRefresh();
}

void MusicPage::openOverlayProperties()
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	if (!e)
		return;
	const qlonglong itemId = m_overlaySource->currentData(kItemIdRole).toLongLong();
	if (itemId == 0 || !e->openItemProperties(this, e->currentSceneUuid(), itemId))
		showOverlayError(QStringLiteral("The overlay's properties could not be opened."));
}

void MusicPage::showOverlayError(const QString &text)
{
	m_overlayError->setText(text);
	m_overlayError->show();
}

// --- audio routing ---------------------------------------------------------------------

QWidget *MusicPage::buildRouting(QWidget *parent)
{
	QVBoxLayout *body = nullptr;
	auto *c = card(parent, QStringLiteral("Audio routing"), &body);
	body->addWidget(wrapped(QStringLiteral("Music reaches the stream through an audio source: an application audio "
					       "capture of your player, or desktop audio. Its volume and track routing "
					       "are set in the Audio mixer."),
				"Muted", c));
	body->addWidget(wrapped(QStringLiteral("By default track 2 is sent as the Twitch VOD track. Leave music off "
					       "track 2 to keep it out of VODs. Keeping music out of the VOD does not "
					       "give you the right to play it on stream."),
				"Muted", c));
	auto *open = button(QStringLiteral("Open Audio"), QStringLiteral("ghost"), c);
	open->setIcon(icon(QStringLiteral("audio")));
	connect(open, &QPushButton::clicked, this, [this]() { emit pageRequested(QStringLiteral("audio")); });
	auto *row = new QHBoxLayout;
	row->addWidget(open);
	row->addStretch(1);
	body->addLayout(row);
	body->addStretch(1);
	return c;
}

} // namespace spindle::ui
