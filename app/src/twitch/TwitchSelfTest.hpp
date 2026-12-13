// SPDX-License-Identifier: GPL-2.0-or-later
//
// Offline checks of the Twitch module: WebSocket framing and handshake,
// EventSub dispatch with fake data, scope selection, HTTP helpers and log
// redaction. No network access, no credential store access, no real tokens:
// every value used is an obviously fake placeholder.
#pragma once

#include <QStringList>

namespace spindle::twitch {

// Appends one "PASS: <check>" or "FAIL: <check> — <detail>" line per check to
// log (when given). Returns true when every check passed. Needs a
// QCoreApplication (EventSubClient uses timers) but no running event loop.
bool runTwitchSelfTests(QStringList *log);

} // namespace spindle::twitch
