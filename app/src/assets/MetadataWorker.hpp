// SPDX-License-Identifier: GPL-2.0-or-later
//
// MetadataWorker: bounded background pool that reads asset metadata and
// makes thumbnails, never on the UI thread.
//
//  * At most kMaxThreads threads, started on first use, running at
//    background CPU / I/O priority so they never compete with the engine.
//  * One job queue (highest priority first). beginGeneration() drops every
//    queued job, so a view that scrolls or changes its filter only keeps the
//    work it asks for again. Running jobs finish; their results are cached.
//  * Metadata: images through QImageReader (header only, no full decode) plus
//    a small header parser for PNG / WebP / TGA alpha; audio and video through
//    FFmpeg (avformat) with a probe-size cap and an interrupt deadline. Only
//    the file protocol and a fixed list of demuxers are allowed, so a file can
//    never make FFmpeg open a network URL or another file.
//  * Thumbnails on request only: images via QImageReader::setScaledSize, video
//    by decoding one picture near 10 % of the duration (no audio decode, no
//    playback, no sound), audio via its embedded cover picture. Pictures with
//    alpha are drawn on a checkerboard.
//  * Thumbnail cache: an LRU of kMemoryCacheEntries images (UI thread) and a
//    disk cache in <cacheDir>/<id>-<mtime>.jpg capped at a total size; the
//    oldest files are removed first. Only files in that folder are removed.
//  * Online-only (cloud placeholder) and missing files are never opened;
//    for them only an existing cached thumbnail is shown.
#pragma once

#include "assets/AssetLibrary.hpp"

#include <QCache>
#include <QImage>
#include <QObject>
#include <QSet>
#include <QString>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace spindle::assets {

class MetadataWorker final : public QObject {
	Q_OBJECT

public:
	static constexpr int kMaxThreads = 2;
	static constexpr int kThumbMaxSide = 320;
	static constexpr int kMemoryCacheEntries = 200;
	static constexpr qint64 kDefaultDiskCacheBytes = 200LL * 1024 * 1024;
	static constexpr int kProbeTimeoutMs = 5000;
	static constexpr int kThumbTimeoutMs = 8000;
	static constexpr int kMaxQueuedJobs = 2000;

	// cacheDir empty: no disk cache (memory only).
	explicit MetadataWorker(const QString &cacheDir, QObject *parent = nullptr);
	~MetadataWorker() override; // stops and joins the threads (FFmpeg reads are interrupted)

	// Drops every queued job and returns the new generation. Call when the
	// visible set changes, then request what is visible now.
	quint64 beginGeneration();
	quint64 generation() const;
	// Higher priority runs first. Duplicate requests are merged.
	void requestProbe(const Asset &asset, int priority = 0);
	// Missing and online-only assets only look in the disk cache.
	void requestThumbnail(const Asset &asset, int priority = 0);
	void cancelAll();
	int pendingJobs() const;

	// UI thread. Memory cache lookup only; never blocks.
	QImage cachedThumbnail(const Asset &asset) const;
	// True when a thumbnail for this asset version was attempted and is not
	// available (no picture, unreadable); avoids asking again.
	bool thumbnailUnavailable(const Asset &asset) const;
	void forgetFailures();

	QString cacheDir() const { return m_cacheDir; }
	void setDiskCacheLimit(qint64 bytes);
	static QString thumbKey(const QString &id, qint64 modifiedMs);

	// Synchronous work, callable from any thread (the jobs use these; so do
	// the self-tests). `stop` aborts FFmpeg reads when set.
	static ProbeResult probe(const Asset &asset, int timeoutMs = kProbeTimeoutMs,
				 const std::atomic_bool *stop = nullptr);
	static QImage thumbnail(const Asset &asset, int maxSide, int timeoutMs, QString *error,
				const std::atomic_bool *stop = nullptr);

signals:
	void probed(const spindle::assets::ProbeResult &result);
	void thumbnailReady(const QString &id, const QImage &image);
	void thumbnailFailed(const QString &id, const QString &reason);
	void pendingChanged(int pending);

private:
	struct Job {
		enum class Type { Probe, Thumbnail };
		Type type = Type::Probe;
		Asset asset;
		bool cacheOnly = false;
		int priority = 0;
		quint64 generation = 0;
		QString key;
	};

	void enqueue(Job job);
	void ensureThreads();
	void threadMain();
	void runProbe(const Job &job);
	void runThumbnail(const Job &job);
	QString diskPath(const QString &key) const;
	void storeOnDisk(const QString &id, const QString &key, const QImage &image);
	void postPending();
	void updatePending();

	const QString m_cacheDir;

	mutable std::mutex m_mutex;
	std::condition_variable m_cv;
	std::deque<Job> m_queue;
	QSet<QString> m_inFlight;
	quint64 m_generation = 0;
	std::vector<std::thread> m_threads;
	std::atomic_bool m_stop{false};

	std::mutex m_diskMutex;
	qint64 m_diskBytes = -1; // -1: not measured yet
	std::atomic<qint64> m_diskLimit{kDefaultDiskCacheBytes};

	// UI thread only.
	mutable QCache<QString, QImage> m_memory{kMemoryCacheEntries};
	QSet<QString> m_unavailable;     // thumbKey of attempted, unavailable thumbnails
	QSet<QString> m_cacheOnlyMisses; // thumbKey of missing / online-only assets without a cached picture
	int m_lastPending = 0;
};

} // namespace spindle::assets
