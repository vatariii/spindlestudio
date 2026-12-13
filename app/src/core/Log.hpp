// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QString>

namespace spindle::log {

// Installs the libobs log handler and a Qt message handler that both write to
// a single bounded log file in logsDir(). Keeps the newest kMaxFiles logs.
void install(const QString &logsDir);
void uninstall();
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

} // namespace spindle::log
