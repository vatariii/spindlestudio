// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/Log.hpp"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#include <util/base.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#include <Windows.h>

namespace spindle::log {

namespace {

// --- the queue -------------------------------------------------------------------------------
//
// libobs calls the log handler from its video, audio, encoder and output
// threads. Those calls must not wait for a lock, a regular expression, an
// allocation or the disk, so a message is only copied into a fixed ring of
// slots here. A low-priority writer thread scrubs, formats and writes it.
//
// The ring is a bounded multi-producer, single-consumer queue (D. Vyukov's
// sequence-numbered slots): every slot carries the ticket it is free for, a
// producer claims one or more consecutive tickets with one compare-exchange
// and publishes each slot by storing ticket + 1. A message longer than one
// slot takes consecutive slots, claimed together. The consumer releases a
// slot for the next lap by storing ticket + capacity, always in ticket order,
// so when the last slot of a range is free, every earlier one is too.
//
// When the ring is full the message is counted and dropped, never waited
// for; the writer reports how many were lost.

constexpr int kSlotBytes = 488;
constexpr uint64_t kSlots = 4096; // power of two; 2 MiB in all
constexpr uint64_t kMask = kSlots - 1;
constexpr int kMaxSlotsPerMessage = 17; // 8 KiB, the size the libobs handler formats into

struct Slot {
	std::atomic<uint64_t> seq{0};
	int64_t time = 0;   // FILETIME, UTC, first slot of a message only
	uint16_t count = 0; // slots in this message (first slot), 0 for a continuation
	uint16_t len = 0;   // bytes used in data
	int8_t level = 0;
	char data[kSlotBytes];
};
static_assert(sizeof(Slot) == 512, "a slot is 512 bytes");

Slot *g_slots = nullptr;
alignas(64) std::atomic<uint64_t> g_enqueuePos{0};
alignas(64) uint64_t g_dequeuePos = 0; // guarded by g_drainMutex
std::atomic<uint64_t> g_dropped{0};
std::atomic<uint64_t> g_droppedTotal{0};
std::atomic<uint64_t> g_enqueued{0};
std::atomic<bool> g_accepting{false};

// The writer sleeps on g_wake; a producer signals it only when it is asleep.
HANDLE g_wake = nullptr;
std::atomic<bool> g_writerSleeping{false};
std::atomic<bool> g_stop{false};
std::atomic<bool> g_paused{false}; // QA: a stalled writer
std::atomic<DWORD> g_writerThreadId{0};
std::thread g_writer;

// Held by whoever drains the ring and writes the file: the writer thread,
// or a synchronous flush (exit, a fatal Qt message, a crash).
std::recursive_mutex g_drainMutex;

constexpr int kMaxFiles = 10;
constexpr long long kMaxBytes = 32LL * 1024 * 1024; // bounded: never grow without limit

FILE *g_file = nullptr;
long long g_written = 0;
bool g_capped = false;
QString g_path;
QtMessageHandler g_prevQt = nullptr;
LPTOP_LEVEL_EXCEPTION_FILTER g_prevFilter = nullptr;

// Registered secrets. Guarded by g_secretMutex (not the drain lock) so
// redact() can be used from UI code without touching the file.
std::mutex g_secretMutex;
QSet<QString> g_secrets;

// scheme://user:password@host/path?query#fragment -> scheme://host/...
// The scheme may be written with one to three slashes (three: no host, as
// in file:///C:/...), the user part may hold more '@' (only the last one
// ends it), and the host may be an [IPv6]:port.
QString stripUrls(const QString &in)
{
	static const QRegularExpression url(QStringLiteral(
		R"re(\b([A-Za-z][A-Za-z0-9+.-]{1,10}):(/{1,3})(?:[^\s/'"<>?#]*@)?([^\s/'"<>?#@]*)([^\s'"<>]*))re"));
	QString out;
	qsizetype last = 0;
	QRegularExpressionMatchIterator it = url.globalMatch(in);
	while (it.hasNext()) {
		const QRegularExpressionMatch m = it.next();
		out += QStringView(in).mid(last, m.capturedStart() - last);
		out += m.capturedView(1);
		if (m.capturedLength(2) == 3) {
			out += QLatin1String(":///");
			if (m.capturedLength(3) + m.capturedLength(4) > 0)
				out += QChar(0x2026);
		} else {
			out += QLatin1String("://");
			out += m.capturedView(3);
			if (m.capturedLength(4) > 0)
				out += QStringLiteral("/\u2026");
		}
		last = m.capturedEnd();
	}
	if (last == 0)
		return in;
	out += QStringView(in).mid(last);
	return out;
}

QString scrub(const QString &in)
{
	QString out = in;
	{
		std::lock_guard<std::mutex> lock(g_secretMutex);
		for (const QString &s : g_secrets)
			out.replace(s, QStringLiteral("[redacted]"));
	}
	// Shapes that must never be written even if nobody registered them.
	// URLs first: everything after the host goes (an RTMP path is the
	// stream key, a query can carry a token or a passphrase, and a private
	// browser-source address is private as a whole), and so does a user
	// name or password written before the host.
	if (out.contains(QLatin1String(":/")))
		out = stripUrls(out);
	static const QRegularExpression streamKey(QStringLiteral("live_[0-9]+_[A-Za-z0-9]{8,}"));
	static const QRegularExpression chatToken(QStringLiteral("oauth:[A-Za-z0-9]{8,}"),
						  QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression bearer(QStringLiteral("(Bearer|OAuth)\\s+[A-Za-z0-9._~+/=-]{8,}"),
					       QRegularExpression::CaseInsensitiveOption);
	// "name": "value" in JSON (encoder or service settings, API replies),
	// with or without a prefix: "password", "api_key", "auth_token"...
	static const QRegularExpression jsonSecret(
		QStringLiteral(R"re("((?:[A-Za-z0-9]+_)*(?:password|passphrase|passwd|secret|token|api_?key|stream_?key|key|auth|authorization|credentials?))"(\s*:\s*)"(?:[^"\\]|\\.)+")re"),
		QRegularExpression::CaseInsensitiveOption);
	// name=value and name: value in plain text.
	static const QRegularExpression assignment(
		QStringLiteral(R"re(\b((?:access|refresh|id)_token|device_code|client_secret|secret|stream_?key|api_?key|password|passphrase|passwd)(["']?\s*[:=]\s*["']?)[^\s"'&,;<>]{4,})re"),
		QRegularExpression::CaseInsensitiveOption);
	out.replace(streamKey, QStringLiteral("[redacted-stream-key]"));
	out.replace(chatToken, QStringLiteral("oauth:[redacted]"));
	out.replace(bearer, QStringLiteral("\\1 [redacted]"));
	out.replace(jsonSecret, QStringLiteral("\"\\1\"\\2\"[redacted]\""));
	out.replace(assignment, QStringLiteral("\\1\\2[redacted]"));
	return out;
}

const char *levelName(int level)
{
	switch (level) {
	case LOG_ERROR:
		return "error";
	case LOG_WARNING:
		return "warning";
	case LOG_INFO:
		return "info";
	default:
		return "debug";
	}
}

int64_t nowFiletime()
{
	FILETIME ft;
	GetSystemTimePreciseAsFileTime(&ft);
	return (int64_t(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

void wakeWriter()
{
	if (g_writerSleeping.exchange(false) && g_wake)
		SetEvent(g_wake);
}

// Producer side: copy, never wait. Returns false when the message was dropped.
bool enqueue(int level, const char *msg, size_t len)
{
	if (!g_accepting.load(std::memory_order_acquire) || !g_slots)
		return false;
	len = std::min<size_t>(len, size_t(kSlotBytes) * kMaxSlotsPerMessage);
	const uint64_t k = std::max<uint64_t>(1, (len + kSlotBytes - 1) / kSlotBytes);
	uint64_t pos = g_enqueuePos.load(std::memory_order_relaxed);
	for (;;) {
		const Slot &last = g_slots[(pos + k - 1) & kMask];
		const uint64_t seq = last.seq.load(std::memory_order_acquire);
		const int64_t diff = int64_t(seq) - int64_t(pos + k - 1);
		if (diff == 0) {
			if (g_enqueuePos.compare_exchange_weak(pos, pos + k, std::memory_order_relaxed))
				break;
		} else if (diff < 0) {
			g_dropped.fetch_add(1, std::memory_order_relaxed);
			g_droppedTotal.fetch_add(1, std::memory_order_relaxed);
			wakeWriter();
			return false;
		} else {
			pos = g_enqueuePos.load(std::memory_order_relaxed);
		}
	}
	const int64_t time = nowFiletime();
	size_t off = 0;
	for (uint64_t i = 0; i < k; ++i) {
		Slot &s = g_slots[(pos + i) & kMask];
		const size_t n = std::min<size_t>(kSlotBytes, len - off);
		if (n)
			memcpy(s.data, msg + off, n);
		off += n;
		s.len = uint16_t(n);
		s.count = i == 0 ? uint16_t(k) : 0;
		s.level = int8_t(level);
		s.time = time;
		s.seq.store(pos + i + 1, std::memory_order_release);
	}
	g_enqueued.fetch_add(1, std::memory_order_relaxed);
	wakeWriter();
	return true;
}

void writeMessage(int level, int64_t time, const QByteArray &msg)
{
	if (!g_file)
		return;
	if (g_written >= kMaxBytes) {
		if (!g_capped) {
			fputs("--- log size limit reached; further messages dropped ---\n", g_file);
			g_capped = true;
		}
		return;
	}
	FILETIME utc{DWORD(uint64_t(time) & 0xffffffffu), DWORD(uint64_t(time) >> 32)}, local{};
	SYSTEMTIME st{};
	FileTimeToLocalFileTime(&utc, &local);
	FileTimeToSystemTime(&local, &st);
	char ts[16];
	snprintf(ts, sizeof(ts), "%02u:%02u:%02u.%03u", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
	const QByteArray clean = scrub(QString::fromUtf8(msg)).toUtf8();
	const int n = fprintf(g_file, "%s [%s] %s\n", ts, levelName(level), clean.constData());
	if (n > 0)
		g_written += n;
}

// Consumer side. Takes up to maxMessages messages off the ring and writes
// them; returns how many it took. Caller holds g_drainMutex.
int drainLocked(int maxMessages)
{
	int taken = 0;
	QByteArray msg;
	while (taken < maxMessages) {
		Slot &first = g_slots[g_dequeuePos & kMask];
		if (first.seq.load(std::memory_order_acquire) != g_dequeuePos + 1)
			break;
		const uint64_t k = std::max<uint16_t>(1, first.count);
		// The producer publishes its slots one after another; wait for the
		// rest of this message (it is copying, not blocked on anything).
		for (uint64_t i = 1; i < k; ++i) {
			const Slot &c = g_slots[(g_dequeuePos + i) & kMask];
			int spins = 0;
			while (c.seq.load(std::memory_order_acquire) != g_dequeuePos + i + 1) {
				if (++spins > 64)
					std::this_thread::yield();
			}
		}
		msg.clear();
		for (uint64_t i = 0; i < k; ++i) {
			const Slot &s = g_slots[(g_dequeuePos + i) & kMask];
			msg.append(s.data, s.len);
		}
		const int level = first.level;
		const int64_t time = first.time;
		for (uint64_t i = 0; i < k; ++i)
			g_slots[(g_dequeuePos + i) & kMask].seq.store(g_dequeuePos + i + kSlots, std::memory_order_release);
		g_dequeuePos += k;
		writeMessage(level, time, msg);
		++taken;
	}
	const uint64_t dropped = g_dropped.exchange(0, std::memory_order_relaxed);
	if (dropped && g_file && !g_capped) {
		const int n = fprintf(g_file, "--- %llu log message(s) dropped: the log writer fell behind ---\n",
				      static_cast<unsigned long long>(dropped));
		if (n > 0)
			g_written += n;
	}
	if ((taken || dropped) && g_file)
		fflush(g_file);
	return taken;
}

bool ringEmpty()
{
	std::lock_guard<std::recursive_mutex> lock(g_drainMutex);
	const Slot &first = g_slots[g_dequeuePos & kMask];
	return first.seq.load(std::memory_order_acquire) != g_dequeuePos + 1;
}

void writerLoop()
{
	g_writerThreadId.store(GetCurrentThreadId());
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
	SetThreadDescription(GetCurrentThread(), L"spindle-log-writer");
	for (;;) {
		int taken = 0;
		if (!g_paused.load(std::memory_order_acquire)) {
			std::lock_guard<std::recursive_mutex> lock(g_drainMutex);
			taken = drainLocked(256);
		}
		if (g_stop.load(std::memory_order_acquire))
			break;
		if (taken)
			continue;
		// Announce the sleep before the last look, so a producer that
		// publishes after that look always sees the flag and wakes us.
		g_writerSleeping.store(true);
		if (g_paused.load() || ringEmpty())
			WaitForSingleObject(g_wake, 100);
		g_writerSleeping.store(false);
	}
}

void flushAll()
{
	if (!g_slots)
		return;
	std::lock_guard<std::recursive_mutex> lock(g_drainMutex);
	while (drainLocked(1 << 30) > 0) {
	}
	if (g_file)
		fflush(g_file);
}

void obsLogHandler(int level, const char *format, va_list args, void *)
{
#ifndef _DEBUG
	if (level > LOG_INFO)
		return;
#endif
	char buf[8192];
	va_list copy;
	va_copy(copy, args);
	const int n = vsnprintf(buf, sizeof(buf), format, copy);
	va_end(copy);

#ifdef _DEBUG
	OutputDebugStringA(buf);
	OutputDebugStringA("\n");
#endif
	enqueue(level, buf, n < 0 ? 0 : std::min<size_t>(size_t(n), sizeof(buf) - 1));
}

void qtHandler(QtMsgType type, const QMessageLogContext &, const QString &msg)
{
	int level = LOG_INFO;
	switch (type) {
	case QtDebugMsg:
		level = LOG_DEBUG;
		break;
	case QtInfoMsg:
		level = LOG_INFO;
		break;
	case QtWarningMsg:
		level = LOG_WARNING;
		break;
	case QtCriticalMsg:
	case QtFatalMsg:
		level = LOG_ERROR;
		break;
	}
#ifndef _DEBUG
	if (level > LOG_INFO)
		return;
#endif
	const QByteArray utf8 = QStringLiteral("[qt] %1").arg(msg).toUtf8();
	enqueue(level, utf8.constData(), size_t(utf8.size()));
	// Qt aborts after a fatal message: write everything now.
	if (type == QtFatalMsg)
		flushAll();
}

LONG WINAPI crashFilter(EXCEPTION_POINTERS *info)
{
	// Best effort: the lines just before a crash matter most. Not from the
	// writer itself (its drain may be half done), and a lock another thread
	// holds is not waited for.
	if (g_slots && GetCurrentThreadId() != g_writerThreadId.load() && g_drainMutex.try_lock()) {
		drainLocked(1 << 30);
		if (g_file)
			fflush(g_file);
		g_drainMutex.unlock();
	}
	return g_prevFilter ? g_prevFilter(info) : EXCEPTION_CONTINUE_SEARCH;
}

void pruneOldLogs(const QString &dir)
{
	QDir d(dir);
	const QFileInfoList files = d.entryInfoList({QStringLiteral("spindle-*.txt")}, QDir::Files, QDir::Time);
	for (int i = kMaxFiles - 1; i < files.size(); ++i)
		QFile::remove(files[i].absoluteFilePath());
}

void vlog(int level, const char *fmt, va_list args)
{
	blogva(level, fmt, args);
}

} // namespace

void install(const QString &logsDir)
{
	pruneOldLogs(logsDir);
	const QString name =
		QStringLiteral("spindle-%1.txt").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH-mm-ss")));
	g_path = QDir(logsDir).filePath(name);

	if (!g_slots) {
		g_slots = new Slot[kSlots];
		for (uint64_t i = 0; i < kSlots; ++i)
			g_slots[i].seq.store(i, std::memory_order_relaxed);
	}
	{
		std::lock_guard<std::recursive_mutex> lock(g_drainMutex);
		g_file = _wfopen(reinterpret_cast<const wchar_t *>(g_path.utf16()), L"wb");
		g_written = 0;
		g_capped = false;
	}
	g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	g_stop.store(false);
	g_accepting.store(true, std::memory_order_release);
	g_writer = std::thread(writerLoop);

	base_set_log_handler(obsLogHandler, nullptr);
	g_prevQt = qInstallMessageHandler(qtHandler);
	g_prevFilter = SetUnhandledExceptionFilter(crashFilter);
}

void uninstall()
{
	qInstallMessageHandler(g_prevQt);
	SetUnhandledExceptionFilter(g_prevFilter);
	g_paused.store(false);
	g_stop.store(true, std::memory_order_release);
	if (g_wake)
		SetEvent(g_wake);
	if (g_writer.joinable())
		g_writer.join();
	// Nothing is taken after this; what is already queued is written.
	g_accepting.store(false, std::memory_order_release);
	flushAll();
	std::lock_guard<std::recursive_mutex> lock(g_drainMutex);
	if (g_file) {
		fclose(g_file);
		g_file = nullptr;
	}
	if (g_wake) {
		CloseHandle(g_wake);
		g_wake = nullptr;
	}
}

void flush()
{
	flushAll();
}

QString currentLogFile()
{
	return g_path;
}

void info(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	vlog(LOG_INFO, fmt, args);
	va_end(args);
}

void warn(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	vlog(LOG_WARNING, fmt, args);
	va_end(args);
}

void error(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	vlog(LOG_ERROR, fmt, args);
	va_end(args);
}

void registerSecret(const QString &secret)
{
	if (secret.size() < 6)
		return;
	std::lock_guard<std::mutex> lock(g_secretMutex);
	g_secrets.insert(secret);
}

void forgetSecret(const QString &secret)
{
	std::lock_guard<std::mutex> lock(g_secretMutex);
	g_secrets.remove(secret);
}

QString redact(const QString &text)
{
	return scrub(text);
}

namespace testing {

void pauseWriter(bool paused)
{
	g_paused.store(paused, std::memory_order_release);
	if (!paused && g_wake)
		SetEvent(g_wake);
}

bool enqueueRaw(int level, const char *message)
{
	return enqueue(level, message, strlen(message));
}

QueueStats stats()
{
	QueueStats s;
	s.capacitySlots = int(kSlots);
	s.slotBytes = kSlotBytes;
	s.enqueued = g_enqueued.load();
	s.droppedTotal = g_droppedTotal.load();
	const uint64_t head = g_enqueuePos.load();
	uint64_t tail;
	{
		std::lock_guard<std::recursive_mutex> lock(g_drainMutex);
		tail = g_dequeuePos;
	}
	s.usedSlots = int(head - tail);
	return s;
}

} // namespace testing

} // namespace spindle::log
