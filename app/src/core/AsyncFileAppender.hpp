// SPDX-License-Identifier: GPL-2.0-or-later
//
// Appends lines to small log files (the automation log, the overlay and
// alert histories) on a background thread, so the UI thread never waits on
// the disk. Jobs run in the order they were queued, including removals. The
// queue is bounded: past kMaxQueued jobs a new line is dropped and counted,
// never blocking the caller. flush() waits for everything queued so far; the
// destructor drains the queue and joins the thread.
#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace spindle {

class AsyncFileAppender {
public:
	static constexpr int kMaxQueued = 2000;

	explicit AsyncFileAppender(const char *threadName);
	~AsyncFileAppender();
	AsyncFileAppender(const AsyncFileAppender &) = delete;
	AsyncFileAppender &operator=(const AsyncFileAppender &) = delete;

	// Queues one line (a newline is added) for path. When the file is larger
	// than maxBytes first, it is renamed to path + ".old" (replacing the old
	// one). Returns false when the queue was full and the line was dropped.
	bool append(const QString &path, const QByteArray &line, qint64 maxBytes);
	// Queues the removal of files, ordered after earlier appends.
	void remove(const QStringList &paths);
	// Blocks until every job queued before the call is done.
	void flush();

	quint64 dropped() const { return m_dropped.load(std::memory_order_relaxed); }
	quint64 written() const { return m_written.load(std::memory_order_relaxed); }

	// QA only: a paused writer leaves the queue to fill, as a stalled disk
	// would. Do not flush() while paused; the destructor drains regardless.
	void pauseForTesting(bool paused);

private:
	struct Job {
		enum class Kind { Append, Remove, Marker } kind = Kind::Append;
		QString path;
		QByteArray line;
		qint64 maxBytes = 0;
		QStringList paths;
		quint64 marker = 0;
	};
	void run(const char *threadName);
	void process(Job &job);

	std::mutex m_mutex;
	std::condition_variable m_wake;
	std::condition_variable m_done;
	std::deque<Job> m_jobs;
	bool m_stop = false;
	bool m_paused = false; // QA
	quint64 m_nextMarker = 1;
	quint64 m_doneMarker = 0;
	std::atomic<quint64> m_dropped{0};
	std::atomic<quint64> m_written{0};
	bool m_dropWarned = false;
	std::thread m_thread;
};

} // namespace spindle
