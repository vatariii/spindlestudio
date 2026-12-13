# Spindle Studio architecture (Stage 1)

## Shape

```
spindle-studio.exe (C++20, Qt 6, Windows)
├─ ui/          workspace: sidebar, Broadcast, Scenes, Audio, Settings, planned-module pages,
│               inspector, mixer, output bar, performance strip, dialogs
├─ app/         Studio (application state: settings, profiles, collections, save debounce),
│               Onboarding (test profile + generated test scenes)
├─ engine/      BroadcastEngine contract 1.2 (typed, versioned)  ◄── the only door to the engine
│   └─ ObsEngine   in-process libobs 33.0.3 adapter: preview display, scenes, sources,
│                  audio meters, recording output, collection load/save
├─ migration/   read-only OBS Studio discovery, import of copies, manifests, rollback
├─ core/        paths, bounded logging, settings storage, locally generated test media
└─ qa/          scripted QA runner (--qa), drives the same Studio/engine/page entry points
```

The upstream OBS Studio checkout (`upstream/obs-studio`, tag 33.0.3) is **not modified**. Spindle
Studio is added to the upstream CMake project from outside through `CMAKE_PROJECT_INCLUDE`
(`cmake/spindle-inject.cmake`). A wrapper for `message_configuration()` in `cmake/hook/` calls
`add_subdirectory(app)` once `OBS::libobs` and the `obs-studio` target exist. The app therefore
links the exact libobs, Qt 6 and properties-view built from the pinned tag, and the upstream OBS
Studio frontend still builds and runs on its own. The fallback (an obs-websocket shell over
localhost) was not needed.

## Engine contract

`app/src/engine/BroadcastEngine.hpp` and `EngineTypes.hpp` define the boundary between the
workspace and any engine adapter:

- **Versioned.** Contract major 1, minor 2 (`kContractMajor/kContractMinor`). 1.1 added
  `registeredTypeIds()`, 1.2 added `preservedData()`. Minor versions only add.
- **Typed.** Plain value types (`SceneInfo`, `SceneItemInfo`, `ItemTransform`, `AudioChannelInfo`,
  `OutputStatus`, `EngineStats`, `MissingAsset`, `PreservedData`, ...). The UI never sees `obs_*`
  pointers. Sources, scenes and items are addressed by UUID and item id.
- **Thread rule.** Every method is called on the Qt main thread and every signal is emitted on it.
  The adapter marshals libobs callbacks (signal handlers, output events, volmeter callbacks) to
  the main thread.
- **Non-blocking.** No method waits on network or the render, audio or encoder threads. Starting
  and stopping a recording is asynchronous (`OutputPhase`: Inactive → Starting → Active →
  Stopping → Inactive / Failed), and the UI shows each phase.
- **Engine-specific editors** (source properties, encoder options) are hosted through
  `SettingsEditor` and `ObsPropertiesDialog` (upstream properties-view). Only explicitly changed
  encoder options are stored. Nothing is silently defaulted or rewritten.

## Real-time paths

- **No routine GPU readback.** The preview is a libobs display (`obs_display`) drawing the
  program into a native child window; guides (selection, safe areas) are drawn into that display
  only, never into the program texture. QA screenshots use `PrintWindow` on the window, outside the
  render pipeline.
- **Meters** (`ObsAudioMeter`): the libobs volmeter callback runs on the audio thread and only
  stores atomics. The mixer polls them at 30 Hz (10 Hz in low-impact mode). Nothing allocates or
  locks on the audio thread.
- **Bounded, coalesced events.** Scene-item, transform and audio-state changes from libobs threads
  are coalesced per key (`m_pendingItemRefresh`, `m_pendingTransform`, `m_pendingAudio`), so a
  burst becomes one UI refresh and the queue can't grow without limit.
- **Bounded logs.** At most 10 files of 32 MB each. Collection saves are debounced (1.5 s) and
  written atomically (`obs_data_save_json_safe` with a `.bak`, retried on sharing violations).
- **Performance strip** shows only engine data: active fps, average render time, lagged frames
  (render), skipped frames (encoder lag), process CPU, resident memory, free disk on the recording
  volume, base → output resolution.

