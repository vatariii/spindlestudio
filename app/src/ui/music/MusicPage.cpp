// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/music/MusicPage.hpp"

#include "app/Studio.hpp"
#include "music/NowPlayingService.hpp"
#include "music/SpindleControl.hpp"
#include "music/SpindleQueue.hpp"
#include "ui/music/TonearmPanel.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QScrollArea>
#include <QScrollBar>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QMenu>
#include <QSpinBox>
#include <QCheckBox>
#include <QDateTime>
#include <QDir>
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
#include <QTabWidget>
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


} // namespace

MusicPage::MusicPage(Studio *studio, music::NowPlayingService *nowPlaying, music::SpindleQueue *queue,
		     music::SpindleControl *control, QWidget *parent)
	: QWidget(parent),
	  m_studio(studio),
	  m_nowPlaying(nowPlaying),
	  m_queue(queue),
	  m_control(control)
{
	// Each tab scrolls on its own; the page does not. The page was a scroll area with
	// both bars off: it sized its content by the tabs' preferred height (the subtitle
	// wraps, so the layout has a height for width), and on a short window the bottom of
	// the tabs was cut off with no way to reach it.
	QWidget *content = this;
	auto *lay = new QVBoxLayout(content);
	lay->setContentsMargins(28, 24, 28, 0);
	lay->setSpacing(12);
	auto *head = new QHBoxLayout;
	head->setSpacing(12);
	head->addWidget(label(QStringLiteral("Music"), "PageTitle", content));
	auto *subtitle = label(QStringLiteral("What is playing, Spindle's song requests and the Tonearm overlay. Read on "
					      "this PC; only Tonearm's animated artwork, if you allow it, uses the internet."),
			       "Muted", content);
	subtitle->setWordWrap(true);
	head->addWidget(subtitle, 1, Qt::AlignBottom);
	lay->addLayout(head);

	m_tabs = new QTabWidget(content);
	m_tabs->setObjectName(QStringLiteral("MusicTabs"));
	m_tabs->setDocumentMode(true);
	m_tabs->setAccessibleName(QStringLiteral("Music sections"));

	auto *playing = new QWidget;
	auto *playingLay = new QVBoxLayout(playing);
	playingLay->setContentsMargins(0, 12, 12, 24);
	playingLay->setSpacing(16);
	auto *top = new QHBoxLayout;
	top->setSpacing(14);
	top->addWidget(buildNowPlaying(playing), 3);
	top->addWidget(buildCompanion(playing), 2);
	playingLay->addLayout(top);
	playingLay->addWidget(buildQueue(playing));
	playingLay->addWidget(buildRouting(playing));
	playingLay->addStretch(1);
	m_playingTab = tabScroll(playing);
	m_playingTab->setProperty("tabKey", QStringLiteral("playing"));
	m_tabs->addTab(m_playingTab, QStringLiteral("Now playing"));

	auto *tonearm = new QWidget;
	auto *tonearmLay = new QVBoxLayout(tonearm);
	tonearmLay->setContentsMargins(0, 12, 12, 24);
	tonearmLay->setSpacing(16);
	tonearmLay->addWidget(buildOverlay(tonearm));
	tonearmLay->addStretch(1);
	m_tonearmTab = tabScroll(tonearm);
	m_tonearmTab->setProperty("tabKey", QStringLiteral("tonearm"));
	// The Tonearm audition is a native child window; Qt's scroll blit can
	// leave stale pixels around it, so repaint the viewport after a scroll.
	connect(m_tonearmTab->verticalScrollBar(), &QScrollBar::valueChanged, this,
		[this]() { m_tonearmTab->viewport()->update(); });
	m_tabs->addTab(m_tonearmTab, QStringLiteral("Tonearm"));
	m_tabs->setTabToolTip(1, QStringLiteral("The Tonearm Now Playing overlay: audition, apply and add to a scene."));
	connect(m_tabs, &QTabWidget::currentChanged, this, [this]() { updateTonearmActive(); });
	lay->addWidget(m_tabs, 1);

	m_progressTimer.setInterval(500);
	m_progressTimer.setTimerType(Qt::CoarseTimer);
	connect(&m_progressTimer, &QTimer::timeout, this, &MusicPage::refreshProgress);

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
	if (m_control) {
		connect(m_control, &music::SpindleControl::stateChanged, this, [this]() {
			if (isVisible()) {
				refreshCompanion();
				refreshQueue();
			}
		});
		connect(m_control, &music::SpindleControl::snapshotChanged, this, [this]() {
			if (isVisible()) {
				refreshCompanion();
				refreshQueue();
			}
		});
		connect(m_control, &music::SpindleControl::ownerRestarted, this, [this]() {
			m_lastResult->setText(QStringLiteral("Spindle restarted. The queue was read again; check any change "
							     "that was in flight."));
			setTone(m_lastResult, QStringLiteral("warn"));
			m_lastResult->show();
		});
		connect(m_control, &music::SpindleControl::replied, this, [this](const music::ControlReply &r) {
			static const QHash<QString, QString> names{
				{QStringLiteral("request.add"), QStringLiteral("Add request")},
				{QStringLiteral("request.cancel"), QStringLiteral("Cancel")},
				{QStringLiteral("request.remove"), QStringLiteral("Remove")},
				{QStringLiteral("request.retry"), QStringLiteral("Re-check")},
				{QStringLiteral("request.resolve"), QStringLiteral("Resolve")},
				{QStringLiteral("request.markPlayed"), QStringLiteral("Mark played")},
				{QStringLiteral("requests.setEnabled"), QStringLiteral("Requests on/off")},
				{QStringLiteral("limits.set"), QStringLiteral("Limits")},
				{QStringLiteral("content.setPolicy"), QStringLiteral("Explicit songs")}};
			const QString what = names.value(r.action, r.action);
			QString text;
			QString tone;
			if (r.accepted()) {
				text = r.duplicate ? QStringLiteral("%1: already done (Spindle recognised the repeat).").arg(what)
						   : QStringLiteral("%1: done.").arg(what);
				tone = QStringLiteral("live");
			} else if (r.result == QLatin1String("uncertain")) {
				text = QStringLiteral("%1: not confirmed. %2").arg(what, r.reason);
				tone = QStringLiteral("warn");
			} else if (r.result == QLatin1String("conflict")) {
				text = QStringLiteral("%1: not done. %2").arg(what, r.reason);
				tone = QStringLiteral("warn");
			} else {
				text = QStringLiteral("%1: not done. %2").arg(what, r.reason);
				tone = QStringLiteral("error");
			}
			m_lastResult->setText(text);
			setTone(m_lastResult, tone);
			m_lastResult->show();
		});
	}
}

