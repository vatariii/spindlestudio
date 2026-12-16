// SPDX-License-Identifier: GPL-2.0-or-later
//
// Typed messages into browser-source pages (engine contract 1.8).
//
// obs-browser registers the proc "javascript_event(string eventName, string
// jsonString)" on each browser source. Its renderer parses jsonString as JSON
// and re-serializes it into `new CustomEvent(<eventName>, {detail: <json>})`,
// so the payload can only ever arrive as data. The event name, however, is
// pasted into that script as-is, so it is restricted here to a fixed pattern.
#pragma once

#include <obs.h>

#include <QString>

namespace spindle::engine::browser {

inline constexpr int kMaxEventJsonBytes = 256 * 1024;

// [a-z][a-z0-9-]{0,31}
bool isValidEventName(const QString &eventName);
// True when the text parses as one JSON object within the size limit.
bool isValidEventJson(const QString &jsonObject);
// Dispatches the event; false when the source is not a browser source, the
// name or JSON are refused, or the proc is unavailable.
bool dispatch(obs_source_t *source, const QString &eventName, const QString &jsonObject);
// Reloads the page without cache (the browser source's own "Refresh cache of
// current page" button). False when the source is not a browser source.
bool reload(obs_source_t *source);

bool isBrowserSource(obs_source_t *source);
// Page control above level 1 ("read OBS status") lets a page call frontend
// functions Spindle Studio does not provide. Lowers webpage_control_level in
// these settings (or this settings patch) to 1 and keeps the original value
// next to it. True when it lowered something.
bool clampControlLevel(obs_data_t *settings, const char *sourceName);
// The same, for settings about to be applied to source: a no-op unless it is
// a browser source. Call it before obs_source_update, so the page never runs
// with the higher level even for one frame.
bool clampBeforeUpdate(obs_source_t *source, obs_data_t *settings);

} // namespace spindle::engine::browser
