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

} // namespace spindle::log
