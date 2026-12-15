// SPDX-License-Identifier: GPL-2.0-or-later
//
// Publishes Studio's own moments on the event bus: the stream going live or
// ending, a recording starting or stopping, and the program scene changing.
// Only real changes are published (not every status tick).
#pragma once

namespace spindle::engine {
class BroadcastEngine;
}

namespace spindle::events {
class EventBus;

void connectEngineEvents(engine::BroadcastEngine *engine, EventBus *bus);

} // namespace spindle::events
