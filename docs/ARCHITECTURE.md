# Spindle Studio architecture (Stage 4)

## Shape

```
spindle-studio.exe (C++20, Qt 6, Windows)
├─ ui/          workspace: sidebar, Broadcast, Scenes, Audio, Assets, Settings, inspector, mixer
│               and filter chains, transport (output bar), Go Live sheet, status strip, dialogs,
│               TransitionsManager (named transitions and per-scene overrides)
│  ├─ broadcast/ Now playing and Activity docks beside the program preview
│  ├─ audio/    Audio console: stereo meters, faders, routing, inspector, track matrix
│  ├─ chat/     Chat page (ChatView, composer, moderation), OverlayPanel (Liquid Glass)
│  ├─ alerts/   Alerts page (pack mapping, private audition stage, queue, history)
│  ├─ automation/ Automation page (rules, dry run, arming, audit, rewards), RuleDialog
│  ├─ insights/ Insights page (broadcast, app and PC scopes, sessions, CSV export)
│  ├─ music/    Music page (now playing, Spindle queue and control, Tonearm studio)
│  ├─ assets/   Assets page (library, metadata, usage, relink)
│  └─ twitch/   Settings › Connections account panel, Activity page
├─ app/         Studio (settings, profiles, collections, stream keys, streaming workflow, held
│               imported web pages), Onboarding, Diagnostics (sanitised export),
│               OverloadAnalyzer, HealthMonitor (one collector for the strip and Insights)
├─ events/      EventBus (typed, ordered, in process), engine events, TEST event factory
├─ chat/        ChatService, ChatModel (bounded history), ChatAssets (badges, 7TV, avatars),
│               ImageCache (allowlisted hosts, memory only)
├─ overlay/     LiquidGlassOverlay: private copy of the owner's overlay, typed bridge
├─ alerts/      AlertEngine (queue, program playback), AlertPack (header-only media reading)
├─ automation/  rules model, AutomationEngine (dry run / armed, audit), RewardsService
├─ engine/      BroadcastEngine contract 1.15 (typed, versioned)  ◄── the only door to the engine
│   └─ ObsEngine   in-process libobs 33.0.3 adapter: preview, scenes, sources, filters, meters,
│                  outputs, collection load/save, auditions (ObsAudition), named transitions
│                  (ObsTransitions), browser events (ObsBrowserEvents), alert stages
│                  (ObsAlertStage)
├─ twitch/      TwitchBroker: device sign-in (owner and optional bot account), token store,
│               Helix calls, EventSub client
├─ music/       NowPlayingService (Windows media sessions), SpindleQueue (read-only SQLite),
│               SpindleControl (versioned local pipe client), SpindleFakeOwner (QA only)
├─ assets/      AssetLibrary (index, hashes, licence notes, usage), MetadataWorker
├─ migration/   read-only OBS Studio discovery, import of copies, held web pages, rollback,
│               TransitionReconcile (planning is read-only; applying is confirmed)
├─ core/        paths, redacting log, settings, Credential Manager store, JsonStore, process
│               and host metrics (ProcessStats, HostStats), generated test media
└─ qa/          scripted QA runner (--qa) driving the same Studio, engine and page entry points
```

The upstream OBS Studio checkout (`upstream/obs-studio`, tag 33.0.3) is **not modified**. Spindle
Studio is added to the upstream CMake project from outside through `CMAKE_PROJECT_INCLUDE`
(`cmake/spindle-inject.cmake`), so the app links the exact libobs, Qt 6 and properties-view built
from the pinned tag. Qt Network uses the Schannel TLS backend. The rtmp-services update check is
off (`ENABLE_SERVICE_UPDATES=OFF`), and the build sets an empty `COMPAT_URL` because upstream
win-capture ignores `ENABLE_COMPAT_UPDATES=OFF`; the request fails inside curl before any DNS
lookup and the bundled list is used.

With the default configuration a launch opens no network connection and no listener. Twitch
traffic starts only after the owner signs in; badge, 7TV and avatar lookups and chat images only
after that; a stream only after a confirmed Go Live.

## Engine contract

`app/src/engine/BroadcastEngine.hpp` and `EngineTypes.hpp` define the boundary between the
workspace and any engine adapter.

