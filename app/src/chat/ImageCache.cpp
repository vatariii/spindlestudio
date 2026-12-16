// SPDX-License-Identifier: GPL-2.0-or-later
#include "chat/ImageCache.hpp"

#include "BuildInfo.hpp"
#include "core/Log.hpp"

#include <QBuffer>
#include <QDateTime>
#include <QImage>
#include <QImageReader>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

#include <algorithm>

namespace spindle::chat {

namespace {
constexpr int kMaxRunning = 6;
constexpr int kMaxQueued = 300;
constexpr int kMaxCached = 800;
constexpr qint64 kMaxBytes = 1024 * 1024;
constexpr int kMaxSide = 1024;
constexpr qint64 kRetryAfterMs = 10 * 60 * 1000;
constexpr int kMaxFailedRemembered = 1000;

QString cacheKey(const QString &url, int heightPx)
{
	return QString::number(heightPx) + QLatin1Char('|') + url;
}
} // namespace

ImageCache::ImageCache(QObject *parent) : QObject(parent), m_net(new QNetworkAccessManager(this))
{
	m_cache.setMaxCost(kMaxCached);
	m_net->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
}

ImageCache::~ImageCache()
{
	for (auto it = m_running.begin(); it != m_running.end(); ++it) {
		it.key()->disconnect(this);
		it.key()->abort();
		it.key()->deleteLater();
	}
	m_running.clear();
}

bool ImageCache::isAllowedUrl(const QUrl &url)
{
	if (!url.isValid() || url.scheme() != QLatin1String("https") || !url.userInfo().isEmpty())
		return false;
	if (url.port(443) != 443)
		return false;
	const QString host = url.host().toLower();
	return host == QLatin1String("static-cdn.jtvnw.net") || host == QLatin1String("cdn.7tv.app");
}

QPixmap ImageCache::image(const QString &url, int heightPx)
{
	if (url.isEmpty())
		return QPixmap();
	const QString key = cacheKey(url, heightPx);
	if (QPixmap *pm = m_cache.object(key))
		return *pm;
	if (!m_enabled || m_queued.contains(key))
		return QPixmap();
	const auto failed = m_failedAt.constFind(url);
	if (failed != m_failedAt.constEnd() && QDateTime::currentMSecsSinceEpoch() - failed.value() < kRetryAfterMs)
		return QPixmap();
	if (!isAllowedUrl(QUrl(url))) {
		++m_refused;
		m_failedAt.insert(url, QDateTime::currentMSecsSinceEpoch());
		return QPixmap();
	}
	m_queue.push_back({url, heightPx});
	m_queued.insert(key);
	while (int(m_queue.size()) > kMaxQueued) {
		m_queued.remove(cacheKey(m_queue.front().url, m_queue.front().heightPx));
		m_queue.pop_front();
	}
	pump();
	return QPixmap();
}

bool ImageCache::isFailed(const QString &url) const
{
	const auto failed = m_failedAt.constFind(url);
	return failed != m_failedAt.constEnd() &&
	       QDateTime::currentMSecsSinceEpoch() - failed.value() < kRetryAfterMs;
}

void ImageCache::setLoadingEnabled(bool on)
{
	m_enabled = on;
	if (!on) {
		m_queue.clear();
		m_queued.clear();
	}
}

void ImageCache::clear()
{
	m_cache.clear();
	m_failedAt.clear();
}

void ImageCache::qaHoldFetches(bool on)
{
	m_qaHold = on;
	if (!on) {
		m_queue.clear();
		m_queued.clear();
	}
}

QImage ImageCache::decode(const QByteArray &input, int heightPx, QString *why)
{
	auto refuse = [why](const char *reason) {
		if (why)
			*why = QString::fromLatin1(reason);
		return QImage();
	};
	if (input.isEmpty() || input.size() > kMaxBytes)
		return refuse("size");
	QByteArray bytes = input;
	QBuffer buf(&bytes);
	buf.open(QIODevice::ReadOnly);
	QImageReader reader(&buf);
	reader.setDecideFormatFromContent(true);
	const QByteArray fmt = reader.format().toLower();
	if (fmt != "png" && fmt != "webp" && fmt != "gif" && fmt != "jpeg" && fmt != "jpg")
		return refuse("format");
	const QSize size = reader.size();
	if (!size.isValid() || size.isEmpty() || size.width() > kMaxSide || size.height() > kMaxSide)
		return refuse("dimensions");
	const int targetH = heightPx * 2;
	if (size.height() > targetH)
		reader.setScaledSize(QSize(std::max(1, size.width() * targetH / size.height()), targetH));
	const QImage img = reader.read();
	if (img.isNull())
		return refuse("decode");
	return img;
}

void ImageCache::insertLocal(const QString &url, const QImage &image, int heightPx)
{
	if (image.isNull())
		return;
	const int targetH = heightPx * 2;
	QImage img = image.height() > targetH ? image.scaledToHeight(targetH, Qt::SmoothTransformation) : image;
	auto *pm = new QPixmap(QPixmap::fromImage(img));
	pm->setDevicePixelRatio(2.0);
	m_cache.insert(cacheKey(url, heightPx), pm, 1);
	m_failedAt.remove(url);
	emit imageReady(url);
}

void ImageCache::pump()
{
	while (m_enabled && !m_qaHold && int(m_running.size()) < kMaxRunning && !m_queue.empty()) {
		const Job job = m_queue.front();
		m_queue.pop_front();
		QNetworkRequest req{QUrl(job.url)};
		req.setHeader(QNetworkRequest::UserAgentHeader,
			      QStringLiteral("SpindleStudio/%1").arg(QString::fromLatin1(build::kVersion)));
		req.setTransferTimeout(15000);
		QNetworkReply *reply = m_net->get(req);
		m_running.insert(reply, job);
		connect(reply, &QNetworkReply::downloadProgress, this, [reply](qint64 received, qint64 total) {
			if (received > kMaxBytes || total > kMaxBytes)
				reply->abort();
		});
		connect(reply, &QNetworkReply::finished, this, [this, reply]() {
			const Job j = m_running.take(reply);
			finished(reply, j);
			reply->deleteLater();
			pump();
		});
	}
}

void ImageCache::finished(QNetworkReply *reply, const Job &job)
{
	const QString key = cacheKey(job.url, job.heightPx);
	m_queued.remove(key);
	auto fail = [&](const char *why) {
		if (m_failedAt.size() > kMaxFailedRemembered)
			m_failedAt.clear();
		m_failedAt.insert(job.url, QDateTime::currentMSecsSinceEpoch());
		Q_UNUSED(why);
	};
	const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	if (reply->error() != QNetworkReply::NoError || status != 200)
		return fail("http");
	QString why;
	const QImage img = decode(reply->readAll(), job.heightPx, &why);
	if (img.isNull())
		return fail("decode");
	auto *pm = new QPixmap(QPixmap::fromImage(img));
	pm->setDevicePixelRatio(2.0);
	m_cache.insert(key, pm, 1);
	++m_fetched;
	emit imageReady(job.url);
}

} // namespace spindle::chat
