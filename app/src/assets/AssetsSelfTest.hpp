// SPDX-License-Identifier: GPL-2.0-or-later
//
// Self-tests for the asset library and the metadata worker. Every fixture is
// generated locally inside a new, uniquely named folder below scratchDir (a
// PNG with alpha, a JPEG, a nested PNG, a short WAV, an HTML overlay, a text
// file and a dot file that must be ignored). Nothing outside that folder is
// read or written. The folder is removed again when every check passed and
// kept for inspection otherwise.
//
// Checks: folder indexing (recursive and not), skipped files, kinds, image
// size and alpha, WAV duration and channels (FFmpeg), thumbnails (direct and
// through the worker's queue and disk cache), tags / favourite / note and
// search filters, JSON round trip, damaged-file backup, missing detection
// after a rename, relink, folder relink after the whole folder moved, removal
// from the library, and that no fixture file was changed, added or deleted.
//
// Video probing is not covered here (no video encoder is used to make
// fixtures); it is exercised by the main session's media tests.
//
// Needs a QCoreApplication (the worker check spins a local event loop).
// Returns true when every check passed. *log receives one line per check:
// "PASS name: detail" or "FAIL name: detail" (and "SKIP ..." / "INFO ...").
#pragma once

#include <QString>
#include <QStringList>

namespace spindle::assets {

bool runAssetsSelfTests(const QString &scratchDir, QStringList *log);

} // namespace spindle::assets
