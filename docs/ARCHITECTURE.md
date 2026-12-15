# Spindle Studio architecture (Stage 2)

## Shape

```
spindle-studio.exe (C++20, Qt 6, Windows)
├─ ui/          workspace: sidebar, Broadcast, Scenes, Audio, Music, Assets, Activity, Settings,
│               upcoming-stage pages, inspector, mixer + filter chains, transport (output bar),
│               Go Live sheet, performance strip, dialogs
│  ├─ broadcast/ Now playing and Activity docks beside the program preview
│  ├─ audio/    Audio console: stereo meters, faders, routing, inspector, track matrix
│  ├─ music/    Music page (now playing, Spindle queue and control, Tonearm studio)
│  ├─ assets/   Assets page (library, metadata, usage, relink)
│  └─ twitch/   Settings › Connections account panel, Activity page
├─ app/         Studio (settings, profiles, collections, stream keys, streaming workflow,
│               held imported web pages), Onboarding, Diagnostics (sanitised export),
│               OverloadAnalyzer (advice from engine counters)
├─ engine/      BroadcastEngine contract 1.6 (typed, versioned)  ◄── the only door to the engine
│   └─ ObsEngine   in-process libobs 33.0.3 adapter: preview, scenes, sources, filters,
│                  meters, recording and streaming outputs, collection load/save,
│                  isolated source auditions (ObsAudition)
├─ twitch/      TwitchBroker: device sign-in, token store, Helix calls, EventSub client
├─ music/       NowPlayingService (Windows media sessions), SpindleQueue (read-only SQLite),
│               SpindleControl (versioned local pipe client), SpindleFakeOwner (QA only)
├─ assets/      AssetLibrary (index, hashes, licence notes, usage), MetadataWorker
├─ migration/   read-only OBS Studio discovery, import of copies, held web pages, rollback
├─ core/        paths, redacting log, settings, Credential Manager store, process metrics,
│               generated test media
└─ qa/          scripted QA runner (--qa) driving the same Studio/engine/page entry points
```

The upstream OBS Studio checkout (`upstream/obs-studio`, tag 33.0.3) is **not modified**. Spindle
Studio is added to the upstream CMake project from outside through `CMAKE_PROJECT_INCLUDE`
(`cmake/spindle-inject.cmake`), so the app links the exact libobs, Qt 6 and properties-view built
from the pinned tag. Stage 2 adds Qt Network (TLS through the Schannel backend) and turns the
rtmp-services update check off (`ENABLE_SERVICE_UPDATES=OFF`), so loading that module makes no
network request. Upstream win-capture ignores `ENABLE_COMPAT_UPDATES=OFF` and requests its
compatibility list on every load, so the build also sets an empty `COMPAT_URL`: the request
fails inside curl before any DNS lookup and the bundled list is used. With the default
configuration a launch opens no network connection; Twitch traffic starts only after the owner
signs in, and a stream only after a confirmed Go Live.

## Engine contract

`app/src/engine/BroadcastEngine.hpp` and `EngineTypes.hpp` define the boundary between the
workspace and any engine adapter.

- **Versioned.** Contract 1.6. 1.1 added `registeredTypeIds()`, 1.2 `preservedData()`, 1.3
  streaming (`StreamConfig`, `StreamStatus`, `StreamPhase`), 1.4 filters and source settings,
  1.5 the input peak before the fader (`AudioLevels::inputPeakDb`), 1.6 isolated auditions
  (`createAudition`, `SourceAudition`) and the capture counters in `EngineStats`
  (`captureSources`, `captureStalled`). Minor versions only add.
- **Typed.** Plain value types; the UI never sees `obs_*` pointers. Sources, scenes and items are
  addressed by UUID and item id.
- **Thread rule.** Every method is called on the Qt main thread and every signal is emitted on it.
  libobs callbacks (signals, output events, volmeters) are marshalled to the main thread.
- **Non-blocking.** No method waits on the network or on the render, audio or encoder threads.

### Streaming state machine

`StreamPhase`: Idle → Validating → Connecting → **Live** → (Reconnecting ⇄ Live) → Stopping → Idle,
or → Failed. **Live is set only when libobs reports that the output started**, never when the
button is pressed. Reconnecting happens only after a disconnect while Live; every other stop code
is a failure with a plain-language reason. Nothing starts a stream except a confirmed user action
in the Go Live sheet (destination, encoder, bitrate, resolution, tracks; the key is never shown).
A stream to 127.0.0.1 is labelled **LOCAL TEST**. Stream keys live in the Windows Credential
Manager (`stream/twitch`, `stream/custom`) and are registered with the log redactor while in use.