// --- visibility ----------------------------------------------------------------

QScrollArea *MusicPage::tabScroll(QWidget *content)
{
	auto *scroll = new QScrollArea;
	scroll->setObjectName(QStringLiteral("MusicTabScroll"));
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	scroll->setStyleSheet(QStringLiteral("QScrollArea#MusicTabScroll, QScrollArea#MusicTabScroll > QWidget > QWidget "
					     "{ background: transparent; }"));
	scroll->setWidget(content);
	return scroll;
}

void MusicPage::showTab(const QString &key)
{
	if (!m_tabs)
		return;
	for (int i = 0; i < m_tabs->count(); ++i)
		if (m_tabs->widget(i)->property("tabKey").toString() == key) {
			m_tabs->setCurrentIndex(i);
			return;
		}
}

QString MusicPage::currentTab() const
{
	return m_tabs && m_tabs->currentWidget() ? m_tabs->currentWidget()->property("tabKey").toString() : QString();
}

void MusicPage::updateTonearmActive()
{
	if (m_tonearm)
		m_tonearm->setActive(isVisible() && m_tabs && m_tabs->currentWidget() == m_tonearmTab);
}

void MusicPage::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	if (m_nowPlaying)
		m_nowPlaying->setWanted(this, true);
	if (m_queue)
		m_queue->setWanted(this, true);
	if (m_control)
		m_control->setWanted(this, true);
	updateTonearmActive();
	refreshNowPlaying();
	refreshCompanion();
	refreshQueue();
}

