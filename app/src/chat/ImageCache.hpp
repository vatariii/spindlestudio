// SPDX-License-Identifier: GPL-2.0-or-later
//
// Bounded cache of small remote images for chat: Twitch emotes and badges,
// 7TV emotes and profile pictures. Chat content is hostile, so:
//  - only https URLs on an allowlist of image CDNs are fetched
//    (static-cdn.jtvnw.net, cdn.7tv.app); everything else is refused;
//  - redirects are not followed, replies over 1 MB are aborted and only PNG,
//    WebP, GIF and JPEG images up to 1024 px are decoded (first frame);
//  - at most 6 requests run at once, at most 300 wait (oldest dropped), and
//    at most 800 decoded images are kept (least recently used dropped);
//  - a failed URL is not retried for 10 minutes.
// Nothing is written to disk.
#pragma once

#include <QCache>
#include <QImage>
#include <QHash>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QString>
#include <QUrl>

#include <deque>

class QNetworkAccessManager;
class QNetworkReply;

namespace spindle::chat {

class ImageCache final : public QObject {
	Q_OBJECT

public:
	explicit ImageCache(QObject *parent = nullptr);
	~ImageCache() override;

	static bool isAllowedUrl(const QUrl &url);

	// Returns the image when it is cached; otherwise queues a fetch (if the
	// URL is allowed and loading is on) and returns a null pixmap.
	// heightPx is the logical height the caller draws at (images are kept at
	// twice that for sharp HiDPI drawing).
	QPixmap image(const QString &url, int heightPx = 28);
	bool isFailed(const QString &url) const;

	// Decodes and checks image bytes the way fetched replies are (format,
	// dimensions); null image and a reason when refused.
	static QImage decode(const QByteArray &bytes, int heightPx, QString *why = nullptr);
	// QA and previews: put a locally made image under a URL (no network).
	void insertLocal(const QString &url, const QImage &image, int heightPx = 28);

	void setLoadingEnabled(bool on);
	bool loadingEnabled() const { return m_enabled; }
	void clear();
	// QA: while held, wanted pictures wait in the queue and no request starts,
	// so a line can wait for a picture that insertLocal() then delivers. When
	// the hold ends, whatever still waits is dropped, never fetched.
	void qaHoldFetches(bool on);
	int queuedCount() const { return int(m_queue.size()); }

	int cachedCount() const { return m_cache.count(); }
	int inFlight() const { return int(m_running.size()); }
	quint64 fetchedCount() const { return m_fetched; }
	quint64 refusedCount() const { return m_refused; }

signals:
	void imageReady(const QString &url);

private:
	struct Job {
		QString url;
		int heightPx;
	};
	void pump();
	void finished(QNetworkReply *reply, const Job &job);

	QNetworkAccessManager *m_net;
	QCache<QString, QPixmap> m_cache;
	std::deque<Job> m_queue;
	QSet<QString> m_queued;
	QHash<QNetworkReply *, Job> m_running;
	QHash<QString, qint64> m_failedAt; // ms since epoch
	bool m_enabled = true;
	bool m_qaHold = false;
	quint64 m_fetched = 0;
	quint64 m_refused = 0;
};

} // namespace spindle::chat
