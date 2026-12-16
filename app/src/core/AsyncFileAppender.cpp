// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/AsyncFileAppender.hpp"

#include "core/Log.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <windows.h>

namespace spindle {

AsyncFileAppender::AsyncFileAppender(const char *threadName)
{
	m_thread = std::thread([this, threadName]() { run(threadName); });
}

AsyncFileAppender::~AsyncFileAppender()
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_stop = true;
	}
	m_wake.notify_all();
	if (m_thread.joinable())
		m_thread.join();
}

bool AsyncFileAppender::append(const QString &path, const QByteArray &line, qint64 maxBytes)
{
	bool warn = false;
	bool dropped = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_stop)
			return false;
		if (int(m_jobs.size()) >= kMaxQueued) {
			m_dropped.fetch_add(1, std::memory_order_relaxed);
			dropped = true;
			warn = !m_dropWarned;
			m_dropWarned = true;
		} else {
			Job job;
			job.kind = Job::Kind::Append;
			job.path = path;
			job.line = line;
			job.maxBytes = maxBytes;
			m_jobs.push_back(std::move(job));
		}
	}
	if (warn)
		log::warn("[files] the background writer fell behind; lines are being dropped");
	// Every dropped line says so, not only the first after the queue filled.
	if (dropped)
		return false;
	m_wake.notify_one();
	return true;
}

void AsyncFileAppender::remove(const QStringList &paths)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_stop)
			return;
		Job job;
		job.kind = Job::Kind::Remove;
		job.paths = paths;
		m_jobs.push_back(std::move(job));
	}
	m_wake.notify_one();
}

void AsyncFileAppender::flush()
{
	std::unique_lock<std::mutex> lock(m_mutex);
	if (m_stop)
		return;
	Job job;
	job.kind = Job::Kind::Marker;
	job.marker = m_nextMarker++;
	const quint64 wanted = job.marker;
	m_jobs.push_back(std::move(job));
	m_wake.notify_one();
	m_done.wait(lock, [this, wanted]() { return m_doneMarker >= wanted; });
}

void AsyncFileAppender::pauseForTesting(bool paused)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_paused = paused;
	}
	m_wake.notify_one();
}

void AsyncFileAppender::run(const char *threadName)
{
	SetThreadDescription(GetCurrentThread(), reinterpret_cast<const wchar_t *>(QString::fromLatin1(threadName).utf16()));
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
	for (;;) {
		Job job;
		{
			std::unique_lock<std::mutex> lock(m_mutex);
			m_wake.wait(lock, [this]() { return m_stop || (!m_paused && !m_jobs.empty()); });
			if (m_jobs.empty())
				return; // stopping with nothing left
			job = std::move(m_jobs.front());
			m_jobs.pop_front();
			if (m_jobs.size() < size_t(kMaxQueued / 2))
				m_dropWarned = false;
		}
		if (job.kind == Job::Kind::Marker) {
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				m_doneMarker = job.marker;
			}
			m_done.notify_all();
			continue;
		}
		process(job);
	}
}

void AsyncFileAppender::process(Job &job)
{
	if (job.kind == Job::Kind::Remove) {
		for (const QString &p : std::as_const(job.paths))
			QFile::remove(p);
		return;
	}
	const QFileInfo info(job.path);
	QDir().mkpath(info.path());
	if (job.maxBytes > 0 && info.exists() && info.size() > job.maxBytes) {
		const QString old = job.path + QStringLiteral(".old");
		QFile::remove(old);
		QFile::rename(job.path, old);
	}
	QFile f(job.path);
	if (!f.open(QIODevice::Append))
		return;
	job.line.append('\n');
	if (f.write(job.line) == job.line.size())
		m_written.fetch_add(1, std::memory_order_relaxed);
}

} // namespace spindle
