// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QString>

namespace spindle {
class Studio;
}

namespace spindle::diagnostics {

// Removes what must never leave the computer from text bound for a report:
// registered secrets and anything shaped like a stream key or token
// (log::redact), the Windows user folder, and the path and query of every
// URL (only scheme and host stay, so private overlay URLs are not exported).
QString sanitize(const QString &text);

// Writes a plain-text troubleshooting report chosen by the user: versions,
// modules, encoders, video/output/stream settings (never the key), engine
// statistics and the sanitized tail of the current log. Nothing is uploaded.
bool exportReport(Studio *studio, const QString &file, QString *error);

} // namespace spindle::diagnostics
