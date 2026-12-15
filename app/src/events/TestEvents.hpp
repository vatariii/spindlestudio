// SPDX-License-Identifier: GPL-2.0-or-later
//
// Clearly marked test events for previews, auditions and QA. Every event is
// fake (the broker forces that), names start with "Test", and texts say they
// are tests. They travel the same path as real events so what is previewed is
// what would happen, but no consumer may turn them into a real outside action.
#pragma once

#include "twitch/TwitchEvents.hpp"

#include <QString>
#include <QStringList>

namespace spindle::events {

// Kinds: follow, sub, resub, gift, cheer, raid, redemption, chat, chat-mod,
// chat-emote, chat-reply, chat-long, notice.
QStringList testEventKinds();
twitch::ActivityEvent makeTestEvent(const QString &kind);

} // namespace spindle::events
