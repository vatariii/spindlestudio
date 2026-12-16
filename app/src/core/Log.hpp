// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QString>

#include <cstdint>

namespace spindle::log {

// Installs the libobs log handler and a Qt message handler that both write to
// a single bounded log file in logsDir(). Keeps the newest kMaxFiles logs.
//
// Logging never waits: a message is copied into a bounded lock-free queue
// (2 MiB) and a low-priority writer thread scrubs and writes it, so libobs'
// video, audio and output threads are never held up by the disk. A full queue
// drops the message and the log says how many were lost. The queue is written
// out synchronously on uninstall(), flush(), a fatal Qt message and a crash.
void install(const QString &logsDir);
void uninstall();
// Writes everything queued so far before returning.
void flush();
QString currentLogFile();

void info(const char *fmt, ...);
void warn(const char *fmt, ...);
void error(const char *fmt, ...);

// Secrets (stream keys, access/refresh tokens) are registered while they are
// in memory; every log line is scrubbed of them before it is written, and of
// anything shaped like a Twitch stream key or an OAuth bearer token even when
// it was never registered. Values shorter than 6 characters are ignored.
void registerSecret(const QString &secret);
void forgetSecret(const QString &secret);
// Applies the same scrubbing to text bound for the UI, reports or exports.
QString redact(const QString &text);

// QA only.
namespace testing {
struct QueueStats {
	int capacitySlots = 0;
	int slotBytes = 0;
	int usedSlots = 0;
	uint64_t enqueued = 0;
	uint64_t droppedTotal = 0;
};
// A paused writer leaves the queue to fill, as a stalled disk would.
void pauseWriter(bool paused);
// Queues one message as the libobs handler does (no formatting).
bool enqueueRaw(int level, const char *message);
QueueStats stats();
} // namespace testing

} // namespace spindle::log