Twitch **Enhanced Broadcasting** (several renditions with settings chosen by Twitch) is **not
offered**: its workflow is part of OBS Studio's own frontend, and Twitch has not published a way
for independent applications to use it. Spindle Studio sends one rendition and does not present
itself as another application. Settings › Stream and the Go Live sheet say so; the reasoning is in
[DECISIONS.md](DECISIONS.md#d1-twitch-enhanced-broadcasting-one-rendition-not-offered). The Twitch VOD track uses libobs'
multitrack RTMP output (track 2 by default).

### Recording preset

Settings › Output offers the studio preset as one confirmed action: canvas 2560×1440 at 60 fps,
NV12, Rec. 709, limited range; recording NVENC AV1, CQP 18, preset P5, quarter-resolution
multipass, look-ahead off, adaptive quantisation on, Hybrid MP4, tracks 1–3; streaming NVENC H.264
at 6000 kbps scaled to 1920×1080. It refuses, and says why, if the NVENC encoders are missing.

## Real-time paths

- **No routine GPU readback.** The preview is a libobs display; guides are drawn only into it.
  QA screenshots use `PrintWindow`.
- **Meters:** the volmeter callback stores atomics; the Broadcast mixer polls at 30 Hz and the
  Audio console at 20 Hz (both 10 Hz in low-impact mode), each only while visible. The console
  meter is stereo, in dBFS, holds the peak for 1.5 s and latches clipping (≥ −0.5 dBFS) until
  clicked or for 10 s.
- **Hidden panels stop polling** (meters, Music, docks, Assets); sources and outputs keep running.
  See [DECISIONS.md](DECISIONS.md#d4-hidden-panels-stop-polling-sources-keep-running).
- **Bounded, coalesced events** from libobs threads; bounded logs (10 files × 32 MB); debounced,
  atomic collection saves.
- **Performance strip:** fps, render time, lagged and skipped frames, and CPU and memory for the
  whole process family (Spindle Studio plus its browser helpers), with a per-process tooltip.
  GPU load is not measured. The strip also feeds the overload analyzer (below).

## Overload diagnostics

`app/src/app/OverloadAnalyzer` turns the engine's cumulative counters into named causes. It reads
numbers only and holds no engine handle, so it cannot change quality, stop an output, close an
application or touch a source.

| Cause | Counter | Raised at |
| --- | --- | --- |
| Render lag | frames rendered late (`obs_get_lagged_frames`) | 1 % warning, 5 % critical |
| Encode lag | frames skipped by encoding | 1 % / 5 % |
| Network | frames dropped by the stream output while live | 1 % / 5 %, after a 5 s stream warm-up |
| Reconnecting | the stream output is reconnecting | critical while it lasts |
| Slow disk | frames dropped by the recording while encoding keeps up | 0.5 % / 5 %, after a 5 s warm-up |
| Disk space | free space on the recording drive while recording | under 10 GB warning, under 2 GB critical |
| Capture | game, window or device capture in the program scene with no picture | warning |
| Unknown | frame rate under 90 % of target with none of the above | warning |

Deltas are taken over a rolling 10 s window after a 5 s warm-up. A cause is raised after two
evaluations above its threshold and recovers after five below a lower one (0.5 %), so it does not
flicker. A cause that recovered is not announced again for 60 s. A counter going backwards (an
output restarted) clears the window. The strip's health chip shows the top finding; its tooltip
lists every finding with its evidence and suggested fix. Raised, escalated (critical) and
recovered findings are announced in the notice bar.

## Connected services

| Service | Stage 2 shape |
| --- | --- |
| Twitch broker | **In process** (`twitch/TwitchBroker`). There is no IPC, listener or local server, so nothing outside the process can talk to it. OAuth device code flow with a **public** Client ID that the user registers: no client secret exists anywhere. Tokens are kept only in the Windows Credential Manager (`twitch/oauth`), validated at start and hourly, refreshed about 5 minutes before expiry, and revoked on sign-out. Scopes are requested per feature group the user ticks. |
| EventSub | TLS WebSocket to `wss://eventsub.wss.twitch.tv/ws`, written on `QSslSocket`. Message-id de-duplication (last 1000), a 10-minute age check, keepalive timeout, `session_reconnect`, exponential backoff (1 s … 60 s, ±20 % jitter), a bounded queue of 500 with a drop counter, and revocation handling. Events feed Activity, which keeps the last 200 in memory only. |
| Now playing | `music/NowPlayingService` reads Windows media sessions (GSMTC) on its own thread, shared by the Music page and the Broadcast dock and running only while one of them is visible. Play/pause/next/previous are sent only when the user clicks them. |
| Spindle (read) | `music/SpindleQueue` opens Spindle's `requests.db` **read-only** on a worker thread while the Music page is visible. Spindle stays the only writer. |
| Spindle (control) | `music/SpindleControl` speaks the versioned local protocol in [SPINDLE_CONTROL_PROTOCOL.md](SPINDLE_CONTROL_PROTOCOL.md): a named pipe restricted to the user's SID and session, one owner lease, request ids and idempotency keys, and results `accepted`, `rejected`, `unavailable`, `conflict` (plus `uncertain` on a timeout). Spindle remains the only writer of its database and the only bot. Released Spindle builds do not offer the pipe, so the Music page stays read-only; the Spindle side is a proposed patch awaiting the owner's approval. |
| Tonearm | Built from its own repository by `scripts/build-tonearm.ps1` into `spindle-plugins\` beside `bin\`, and loaded as a native libobs module (the `tonearm_now_playing` source) only because its name is on Spindle Studio's plugin allowlist. Never loaded from OBS Studio's plugin folders. The Music page edits a private audition (contract 1.6) with Tonearm's 10 presets and 4 layouts; the live source changes only on *Apply to live*. Online animated artwork sends the artist and album name to artwork.m8tec.top (an unofficial third-party service) and itunes.apple.com, so it is off by default and asks for consent every time it is switched on; a local folder works without the network. |
| Assets | A local index of files the user adds: content hash, size, type, dimensions or duration, licence note, and usage across collections. Files are referenced in place, never moved or uploaded. |

## Collections and data ownership

- State lives in `%APPDATA%\Vatari\Spindle Studio` (or `--config-dir`): `settings.json`,
  `collections\`, `logs\`, `imports\`, `media\` and the asset index. Secrets are never stored
  there.
- `%APPDATA%\obs-studio`, `%ProgramData%\obs-studio-hook` and the OBS Studio install are only ever
  **read**. QA hashes them before and after.
- **Unsupported data is carried through.** Unknown sources, items, filters and devices are kept as
  JSON and written back in place on save (contract 1.2 `preservedData()`).
- **Imported web pages are held.** A browser source imported from OBS keeps its remote URL in
  `spindle_review_url` and shows `about:blank` until the user chooses *Load this page…* in the
  Inspector. Local HTML files are not held.
- **Switching collections** follows OBS Studio's `ClearSceneData` sequence and fails closed if a
  source leaks.

## Modules and capture safety

Core modules loaded from the allowlist: image-source, obs-ffmpeg, obs-nvenc, obs-x264,
obs-outputs, obs-filters, obs-transitions, win-dshow, win-wasapi, obs-text, text-freetype2,
nv-filters, **rtmp-services** and **obs-browser**. Optional Spindle plugins, from
`spindle-plugins\` only: **tonearm**. Everything else upstream builds (obs-websocket, obs-webrtc,
frontend-tools, scripting, vst, decklink, aja, vlc) is skipped by libobs as "not on safe list"
without running its code.

- **obs-browser** runs CEF helpers as child processes, with its cache in Spindle Studio's own
  module config folder. Without OBS Studio's frontend, page-control levels above 1 can crash the
  host, so the level is clamped to 1 (read-only) on create and on every update.
- **win-capture** is loaded only when its graphics-hook installer is a guaranteed no-op (the files
  in `%ProgramData%\obs-studio-hook` already exist and are at least as new), and never when
  elevated. Spindle Studio does not bypass anti-cheat or protected capture.

## Safety boundaries in Stage 2

- No stream starts without a confirmed Go Live. QA streams only to an ffmpeg listener on
  127.0.0.1, with throwaway keys in an isolated credential namespace.
- No secrets in settings, SQLite, logs, screenshots, Git or overlay URLs. The log redacts
  registered secrets and key-, token- and bearer-shaped values; the diagnostics export also strips
  URL paths, the home folder and the account name.
- No network listeners and no arbitrary shell actions. Twitch channel settings and rewards are
  never changed.
- The only inter-process channel is the Spindle control pipe, which Spindle owns and Spindle
  Studio connects to as a client. The pipe is limited to the user's own account and session; the
  QA's fake owner uses a random name, never the production one.
- Destructive actions ask first. Monitoring of desktop or application capture is refused
  (feedback loop).
