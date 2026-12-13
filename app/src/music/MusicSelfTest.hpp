// SPDX-License-Identifier: GPL-2.0-or-later
//
// Offline self-test for the music module. It never touches Spindle's real
// database, Spindle or any media app: every database it reads is a fixture
// it creates itself under <scratchDir>/spindle-music-selftest, with Spindle's
// exact table layout and fake requesters (fake_viewer_1, ...).
//
// Checks: the read-only queue reader (rows, order, status counts, Spindle's
// state mapping, timestamps), change detection through PRAGMA data_version
// after a separate read-write connection commits, that reading never changes
// the database files (SHA-256 and modification time of the database and its
// WAL), unsupported user_version and table layouts, missing and unreadable
// files, the named-pipe probe (on a pipe of its own), the GSMTC session
// choice and Apple Music artist/album split, and the progress clock.
#pragma once

#include <QString>
#include <QStringList>

namespace spindle::music {

// Appends one "PASS: ...", "FAIL: ..." or "INFO: ..." line per check to `log`
// (which may be null). Returns true when no check failed. Call it on the main
// thread: the threaded part runs a short local event loop (at most 5 s).
bool runMusicSelfTests(const QString &scratchDir, QStringList *log);

} // namespace spindle::music