void MusicPage::hideEvent(QHideEvent *event)
{
	QWidget::hideEvent(event);
	m_progressTimer.stop();
	if (m_tonearm)
		m_tonearm->setActive(false);
	if (m_control)
		m_control->setWanted(this, false);
	if (m_queue)
		m_queue->setWanted(this, false);
	if (m_nowPlaying)
		m_nowPlaying->setWanted(this, false);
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
	// Wraps beside the buttons: unwrapped, this sentence set the whole tab's
	// minimum width and cut off the queue card on a compact window.
	m_controlsHint = label(QString(), "Hint", m_npTrack);
	m_controlsHint->setWordWrap(true);
	transport->addWidget(m_controlsHint, 1);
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
	m_controlsHint->setText(anyControl ? QStringLiteral("Sent to %1 only when you click. Next skips the song "
							   "playing now; it does not change Spindle's queue.")
							 .arg(app)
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
	head->addStretch(1);
	m_dbChip = chip(QString(), QString(), c);
	m_dbChip->hide();
	head->addWidget(m_dbChip);
	auto *refresh = toolButton(QStringLiteral("refresh"), QStringLiteral("Read Spindle's queue again"), c);
	connect(refresh, &QToolButton::clicked, this, [this]() {
		if (m_queue)
			m_queue->refreshNow();
	});
	head->addWidget(refresh);
	body->addLayout(head);

	m_queueSource = wrapped(QString(), "Muted", c);
	body->addWidget(m_queueSource);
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
	// Spindle's own answer, when its control interface is connected, comes
	// before the read-only database view.
	if (m_control && m_control->snapshot().valid &&
	    (m_control->state() == music::SpindleControl::State::Connected ||
	     m_control->state() == music::SpindleControl::State::ReadOnly)) {
		const music::ControlSnapshot &cs = m_control->snapshot();
		// The database view is not in use; the run chip still reports the
		// single-instance check when it has one.
		m_dbChip->hide();
		const bool checked = m_queue && m_queue->snapshot().lastChecked.isValid();
		if (checked) {
			const bool running = m_queue->snapshot().spindleRunning;
			m_runChip->setText(running ? QStringLiteral("Spindle running") : QStringLiteral("Spindle not running"));
			setTone(m_runChip, running ? QStringLiteral("live") : QString());
		}
		// The run check is about the Spindle app on this PC; a test copy on a
		// test pipe is not that app, so the chip would only contradict it.
		m_runChip->setVisible(checked && m_control->isProductionPipe());
		clearLayout(m_queueListLay);
		clearLayout(m_recentLay);
		m_queueStatus->hide();
		m_queueList->show();
		int active = 0;
		int recent = 0;
		for (const music::ControlItem &item : cs.items) {
			if (item.active()) {
				++active;
				m_queueListLay->addWidget(controlRow(item, cs.provider, m_queueList));
			}
		}
		for (int k = cs.items.size() - 1; k >= 0 && recent < kRecentRows; --k) {
			const music::ControlItem &item = cs.items.at(k);
			if (item.active())
				continue;
			++recent;
			auto *row = new QFrame(m_recentBox);
			auto *h = new QHBoxLayout(row);
			h->setContentsMargins(0, 2, 0, 2);
			h->setSpacing(10);
			auto *line = elidedLabel(item.artist.isEmpty() ? item.title
								       : item.title + QStringLiteral(" — ") + item.artist,
						 row);
			line->setObjectName(QStringLiteral("Muted"));
			h->addWidget(line, 1);
			h->addWidget(chip(item.stateLabel(), QString(), row));
			m_recentLay->addWidget(row);
		}
		if (active == 0)
			m_queueListLay->addWidget(label(QStringLiteral("The queue is empty."), "Muted", m_queueList));
		m_recentBox->setVisible(recent > 0);
		m_queueCounts->setText(QStringLiteral("%1 in the queue · requests %2%3")
					       .arg(active)
					       .arg(cs.requestsEnabled ? QStringLiteral("on") : QStringLiteral("off"))
					       .arg(cs.itemsTruncated ? QStringLiteral(" · Spindle sent only part of a very long list")
								      : QString()));
		m_queueCounts->show();
		m_queueSource->setText(
			m_control->isProductionPipe()
				? QStringLiteral("From Spindle's control interface, revision %1.").arg(cs.revision)
			: m_control->isSpindleTestPipe()
				? QStringLiteral("From a test copy of Spindle (temporary database), revision %1. Songs and "
						 "requesters are invented.")
					  .arg(cs.revision)
				: QStringLiteral("From the QA test owner (not Spindle), revision %1. Songs and "
						 "requesters are invented.")
					  .arg(cs.revision));
		m_queueUpdated->setText(QStringLiteral("Updated by Spindle as it changes · released while this page is "
						       "hidden"));
		m_queueUpdated->show();
		return;
	}
	m_queueSource->setText(QStringLiteral("Read-only from Spindle's database on this PC."));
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
	// As above: beside a test copy's connection state the chip would only
	// contradict it.
	m_runChip->setVisible(!notYet && (!m_control || m_control->isProductionPipe()));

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

// --- Spindle companion and control --------------------------------------------------------

QWidget *MusicPage::buildCompanion(QWidget *parent)
{
	QVBoxLayout *body = nullptr;
	auto *c = card(parent, QString(), &body);
	auto *head = new QHBoxLayout;
	head->setSpacing(8);
	head->addWidget(label(QStringLiteral("Spindle"), "SectionTitle", c));
	head->addStretch(1);
	m_runChip = chip(QString(), QString(), c);
	m_runChip->hide();
	m_runChip->setToolTip(QStringLiteral("Detected from Spindle's single-instance pipe on this PC, without "
					     "connecting to it. Any running Spindle counts, including a test copy."));
	m_controlChip = chip(QString(), QString(), c);
	m_controlRetry = button(QStringLiteral("Try again"), QStringLiteral("ghost"), c);
	m_controlRetry->setToolTip(QStringLiteral("Open Spindle's control pipe again and repeat the account check."));
	m_controlRetry->hide();
	connect(m_controlRetry, &QPushButton::clicked, this, [this]() {
		if (m_control)
			m_control->reconnectNow();
	});
	head->addWidget(m_runChip);
	head->addWidget(m_controlChip);
	head->addWidget(m_controlRetry);
	body->addLayout(head);
	m_companionDetail = wrapped(QString(), "Muted", c);
	body->addWidget(m_companionDetail);

	// The controls show Spindle's own values, so they appear only while a
	// connection supplies them; otherwise the detail text says why not.
	m_controlBox = new QWidget(c);
	auto *controls = new QVBoxLayout(m_controlBox);
	controls->setContentsMargins(0, 0, 0, 0);
	controls->setSpacing(body->spacing());
	auto *row = new QHBoxLayout;
	row->setSpacing(8);
	m_requestsToggle = button(QStringLiteral("Requests on"), QString(), c);
	m_requestsToggle->setObjectName(QStringLiteral("SpindleRequestsToggle"));
	m_requestsToggle->setCheckable(true);
	m_requestsToggle->setProperty("toggle", true);
	m_requestsToggle->setToolTip(QStringLiteral("Whether Spindle takes new song requests from chat"));
	// Wide enough for either label in the bold checked style, so switching
	// does not clip or shift (the toggle style's own min-width is smaller).
	m_requestsToggle->setStyleSheet(QStringLiteral("QPushButton { min-width: 8em; }"));
	m_policy = new QComboBox(c);
	m_policy->setObjectName(QStringLiteral("SpindlePolicy"));
	m_policy->setAccessibleName(QStringLiteral("Explicit songs"));
	m_policy->addItem(QStringLiteral("Explicit allowed"), QStringLiteral("allow"));
	m_policy->addItem(QStringLiteral("Clean versions only"), QStringLiteral("clean"));
	m_policy->addItem(QStringLiteral("Block explicit"), QStringLiteral("block"));
	m_limits = button(QStringLiteral("Limits…"), QStringLiteral("ghost"), c);
	m_limits->setObjectName(QStringLiteral("SpindleLimits"));
	row->addWidget(m_requestsToggle);
	row->addWidget(m_policy);
	row->addWidget(m_limits);
	row->addStretch(1);
	controls->addLayout(row);
	m_addRequest = button(QStringLiteral("Add a song…"), QString(), c);
	m_addRequest->setObjectName(QStringLiteral("SpindleAdd"));
	m_addRequest->setIcon(icon(QStringLiteral("plus")));
	m_addRequest->setToolTip(QStringLiteral("Ask Spindle to add a song as the broadcaster"));
	auto *row2 = new QHBoxLayout;
	row2->addWidget(m_addRequest);
	row2->addStretch(1);
	controls->addLayout(row2);
	body->addWidget(m_controlBox);
	m_lastResult = wrapped(QString(), "Hint", c);
	m_lastResult->hide();
	body->addWidget(m_lastResult);
	body->addStretch(1);

	connect(m_requestsToggle, &QPushButton::clicked, this, [this](bool on) {
		if (m_control)
			m_control->send(QStringLiteral("requests.setEnabled"), QJsonObject{{QStringLiteral("enabled"), on}});
		refreshCompanion();
	});
	connect(m_policy, &QComboBox::activated, this, [this]() {
		if (m_control)
			m_control->send(QStringLiteral("content.setPolicy"),
					QJsonObject{{QStringLiteral("policy"), m_policy->currentData().toString()}});
	});
	connect(m_limits, &QPushButton::clicked, this, &MusicPage::editLimits);
	connect(m_addRequest, &QPushButton::clicked, this, &MusicPage::addRequest);
	return c;
}

void MusicPage::refreshCompanion()
{
	using State = music::SpindleControl::State;
	const State state = m_control ? m_control->state() : State::Off;
	const bool can = m_control && m_control->canChange();
	QString tone;
	switch (state) {
	case State::Connected:
		tone = QStringLiteral("live");
		break;
	case State::ReadOnly:
	case State::Lost:
		tone = QStringLiteral("warn");
		break;
	case State::Refused:
		tone = QStringLiteral("error");
		break;
	default:
		tone = QString();
	}
	m_controlChip->setText(m_control ? m_control->stateText() : QStringLiteral("Read-only"));
	setTone(m_controlChip, tone);
	m_controlRetry->setVisible(m_control && state == State::Refused);
	QString detail;
	if (!m_control || state == State::Unavailable || state == State::Off || state == State::Connecting)
		detail = QStringLiteral("Spindle is not offering control right now, so the queue below is read-only and "
					"requests are managed in Spindle. To manage them here, turn on \u201CLet Spindle "
					"Studio manage requests\u201D in Spindle's Settings (a Spindle version with Studio "
					"control is needed).");
	else if (state == State::Refused)
		detail = QStringLiteral("The control pipe was not opened: %1").arg(m_control->detail());
	else if (state == State::ReadOnly)
		detail = m_control->detail();
	else if (state == State::Lost)
		detail = QStringLiteral("The connection to Spindle dropped. Reconnecting; nothing is sent meanwhile.");
	else
		detail = m_control->isProductionPipe()
				 ? QStringLiteral("Spindle owns the queue and its chat commands; changes made here are "
						  "requests to Spindle and show up once Spindle confirms them.")
			 : m_control->isSpindleTestPipe()
				 ? QStringLiteral("Connected to a test copy of Spindle: its own control server and request "
						  "rules, with a temporary database and a stand-in song search. Nothing "
						  "reaches chat or a music player.")
				 : QStringLiteral("Connected to the QA test owner, not to Spindle. Nothing reaches chat or "
						  "a music player.");
	m_companionDetail->setText(detail);

	const music::ControlSnapshot &cs = m_control ? m_control->snapshot() : music::ControlSnapshot();
	{
		const QSignalBlocker b1(m_requestsToggle);
		const QSignalBlocker b2(m_policy);
		const bool on = cs.valid ? cs.requestsEnabled : true;
		m_requestsToggle->setChecked(on);
		m_requestsToggle->setText(on ? QStringLiteral("Requests on") : QStringLiteral("Requests off"));
		const int i = m_policy->findData(cs.contentPolicy);
		m_policy->setCurrentIndex(i >= 0 ? i : 0);
	}
	m_limits->setToolTip(cs.valid ? QStringLiteral("Per viewer: %1 · queue: %2")
						.arg(cs.perUserLimit ? QString::number(cs.perUserLimit) : QStringLiteral("no limit"),
						     cs.queueLimit ? QString::number(cs.queueLimit) : QStringLiteral("no limit"))
				      : QString());
	// An owner without an explicit-content setting gets no control for one.
	m_policy->setVisible(!cs.valid || cs.contentPolicySupported);
	for (QWidget *w : {static_cast<QWidget *>(m_requestsToggle), static_cast<QWidget *>(m_policy),
			   static_cast<QWidget *>(m_limits), static_cast<QWidget *>(m_addRequest)}) {
		w->setEnabled(can);
		if (!can)
			w->setToolTip(QStringLiteral("Available when Spindle's control interface is connected"));
	}
	// Values come only from a live connection (read-only included); a
	// dropped or closed one would show stale or invented settings.
	const bool live = cs.valid && (state == State::Connected || state == State::ReadOnly);
	m_controlBox->setVisible(live);
	// A "done" note belongs to the connection that answered it; warnings
	// and failures stay until the next answer replaces them.
	if (!live && m_lastResult->property("tone").toString() == QLatin1String("live"))
		m_lastResult->hide();
}

QWidget *MusicPage::controlRow(const music::ControlItem &r, const QString &currentService, QWidget *parent)
{
	auto *row = new QFrame(parent);
	row->setObjectName(QStringLiteral("SpindleControlRow"));
	row->setProperty("requestId", r.id);
	auto *h = new QHBoxLayout(row);
	h->setContentsMargins(0, 4, 0, 4);
	h->setSpacing(10);
	auto *position = label(QString::number(r.position), "Metric", row);
	position->setFixedWidth(row->fontMetrics().horizontalAdvance(QStringLiteral("000")) + 4);
	position->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	h->addWidget(position);
	auto *text = new QVBoxLayout;
	text->setSpacing(0);
	auto *title = elidedLabel(r.artist.isEmpty() ? r.title : r.title + QStringLiteral(" — ") + r.artist, row);
	title->setObjectName(QStringLiteral("Value"));
	QStringList meta;
	if (!r.requester.isEmpty())
		meta << r.requester;
	const QString when = ago(r.createdAt);
	if (!when.isEmpty())
		meta << QStringLiteral("requested %1").arg(when);
	// A request taken under another music service than the one in use now.
	const QString service = r.providerName();
	if (!service.isEmpty() && service != currentService)
		meta << service;
	auto *sub = elidedLabel(meta.join(QStringLiteral(" · ")), row);
	sub->setObjectName(QStringLiteral("Muted"));
	text->addWidget(title);
	text->addWidget(sub);
	h->addLayout(text, 1);
	if (r.explicitContent) {
		auto *e = chip(QStringLiteral("E"), QString(), row);
		e->setToolTip(QStringLiteral("Explicit"));
		h->addWidget(e);
	}
	QString tone;
	if (r.state == QLatin1String("in_player"))
		tone = QStringLiteral("live");
	else if (r.state == QLatin1String("placing") || r.state == QLatin1String("confirming"))
		tone = QStringLiteral("accent");
	else if (r.state == QLatin1String("needs_look") || r.state == QLatin1String("uncertain"))
		tone = QStringLiteral("warn");
	auto *state = chip(r.stateLabel(), tone, row);
	state->setToolTip(r.stateDetail());
	h->addWidget(state);

	auto *more = toolButton(QStringLiteral("more"), QStringLiteral("Actions for this request"), row);
	more->setPopupMode(QToolButton::InstantPopup);
	more->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; width: 0px; }"));
	auto *menu = new QMenu(more);
	auto add = [this, menu, r](const QString &text, const QString &action, bool enabled) {
		QAction *a = menu->addAction(text);
		a->setEnabled(enabled);
		connect(a, &QAction::triggered, this, [this, r, action]() { runAction(r, action); });
	};
	add(QStringLiteral("Cancel request"), QStringLiteral("request.cancel"), r.canCancel());
	add(QStringLiteral("Remove from Spindle's list…"), QStringLiteral("request.remove"),
	    r.canRemove() && !r.canCancel());
	const bool otherService = !r.provider.isEmpty() && r.provider != QLatin1String("apple_music");
	add(otherService ? QStringLiteral("Re-check delivery (Apple Music requests only)")
			 : QStringLiteral("Re-check delivery"),
	    QStringLiteral("request.retry"), r.canRetry());
	add(QStringLiteral("It is in the player"), QStringLiteral("resolve.delivered"), r.canResolve());
	add(QStringLiteral("It is not in the player"), QStringLiteral("resolve.not_delivered"), r.canResolve());
	add(QStringLiteral("Mark played"), QStringLiteral("request.markPlayed"), r.canMarkPlayed());
	more->setMenu(menu);
	more->setEnabled(m_control && m_control->canChange());
	h->addWidget(more);
	row->setToolTip(service.isEmpty() ? r.stateDetail()
					  : r.stateDetail() + QStringLiteral("\nMusic service: %1").arg(service));
	return row;
}

void MusicPage::runAction(const music::ControlItem &r, const QString &action)
{
	if (!m_control)
		return;
	const QString song = r.artist.isEmpty() ? r.title : r.title + QStringLiteral(" — ") + r.artist;
	const qint64 revision = m_control->snapshot().revision;
	QJsonObject payload{{QStringLiteral("id"), r.id}};
	QString sendAction = action;
	if (action == QLatin1String("request.cancel")) {
		if (!confirm(this, QStringLiteral("Cancel this request?"),
			     QStringLiteral("“%1”%2 has not reached the player yet. Cancelling takes it out of Spindle's "
					    "line; the viewer would have to request it again.")
				     .arg(song, r.requester.isEmpty() ? QString() : QStringLiteral(", requested by ") + r.requester),
			     QStringLiteral("Cancel request")))
			return;
	} else if (action == QLatin1String("request.remove")) {
		const bool inPlayer = r.delivered();
		if (!confirm(this, QStringLiteral("Remove from Spindle's list?"),
			     inPlayer ? QStringLiteral("“%1” is already in the player's Play Next and stays there: Spindle "
						       "Studio and Spindle cannot take a song out of Apple Music's queue. "
						       "This only removes it from Spindle's list. To skip it when it plays, "
						       "use Next.")
						.arg(song)
				      : QStringLiteral("“%1” is removed from Spindle's list. If the player already has it, it "
						       "stays there.")
						.arg(song),
			     QStringLiteral("Remove from list")))
			return;
		payload[QStringLiteral("acknowledgePlayer")] = true;
	} else if (action == QLatin1String("request.markPlayed")) {
		// Each of these takes the request off Spindle's list for good, so it
		// is confirmed first, as the page header promises (UIB-6).
		if (!confirm(this, QStringLiteral("Mark as played?"),
			     QStringLiteral("“%1”%2 is taken off Spindle's list as played. This cannot be undone; the "
					    "player is not changed.")
				     .arg(song, r.requester.isEmpty() ? QString() : QStringLiteral(", requested by ") + r.requester),
			     QStringLiteral("Mark played")))
			return;
	} else if (action.startsWith(QLatin1String("resolve."))) {
		const bool delivered = action == QLatin1String("resolve.delivered");
		if (!confirm(this, delivered ? QStringLiteral("It is in the player?") : QStringLiteral("It is not in the player?"),
			     (delivered ? QStringLiteral("You found “%1” in the player's Play Next. Spindle records it as "
							 "delivered and takes it off its list.")
					: QStringLiteral("You checked and “%1” is not in the player. Spindle records that and "
							 "takes it off its list; it does not add the song again, so the viewer "
							 "would have to request it again."))
				     .arg(song),
			     delivered ? QStringLiteral("It is in the player") : QStringLiteral("It is not in the player")))
			return;
		sendAction = QStringLiteral("request.resolve");
		payload[QStringLiteral("outcome")] = action.mid(8);
	}
	m_control->send(sendAction, payload, QString(), revision);
}

void MusicPage::addRequest()
{
	if (!m_control || !m_control->canChange())
		return;
	QDialog dialog(this);
	dialog.setWindowTitle(QStringLiteral("Add a song"));
	applyDarkTitleBar(&dialog);
	auto *form = new QFormLayout(&dialog);
	auto *title = new QLineEdit(&dialog);
	title->setObjectName(QStringLiteral("AddSongTitle"));
	title->setMaxLength(200);
	auto *artist = new QLineEdit(&dialog);
	artist->setObjectName(QStringLiteral("AddSongArtist"));
	artist->setMaxLength(200);
	form->addRow(QStringLiteral("Song"), title);
	form->addRow(QStringLiteral("Artist"), artist);
	form->addRow(wrapped(QStringLiteral("Spindle looks the song up and queues it as the broadcaster's request. It "
					    "follows the same rules as chat requests."),
			     "Hint", &dialog));
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
	buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Ask Spindle to add it"));
	form->addRow(buttons);
	connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	if (dialog.exec() != QDialog::Accepted || title->text().trimmed().isEmpty())
		return;
	m_control->send(QStringLiteral("request.add"),
			QJsonObject{{QStringLiteral("title"), title->text().trimmed()},
				    {QStringLiteral("artist"), artist->text().trimmed()},
				    {QStringLiteral("requester"), QStringLiteral("broadcaster")}});
}

void MusicPage::editLimits()
{
	if (!m_control || !m_control->canChange())
		return;
	const music::ControlSnapshot &cs = m_control->snapshot();
	QDialog dialog(this);
	dialog.setWindowTitle(QStringLiteral("Request limits"));
	applyDarkTitleBar(&dialog);
	auto *form = new QFormLayout(&dialog);
	// The ranges Spindle accepts; "No limit" only where 0 is one of them.
	auto *perUser = new QSpinBox(&dialog);
	perUser->setObjectName(QStringLiteral("LimitsPerUser"));
	perUser->setRange(cs.perUserMin, cs.perUserMax);
	if (cs.perUserMin == 0)
		perUser->setSpecialValueText(QStringLiteral("No limit"));
	perUser->setValue(cs.perUserLimit);
	auto *queueMax = new QSpinBox(&dialog);
	queueMax->setObjectName(QStringLiteral("LimitsQueue"));
	queueMax->setRange(cs.queueMin, cs.queueMax);
	if (cs.queueMin == 0)
		queueMax->setSpecialValueText(QStringLiteral("No limit"));
	queueMax->setValue(cs.queueLimit);
	form->addRow(QStringLiteral("Songs per viewer"), perUser);
	form->addRow(QStringLiteral("Songs in the queue"), queueMax);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
	buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Apply limits"));
	form->addRow(buttons);
	connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	if (dialog.exec() != QDialog::Accepted)
		return;
	m_control->send(QStringLiteral("limits.set"), QJsonObject{{QStringLiteral("perUser"), perUser->value()},
								  {QStringLiteral("queueMax"), queueMax->value()}});
}

// --- stream overlay (Tonearm) ---------------------------------------------------------

QWidget *MusicPage::buildOverlay(QWidget *parent)
{
	QVBoxLayout *body = nullptr;
	auto *c = card(parent, QString(), &body);
	auto *head = new QHBoxLayout;
	head->setSpacing(8);
	head->addWidget(label(QStringLiteral("Tonearm overlay"), "SectionTitle", c));
	head->addWidget(label(QStringLiteral("Now Playing card on stream. Changes are tried in a private audition first."),
			      "Muted", c),
			1);
	body->addLayout(head);
	m_tonearm = new TonearmPanel(m_studio, m_nowPlaying, c);
	body->addWidget(m_tonearm);
	return c;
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