## Collections and data ownership

- Spindle Studio state lives in `%APPDATA%\Vatari\Spindle Studio` (or `--config-dir`):
  `settings.json` (workspace, profiles, schema version 1), `collections\*.json`, `logs\`,
  `imports\` (migration manifests), `media\` (generated test card and tone).
- `%APPDATA%\obs-studio` is only ever **read** by migration discovery. QA verifies this by hash.
- **Unsupported data is carried through, not dropped.** libobs refuses to create sources of
  unregistered types, so on load `stripUnavailable()` removes unknown sources, their scene items,
  unknown filters and unknown global devices from the data. It keeps them as JSON with their
  owner and original index. On save, `restoreUnavailable()` puts them back in place. The UI lists
  them as "kept unchanged, not loaded" (contract 1.2 `preservedData()`).
- **Switching collections** follows OBS Studio's `ClearSceneData` sequence: release engine
  references, remove all sources, pump posted events, wait for libobs' destroy queue, then verify
  that nothing is left. If something is still alive (a leaked reference), loading and saving are
  locked until restart, so a half-cleared state can never overwrite a collection file. A
  switch is refused if the current collection can't be saved first.

## Modules and capture safety

Only an allowlist of core modules is loaded: image-source, obs-ffmpeg, obs-nvenc, obs-x264,
obs-outputs, obs-filters, obs-transitions, win-dshow, win-wasapi, obs-text, text-freetype2,
nv-filters. Modules that need the OBS Studio frontend, open network listeners (obs-websocket,
obs-browser) or are outside Stage 1 are not loaded. They are still built and present on disk,
because libobs 33 stops loading at the first module missing from its compiled-in list. libobs
skips them as "not on safe list" without running their code. `win-capture` is loaded only when its
graphics-hook installer is a guaranteed no-op. On load it copies hook DLLs into
`%ProgramData%\obs-studio-hook`, which belongs to the user's OBS Studio install, so it is loaded
only if the files there already exist and are at least as new, and never when elevated.

## Safety boundaries in Stage 1

- No streaming output exists. Go Live is a disabled control labelled Stage 2.
- No accounts, OAuth, tokens or stream keys are read, stored or logged. Migration never opens
  `service.json`, reads only allow-listed profile keys, and skips any key that looks sensitive.
- No network listeners. No browser sources, no HTML or script execution, no shell actions.
- Monitoring of desktop or application audio captures is refused (feedback loop).
- Destructive actions (delete scene, remove source, remove collection, rollback) ask first.

## Future service boundaries (design only, nothing implemented)

| Service | Boundary |
| --- | --- |
| Twitch broker | Separate process. OAuth device-code or PKCE (no embedded client secret), tokens only in Windows Credential Manager, EventSub over WebSocket. Talks to the app over authenticated loopback IPC (named pipe with an ACL or loopback socket with a per-session token and origin check). Never puts tokens in overlay URLs or logs. |
| Event bus | Typed, versioned events (`chat.message`, `channel.points.redeem`, `stream.state`, ...). Bounded queues with drop counters, never on the render or audio threads. |
| Storage | SQLite for history, analytics and automation state. Secrets never stored there. |
| Automation Studio / Kerlo Bot | Rules over the event bus with an explicit action allowlist. No arbitrary shell actions by default. Broadcaster-affecting actions (scene switch while live, stop stream) need explicit consent per rule. Channel-points rules map redemptions to allowlisted actions. |
| Overlays (Liquid Glass Messages, Enchantments) | Rendered from typed data, not from chat-supplied HTML. If a browser surface is used, it is a sandboxed local page with a strict CSP, a per-session token not in the URL, and no wildcard privileged `postMessage`. |
| Tonearm, Spindle (music) | Stay independent releases and integrate through the event bus and documented IPC, not linked into this process. |
| Plugin API | libobs plugins plus a narrower Spindle plugin contract, versioned like `BroadcastEngine`. |
| Insights | Reads only measured data (engine stats, output stats, event history). |