- **Versioned.** Contract 1.15. Minor versions only add.
  - 1.1 `registeredTypeIds()`; 1.2 `preservedData()`; 1.3 streaming; 1.4 filters, source
    settings, shared sources and stream scaling; 1.5 `AudioLevels::inputPeakDb`; 1.6 isolated
    auditions (`createAudition`) and the capture counters in `EngineStats`.
  - 1.7 named transitions: list, current, duration, add, remove, rename, settings, properties,
    per-scene overrides, `lastSwitchTransition`, and the `transitionsChanged()` signal.
  - 1.8 browser events: `dispatchBrowserEvent` and `reloadBrowserSource`, on program sources and
    on auditions. Fire and forget: a page that has not finished loading misses the event.
  - 1.9 alert stages: `AlertStage`, `createPrivateAlertStage`, `bindAlertStage`, media cues and
    playback state, and `sourceOnProgram()`.
  - 1.10 `AlertStage::ready()`: both clips of a loaded cue are open and their first frames decoded
    (and, on the program, both layers deactivated since the last alert), so the caller waits for
    readiness, with a time limit, instead of a fixed delay.
  - 1.11 per-source audio: `setSyncOffsetMs` (−950 to 20 000 ms), `setForceMono`, `setBalance`
    (stereo input only), reported in `AudioChannelInfo`; libobs saves them with the collection.
  - 1.12 `sourceTypeChoices(typeId, key)`: the value/label choices a loaded source type offers for
    a list setting, read from the type's own properties. The Tonearm panel builds its preset and
    layout buttons from it, so it follows the installed Tonearm instead of a copy of its lists.
  - 1.13 Studio Mode: a preview scene beside the program (`setPreviewScene`), `transitionToProgram`
    (the preview scene's transition, or a cut), `createStudioPreview` (an editable display of the
    preview scene; the program display turns read-only) and `editSceneUuid` (the scene the editing
    panels follow).
  - 1.14 missing media owners: `MissingAsset::owner`, `sourceUuid` and `filterName` name the
    source, filter or transition that refers to a missing file; `relinkMissingFile` and
    `rescanMissingAssets`. Scans run on the main thread after a graphics-thread fence, so they read
    the settings a deferred source update has already applied (S4-07).
  - 1.15 `holdSavedVisibility`: while automation shows or hides an item for a while, a collection
    save writes the state it will return to, not the temporary one (F-11). Added later in 1.15,
    before any release: `SceneItemInfo::selected` (libobs's own selection flag, which draws the
    outline; cleared when a scene leaves Program or Preview, ENG-1); the
    `programTransitionFinished()` signal (a timed transition has ended, so tallies and "edits are
    live" notes can update, UIC-8); and an optional `onClosed` callback on
    `openSourcePropertiesByUuid`, called when the properties dialog closes (UIB-2).
- **Typed.** Plain value types; the UI never sees `obs_*` pointers. Sources, scenes and items are
  addressed by UUID and item id.
- **Thread rule.** Every method is called on the Qt main thread and every signal is emitted on it.
  libobs callbacks (signals, output events, volmeters, media state) are marshalled to it.
- **Non-blocking.** No method waits on the network or on the render, audio or encoder threads.

### Streaming state machine

`StreamPhase`: Idle → Validating → Connecting → **Live** → (Reconnecting ⇄ Live) → Stopping → Idle,
or → Failed. **Live is set only when libobs reports that the output started**, never when the
button is pressed. Nothing starts a stream except a confirmed user action in the Go Live sheet. A
stream to 127.0.0.1 is labelled **LOCAL TEST**. Stream keys live in the Windows Credential Manager
(`stream/twitch`, `stream/custom`) and are registered with the log redactor while in use. Nothing
in Stage 3 starts or stops a stream: automation has no stream action.

Twitch **Enhanced Broadcasting** is **not offered**; see
[decision D1](DECISIONS.md#d1-twitch-enhanced-broadcasting-one-rendition-not-offered). The Twitch
VOD track uses libobs' multitrack RTMP output (track 2 by default).

### Recording preset

Settings › Output offers the studio preset as one confirmed action: canvas 2560×1440 at 60 fps,
NV12, Rec. 709, limited range; recording NVENC AV1, CQP 18, preset P5, quarter-resolution
multipass, look-ahead off, adaptive quantisation on, Hybrid MP4, tracks 1–3; streaming NVENC H.264
at 6000 kbps scaled to 1920×1080. It refuses, and says why, if the NVENC encoders are missing.

## Creator ecosystem (Stage 3)

### Event bus

`events/EventBus` is the single path from Twitch and Studio events to chat, Activity, alerts, the
overlay and automation. Every event gets a sequence number and is delivered synchronously on the
UI thread, so every consumer sees the same order. The bus itself does not queue; slow consumers
keep their own bounded queues. It remembers the last 1024 event ids as a second duplicate guard
after EventSub's own.

Events carry an origin, **Live** or **Test**. Test events (the Activity and Alerts test buttons,
QA) are shown as TEST, and none of them may cause an outside action: automation answers them in
dry run only and never writes to Twitch, and alerts play them on the program only through an
explicit "play test on stream" with a confirmation. Gifted-sub recipients are published as their
own kind, which never alerts, so a gift bomb plays one alert.

### Chat

- **ChatModel** keeps a bounded history in memory (default 1000 lines, 100–5000) and writes
  nothing to disk. Lines are plain data, never HTML. It trims the oldest lines in steps of 5 %.
  While paused, waiting lines are capped at the same size, oldest dropped and counted.
- **ChatView** paints text, badges and emotes itself; no rich text or HTML is involved anywhere.
  Line layouts are cached per line and dropped when the model trims that line, so the cache never
  outgrows the history.
- **Moderation display:** a deleted message keeps its place as "Message deleted"; timeouts, bans
  and clears mark lines deleted.
- **ChatAssets:** Twitch badges (global and channel), 7TV emotes (global and channel) and chatter
  avatars, all in memory with fixed limits (3000 7TV emotes, 2000 badges, 4 MiB per JSON reply,
  2000 avatar addresses) and cleared on sign-out. Avatars are looked up in batches of up to 100
  ids, one request at a time with 600 ms between them.
- **ImageCache:** HTTPS on port 443 only, hosts `static-cdn.jtvnw.net` and `cdn.7tv.app` only, no
  redirects, 1 MiB and 1024 px per image, first frame of PNG, WebP, GIF or JPEG, at most 6
  requests running and 300 queued, 800 images cached. Nothing is written to disk.
- **Sending and moderation** are deliberate: the first send of a session asks for confirmation,
  moderation always does ("This is sent to Twitch now."), an uncertain send is never retried, and
  test lines, the owner's own lines and the broadcaster cannot be moderated.

### Liquid Glass overlay

`overlay/LiquidGlassOverlay` makes a private copy of the owner's overlay under
`<config>\creator\liquid-glass\` and generates an `index-studio.html` for it.

- **What is copied:** an allowlist of files with per-file size limits, plus up to 24 fonts.
  `twitch-auth.js`, `dev\` and `tools\` are never read or copied, because the first holds a
  token.
- **Page rules:** the page is rewritten so that `<base>`, inline scripts and any script other
  than the allowed ones are refused. A content security policy allows images only from the two
  Twitch and 7TV image hosts and no network connections at all (`connect-src 'none'`).
- **Guard script:** `lgm-studio-guard.js` loads first. It clears the overlay's own Twitch and
  websocket settings, replaces `WebSocket` with a stub that throws, and blocks foreign `message`
  listeners.
- **Delivery:** chat reaches the page as obs-browser `javascript_event` data (event
  `spindle-lgm`), never as script. `lgm-studio-bridge.js` accepts five commands (`message`,
  `delete`, `clearuser`, `clear`, `config`) and drops malformed ones. It caps every field and
  checks image addresses against the same allowlist.
- **Test messages** go only to the private preview, unless "test on program" is turned on for the
  session (never saved).
- **The owner's overlay:** hiding the imported overlay unloads it while hidden and is recorded,
  so it can be restored. Look changes are written to the copy, never to the owner's folder.
- **Change detection:** a SHA-256 over the copied files notices when the source changes.

### Alerts (Enchantments)

- **AlertEngine** takes live events from the bus. Follows alert once per viewer per session
  (5000 remembered); gift bombs alert once.
- **Queue:** at most 50 pending alerts, oldest marked Missed when it overflows; 100 in history;
  bursts of follows merge.
- **Playback:** alerts play in a collection scene named "Studio alerts" with picture, sound and
  caption layers. Nothing plays while that scene is not on the program; an alert waits up to the
  hold time (120 s by default). Each alert has a hard time limit, fails if it has not started in
  3 s, and is cut if it leaves the program for more than 250 ms.
- **Media** is referenced in place, never copied, converted or uploaded. `AlertPack` reads
  container headers only, to map the five kinds and find durations. Previews and alternate mixes
  are never picked automatically.
- **Twitch Alerts:** an imported Twitch Alerts browser source is recognised by host and path. Its
  address is never shown or logged. Switching to Studio alerts hides it (recorded, restorable), so
  the same event never alerts twice.
- **Auditions** (contract 1.9) use a private stage: its own scene, never part of the program, and
  its sound is monitor-only.

### Automation and channel points

- **Actions:** a fixed allowlist — alert, scene, source show/hide, wait, bot reply from a safe
  template, and redemption status. Nothing runs code, a shell, a script or a web request.
- **Saving and modes:** rules and starters are saved disabled. `AutomationEngine` modes are Off,
  Dry run and Armed. It never starts Armed: a saved mode loads as Off or Dry run, and arming needs
  a confirmation in the UI.
- **Guards:** rules do not trigger rules; the bot's own messages are ignored; per-rule and
  per-viewer cooldowns apply. Spindle's commands (`sr`, `request`, `song`, `np`, `queue`,
  `unrequest`, `remove`) are reserved and never answered.
- **Limits:** a queue of 32, at most 3 waiting per rule, and 2000 de-duplication keys.
- **Templates** insert Twitch-supplied values only, cleaned of braces and control characters, as
  one line of at most 500 characters that cannot start a chat command.
- **Failures:** a run fails closed when a check fails. An uncertain write (network error or a
  Twitch 5xx) is reported and never retried.
- **Audit:** an in-memory log of 300 entries, plus `automation-log.jsonl` (append-only, rotated to
  one `.old` above 512 KiB; a torn last line is skipped on load).
- **RewardsService:** only rewards that Twitch lists as manageable by this Client ID can be
  changed, matched by their immutable id. Every change is confirmed in the UI or made by an armed
  rule. The redemption inbox (200) is in memory only.

### Twitch permissions

Read scopes are requested per feature group the owner ticks. The groups that change things on
Twitch — chat sending (`user:write:chat`), moderation (`moderator:manage:chat_messages`,
`moderator:manage:banned_users`) and rewards (`channel:manage:redemptions`) — are off by default
and are added later by signing in again for the extra permission.

An optional bot account signs in separately (`twitch/bot` in the Credential Manager) and only ever
gets `user:write:chat`. It cannot be the broadcaster's own account. The QA self-tests check these
invariants on every run.

### Health and Insights

`app/HealthMonitor` is one collector for the status strip and the Insights page:

- **Engine tick:** UI thread, every 1 s (2 s in low-impact mode). It reads the frame, output and
  session counters that libobs already keeps.
- **Host sample:** one low-priority thread, every 2 s (4 s in low-impact mode). It reads whole-PC
  processor time and memory, network (`GetIfTable2`, no loopback or tunnels), disk activity and
  GPU engine counters (PDH), plus Spindle Studio's own process family. The thread sleeps between
  samples, and its own CPU time is measured and shown.
- **Unavailable is not zero:** nothing is estimated. There is no temperature, VRAM, power or
  total-GPU figure, and a missing reading is shown as unavailable.
- **History:** a ring of 300 samples (10 minutes) in memory. Session summaries are written to
  `insights.json` only when "keep session history" is on, and they never include a server
  address or key. CSV export goes only to a file the owner chooses.

### Transitions

`ObsTransitions` (contract 1.7) keeps named transitions in OBS's own collection keys, so a
collection stays compatible with OBS Studio.

- **Fade and Cut** always exist.
- **Unknown types:** entries of transition types that are not loaded are kept byte for byte.
- **Stingers:** stinger media is referenced in place. Remote stinger addresses are blanked on load
  and refused on update.
- **Ranges:** durations are clamped to 50–20000 ms.

`TransitionReconcile` compares an imported collection with the owner's OBS file (read-only, at
most 64 MiB). Applying its plan needs confirmation, saves a backup first, and stops at the first
failure.

### Creator settings

`core/JsonStore` keeps each creator setting file at `<config>\creator\<name>.json` (`chat`,
`alerts`, `chat-overlay`, `automation`, `insights`).

- **Format:** each file is `{schema, saved_at, data}`, written atomically through `QSaveFile`,
  with the previous good file kept as `.json.bak`.
- **Damaged files** are renamed `.damaged-<time>`, never deleted, and loading falls back to the
  backup.
- **Newer files:** a file from a newer schema is never overwritten (automation opens it read-only
  and Off).
- **Size limit:** 4 MiB per file.

## Real-time paths

- **No routine GPU readback.** The preview is a libobs display; guides are drawn only into it.
  QA screenshots use `PrintWindow`.
- **Meters:** the volmeter callback stores atomics. The Broadcast mixer polls at 30 Hz and the
  Audio console at 20 Hz (both 10 Hz in low-impact mode), each only while visible.
- **Hidden panels stop polling** (meters, Music, docks, Assets, Insights charts); sources and
  outputs keep running. See
  [DECISIONS.md](DECISIONS.md#d4-hidden-panels-stop-polling-sources-keep-running).
- **Bounded, coalesced events** from libobs threads; bounded logs (10 files × 32 MB); debounced,
  atomic collection saves.
- **Every creator model is bounded** (above), and the creator soak checks the bounds under load
  ([Stage 3 closeout](STAGE3_CLOSEOUT.md#creator-soak)).
- **Frame pacing does not depend on the window.** libobs paces its video thread with `Sleep` on a
  1 ms timer. Windows 11 ignores that timer request while none of the process's windows is visible,
  so a minimized or covered studio would sleep in 15.6 ms steps. While a recording or stream is
  starting, running or stopping, the engine opts the process out of that throttling
  (`ObsEngine::updateFramePacing`); with nothing going out, Windows decides again.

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

Deltas are taken over a rolling 10 s window after a 5 s warm-up.

- **Raising:** a cause is raised after two evaluations above its threshold.
- **Recurring lateness only:** late or skipped frames must appear in at least two separate sample
  intervals of the window. One hitch, such as a single slow frame burst while a page opens, is
  not raised.
- **Unknown waits** while render or encode lateness is present but not yet raised, so a real
  render problem is named rather than reported as unknown.
- **Recovery:** a cause recovers after five evaluations below a lower threshold (0.5 %). A cause
  that recovered is not announced again for 60 s. A counter going backwards (an output restarted)
  clears the window.

## Connected services

| Service | Stage 3 shape |
| --- | --- |
| Twitch broker | **In process** (`twitch/TwitchBroker`); no IPC, listener or local server. OAuth device code flow with a **public** Client ID the owner registers: no client secret exists anywhere. Tokens are kept only in the Windows Credential Manager (`twitch/oauth`, and `twitch/bot` for the optional bot), validated at start and hourly, refreshed before expiry, and revoked on sign-out. Helix writes report `uncertain` on a network error or 5xx and are never retried automatically. |
| EventSub | TLS WebSocket to `wss://eventsub.wss.twitch.tv/ws`: message-id de-duplication, an age check, keepalive watchdog, `session_reconnect`, exponential backoff with jitter, a bounded queue with a drop counter, and revocation handling. Stage 3 adds chat notifications, message delete, clear, clear-user, redemption updates and reward add/update/remove. Text fields are capped (500 characters, 120 fragments, 8 badges). |
| 7TV | After sign-in, and only while "7TV emotes" and "Load images" are on (both on by default and switchable on the Chat page, which names 7tv.io): `7tv.io/v3/emote-sets/global` and `7tv.io/v3/users/twitch/<channel id>`. The channel id is public; no token or chat text is sent. |
| Now playing | `music/NowPlayingService` reads Windows media sessions (GSMTC) on its own thread while a page that shows it is visible. Controls are sent only when the user clicks them. |
| Spindle (read) | `music/SpindleQueue` opens Spindle's `requests.db` **read-only** on a worker thread while the Music page is visible. Spindle stays the only writer. |
| Spindle (control) | `music/SpindleControl` speaks the versioned local protocol in [SPINDLE_CONTROL_PROTOCOL.md](SPINDLE_CONTROL_PROTOCOL.md): a named pipe restricted to the user's SID and session, one owner lease, request ids and idempotency keys, and the results `accepted`, `rejected`, `unavailable`, `conflict` (plus `uncertain` on a timeout). Spindle remains the only writer of its database and the only bot. The Spindle side is the opt-in control server on Spindle's `feature/studio-control` branch, not yet merged into Spindle; released Spindle builds do not offer the pipe, so the Music page stays read-only and hides its controls. |
| Tonearm | Built from its own repository by `scripts/build-tonearm.ps1` into `spindle-plugins\` and loaded as a native libobs module only because its name is on the plugin allowlist. The Music page edits a private audition; the live source changes only on *Apply to live*. Online artwork is off by default and asks for consent each time it is switched on. |
| Assets | A local index of files the user adds: content hash, size, type, dimensions or duration, licence note and usage. Files are referenced in place, never moved or uploaded. |

## Collections and data ownership

- State lives in `%APPDATA%\Vatari\Spindle Studio` (or `--config-dir`): `settings.json`,
  `collections\`, `creator\`, `logs\`, `imports\`, `media\` and the asset index. Secrets are never
  stored there.
- `%APPDATA%\obs-studio`, `%ProgramData%\obs-studio-hook`, the OBS Studio install, the owner's
  Liquid Glass folder and alert pack are only ever **read**. QA hashes them before and after.
- **Unsupported data is carried through.** Unknown sources, items, filters, devices and transition
  types are kept as JSON and written back in place on save.
- **Imported web pages are held.** A browser source imported from OBS keeps its remote address in
  `spindle_review_url` and shows `about:blank` until the user chooses *Load this page…*.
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
  module config folder. Page-control levels above 1 can crash the host without OBS Studio's
  frontend, so the level is clamped to 1 (read-only) on create and on every update. Browser
  events (contract 1.8) carry JSON objects of at most 256 KiB, and their names must match
  `^[a-z][a-z0-9-]{0,31}$`; obs-browser re-serialises the payload, so it can only arrive as data.
- **win-capture** is loaded only when its graphics-hook installer is a guaranteed no-op, and never
  when elevated. Spindle Studio does not bypass anti-cheat or protected capture.

### Browser engine switches

obs-browser runs Chromium (CEF 150, Chrome runtime). Left alone, its profile services download
about 100 MB of components into the browser profile on the first launch (Widevine, certificate
revocation lists, Optimization Guide models and others) and contact Google every session (network
time, Optimization Guide, AI-mode eligibility, the Google account list). CEF reads its switches
only from the host process's own command line, and obs-browser has no setting for them, so
`core/ChromiumSwitches` makes sure the command line carries:

```
--disable-background-networking
--disable-component-update
--disable-features=NetworkTimeServiceQuerying,AimServerEligibilityEnabled,AimServerRequestOnStartupEnabled,OptimizationHints,OptimizationTargetPrediction
--gaia-url=http://gaia.localhost:9/
```

The last one points the account list at a port Chromium refuses to use, so that request fails
inside the process, with no DNS lookup and no socket. obs-browser merges its own
`--disable-features` list with this one.

- **Start.** The first thing `main()` does is check its own command line. When a switch is
  missing, it starts the same exe again with the original arguments (quoted again by the rules
  `CommandLineToArgvW` reads them by) plus the missing switches, the same standard handles and
  window state, and an environment variable naming its own process id; then it exits with 0
  before Qt or libobs start. The copy reads and clears that variable, so it never starts a third
  process, and logs how it got its switches. Under a debugger the switches are left missing (the
  debugger would lose the process) and the log says so.
- **Opting out.** `SPINDLE_STUDIO_CHROMIUM_BACKGROUND_NETWORKING=1` keeps Chromium's defaults.
- **Cost.** Browser sources cannot play DRM-protected media (no Widevine). Chromium keeps the
  certificate and safety lists built into this version instead of downloading newer ones. Google
  account features in a browser source are off (obs-browser already turns sign-in off).
  Windows' own proxy auto-detection (`wpad` lookups on the local network) is not affected.
- **Checked by** `s4switches` (state, lists, a launch without the switches) and `s4quiet` (a local
  page for 60 s: no connection to another computer, no component downloaded).

## Safety boundaries in Stage 3

- No stream starts without a confirmed Go Live, and nothing automatic starts or ends one. QA
  streams only to an ffmpeg listener on 127.0.0.1.
- **Nothing reaches Twitch without the owner.** Sending chat, moderating, changing a reward and
  arming automation each need the owner's explicit action. TEST events never write to Twitch.
  Uncertain writes are never retried.
- **No secrets** in settings, creator files, logs, screenshots, Git or overlay addresses. The log
  redacts registered secrets and key-, token- and bearer-shaped values; the diagnostics export
  also strips URL paths, the home folder and the account name.
- **No listeners, no local server and no code execution.** Automation has no shell, script or
  web-request action. The overlay page has no network access, and chat reaches it only as data.
- The only inter-process channel is the Spindle control pipe, which Spindle owns and Spindle
  Studio connects to as a client. It is limited to the user's own account and session.
- **QA isolation:**
  - an isolated `--config-dir`;
  - Spindle's database redirected to a QA path, so the owner's request history is never read;
  - a fixture now-playing track, so the owner's media never shows;
  - Spindle test pipes with their own name prefix;
  - generated media for alerts and stingers.

  The owner's overlay and alert pack are used read-only, only when passed in explicitly, and
  their hashes are checked before and after.
