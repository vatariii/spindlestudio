# Changes

## 0.4.0: Stage 4 audit corrections and workstation (`develop`, in review)

Every audit finding with its decision, fix, test and remaining risk:
[docs/STAGE4_FINDINGS.md](docs/STAGE4_FINDINGS.md). Gates, the soak, the comparison with OBS
Studio and owner steps: [docs/STAGE4_CLOSEOUT.md](docs/STAGE4_CLOSEOUT.md).

- **Audit corrections (F-01 to F-28).** Among them:
  - the log no longer locks, allocates or flushes on libobs's threads: a fixed ring drained by a
    low-priority writer, which counts what it has to drop;
  - closing the window while live finishes the outputs without freezing the UI, and no libobs
    callback can deadlock against the main thread;
  - diagnostics and the log strip URL credentials and secret-named values;
  - the Spindle control pipe is opened at identification level, checks the server's user and
    session first, and stops retrying when refused; handshake timeout, lease conflicts and the
    64 KiB frame limit are enforced;
  - overlay messages survive a page reload, and avatars no longer hold up deletes;
  - alerts wait until their media is decoded instead of a fixed delay, start on the graphics
    thread, and never fall back to changing faders;
  - Twitch requests respect rate limits, at most four EventSub subscriptions are in flight, and
    replies are capped at 4 MB;
  - temporary visibility changes from automation overlap correctly and are never saved;
  - cooldowns are spent only when a run is accepted; rewards back off and read the whole
    backlog;
  - recording refuses a full drive; GPU counters run only while Insights is visible;
  - slow file and media work moved off the UI thread; the chat list no longer lays out its
    whole history when one line changes (S4-22).
- **Browser sources make no background requests** (S4-23). The app starts itself with the
  Chromium switches that turn off the browser engine's component downloads and its calls to
  Google; see [ARCHITECTURE.md](docs/ARCHITECTURE.md#browser-engine-switches).
- **Audio buffering floor** (S4-04): 64 ms by default (Settings › Audio), so libobs never runs
  with no audio buffering, where an alert could slip by one audio frame.
- **Workstation:**
  - Studio Mode: a preview scene beside the program, Transition and Cut, staged nested scenes
    (engine contract 1.13);
  - global hotkeys, off until turned on, for actions on this computer only (never to go live, arm
    automation or act on Twitch), with conflict detection;
  - the Scenes page as a stage manager with scene cards, and relinking of missing media for
    sources, filters and transitions (contract 1.14);
  - Chat quick actions (Reply, Delete, Time out, More) with keyboard equivalents and a
    confirmation for moderation; a pointer hold that keeps the line under the pointer in place;
  - the Automation Flow editor beside the List view, editing the same rule, with undo, a dry-run
    trace and an unsaved-changes guard;
  - the Activity page: filters, search, event details, replay as a local TEST alert, and
    "Show in Chat";
  - per-source audio sync offset, mono and balance (contract 1.11);
  - layouts that fit from 1100×680 to 1440p at 100 %, 125 % and 150 % scale; previews and
    auditions clipped inside scroll areas.
- **Full source review.** Fourteen read-only reviewers covered all 272 source files, and two
  more reviewed the fixes. Their items are in the register: engine selection after a scene change,
  plain-text labels, hotkeys held during the quit question, a Twitch sign-in during a token
  renewal, alert file checks with a deadline, and back-off when Spindle has no lease to give.
- **Behaviour change: global hotkeys.** Studio now refuses Ctrl or Ctrl+Shift with an arrow,
  Home, End, Page Up, Page Down, Insert, Delete or Backspace as a global hotkey, because text
  fields everywhere use those keys to move and select by word. An existing binding on one of them
  stays in the settings but is not registered; Settings › Hotkeys says why, and it can be set
  again on another key.
- **Version.** 0.4.0 from a single source in CMake, also in the manifest and the file resources.
- **QA.** `scripts/run-qa-stage4.ps1` (the Stage 4 steps, alert stress, layout matrix),
  `run-qa-soak4.ps1` (the on-air soak), `run-qa-bench4.ps1` (the comparison with a self-built stock
  OBS Studio), `tests/tools/gpuload`, and the licence inventory check
  (`tests/tools/inventory/license_inventory.py`).

Not a release: no installer, tag or binary is published.

## 0.3.0: Stage 3 creator ecosystem (`develop`, in review)

Gate-by-gate status, test evidence and owner steps: [docs/STAGE3_CLOSEOUT.md](docs/STAGE3_CLOSEOUT.md).
Design: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md#creator-ecosystem-stage-3).

- **Event bus** (`app/src/events`). One typed, ordered path from Twitch and Studio events to every
  creator feature. TEST events are marked and can never cause an outside action.
- **Chat** (`app/src/chat`, `ui/chat`):
  - a bounded history with badges, Twitch and 7TV emotes and avatars;
  - images only from two allowlisted hosts, held in memory only;
  - deletion and clear handling;
  - confirmed sending and moderation, never retried when uncertain.
- **Liquid Glass** (`app/src/overlay`). The owner's overlay runs from a private copy, fed through
  a typed bridge. Its token file is never read, and its page has no network access. The imported
  overlay can be hidden and restored.
- **Alerts** (`app/src/alerts`, `ui/alerts`):
  - pack mapping that reads file headers only;
  - a private audition stage (engine contract 1.9) and program playback with hold, time limits,
    replay and skip;
  - a bounded queue and history;
  - a switch from Twitch Alerts.
- **Automation and channel points** (`app/src/automation`, `ui/automation`):
  - rules with an allowlist of actions, dry run, arming, cooldowns, de-duplication and an audit
    log;
  - an optional chat-only bot account;
  - reward and redemption management limited to rewards this app manages.
- **Insights** (`app/src/app/HealthMonitor`, `core/HostStats`, `ui/insights`). One collector for
  the status strip and the Insights page: real app and PC readings, unavailable when not
  measurable, and an optional session history.
- **Transitions** (engine contract 1.7). Named transitions and per-scene overrides, kept in OBS's
  own collection keys; star stinger reconciliation from the owner's OBS file. Browser events and
  reload (contract 1.8) for overlay auditions.
- **Spindle control** runs end to end against Spindle's opt-in control server, on Spindle's
  `feature/studio-control` branch. Without it, the Music page hides its controls.
- **Creator settings** (`core/JsonStore`) are versioned and atomic, with a backup and damaged-file
  recovery.
- **Diagnostics.** A one-off render or encode hitch is no longer raised as an overload; only
  lateness that recurs is.
- **Collection saves.** A save that would change only the save time no longer writes the file
  or rotates its `.bak`, so an idle launch writes nothing.
- **Fixes from visual review:**
  - encoder display names on Settings › Output;
  - access-key underlines that follow the Windows setting;
  - the −60 dB meter label no longer clipped;
  - disabled styles for every button variant;
  - honest hotkey text;
  - the last "upcoming stage" placeholders removed.
- **QA.** New Stage 3 steps: `star-migration`, `star-persist`, `chat`, `overlay`, `alerts`,
  `alertsync`, `automation`, `insights`, `spindle-e2e` and `creator-soak`
  (`scripts/run-qa-stage3.ps1`).

Not a release: no installer, tag or binary is published.

## 0.2.0: Stage 2 broadcasting, connected services and music (`develop`, in review)

### Final refinement (2026-12-15)

Gate-by-gate status: [docs/STAGE2_CLOSEOUT.md](docs/STAGE2_CLOSEOUT.md).

- **Workspace.** A redesigned native interface on one set of design tokens: Broadcast with a
  scene-and-state header, record and live controls that show their state, duration and stop, a
  collapsible inspector, the mixer, a real transition selector, Now playing and Activity docks and
  layout presets; a full Audio console (stereo dBFS meters with peak hold and clip latch, faders,
  monitoring, filters, routing, inspector, track matrix 1–6); Settings with a left navigation, an
  explanation panel and applied, pending, locked and restart-needed states; Assets and Activity in
  the same style.
- **Music.** A Tonearm studio with Tonearm's 10 presets and 4 layouts in an isolated preview
  (engine contract 1.6, `createAudition`); the live overlay changes only on *Apply to live*. The
  online animated-artwork lookup asks for consent each time it is switched on. A compact Now
  playing dock on Broadcast shares one media-session reader with the Music page.
- **Spindle control.** A versioned local protocol ([docs/SPINDLE_CONTROL_PROTOCOL.md](docs/SPINDLE_CONTROL_PROTOCOL.md))
  with a client in Spindle Studio and a fake owner for QA. Released Spindle builds do not offer it,
  so the queue stays read-only; the Spindle side is a proposal awaiting the owner's approval.
- **Overload diagnostics.** `OverloadAnalyzer` names render, encode, network, reconnect, disk,
  disk-space, capture and unknown causes with evidence and a suggested fix, with warm-up,
  hysteresis and cooldown. Advice only. `EngineStats` gains capture counters.
- **Twitch.** Sign-in state machine tested against a loopback mock; test endpoints use a separate
  credential slot. Owner checklist: [docs/TWITCH_SETUP.md](docs/TWITCH_SETUP.md).
- **Enhanced Broadcasting** decision record and the capture-compatibility maintenance strategy:
  [docs/DECISIONS.md](docs/DECISIONS.md).
- **Roadmap.** Stages renamed; creator automation and analytics are Stage 3.
- **Privacy on screen.** Paths in the transport and the *Recording saved* notice show the home
  folder as `~`. QA screenshots use invented now-playing and request data.
- **QA.** New focused steps: `workspace`, `meters`, `tonearm`, `spindle-control`, `pages`,
  `overload`, `twitch-auth`, `stream-record`; `-Scale` for display scaling.

Not a release: no installer, tag or binary is published. Test status for every item, and what is
still blocked, is in [docs/TEST_REPORT.md](docs/TEST_REPORT.md).

### Streaming and recording (`app/src/engine`)

- Engine contract 1.4. Streaming to RTMP/RTMPS with a state machine (idle, validating, connecting,
  live, reconnecting, stopping, failed). The transport shows *Live* only after the output reports
  it has started.
- A Go Live sheet confirms every stream. The key is never shown there and is stored only in the
  Windows Credential Manager. A local test mode streams to a listener on this computer only.
- Automatic reconnect with a set number of retries; a Twitch VOD track; NVENC H.264 for streaming.
- The studio recording preset: 1440p60 NV12 Rec. 709 limited, NVENC AV1 CQP 18, P5, quarter-resolution
  multipass, look-ahead off, AQ on, Hybrid MP4, tracks 1–3.
- Filter chains: noise suppression (RNNoise), gate/expander, EQ, compressor, limiter, gain.
- Transitions: cut, fade, swipe, slide, fade to colour, luma wipe and stinger.
- obs-browser and rtmp-services join the module allowlist. A separate, allow-listed
  `spindle-plugins` folder loads Tonearm when it is built.
- Twitch Enhanced Broadcasting is not offered: it depends on OBS Studio's frontend. The app says
  so instead of pretending.

### Connected services

- **Twitch** (`app/src/twitch`): device-flow sign-in with a public Client ID and no client secret;
  tokens only in the Credential Manager, validated at start and hourly, refreshed before expiry.
  EventSub over WebSocket with de-duplication, a bounded queue, a message-age limit and backoff
  with jitter. An Activity page shows follows, subs, cheers, raids, chat and redemptions. It all
  runs in process; no port is opened.
- **Music** (`app/src/music`): now playing from Windows media sessions, the Spindle request queue
  read-only, and Tonearm as a native source. The page reads nothing while it is hidden.
- **Assets** (`app/src/assets`): a library of local media with metadata read in the background.
- **Diagnostics:** an export chosen by the user, with secrets, the user folder and URL paths and
  queries removed.

### Security (`app/src/core`)

- `SecretStore` on the Windows Credential Manager; secrets never reach settings files, SQLite,
  logs or screenshots.
- Log redaction of registered secrets and anything shaped like a stream key or token.
- Process-family metrics (the app plus its browser helpers).

### Workspace (`app/src/ui`)

- New palette and type scale, a broadcast control centre with a transport bar, and grouped
  Settings (General, Stream, Output, Audio, Video, Transitions, Hotkeys, Connections, Advanced with
  diagnostics, About).
- Audio page with dBFS meters, peak hold, clip latch and filter editing.
- Music and Assets are full workspaces. Chat, Alerts, Automation and Insights are labelled as
  upcoming stages.
- The transport shows recording paths relative to the home folder.

### Migration (`app/src/migration`)

- Imported web pages are held: the remote URL is set aside and the source shows a blank page
  until the user allows it in the Inspector.
- The round-trip fixture now has a nested scene, a group, and an unknown filter inside a group.

### Quality

- `scripts/run-qa-stage2.ps1`: streaming only to a local ffmpeg RTMP listener, recordings and
  stream captures checked with ffprobe and per-track test tones, a Go Live sheet check that always
  cancels, Twitch, music, assets and migration steps, 1440p captures, and a restart run. `-Only`
  runs a focused subset.
- `scripts/build-tonearm.ps1` builds Tonearm from its own checkout without changing it.
- Bugs found by QA and fixed:
  - The end-stream control's icon was invisible on its red fill.
  - The transport showed the full user folder in the recording path.
  - Assets: the header showed the index path, the empty-state text was clipped, the Details panel
    overflowed, and icons on primary buttons were invisible.
  - The Go Live sheet spread spare height between its rows.
  - The audio QA step measured a scene with no tone source.
  - Two self-test expectations were wrong (an RFC 6455 handshake value, and the error code for
    an absent named pipe); the code under test was correct.
  - Every launch opened an HTTPS connection to obsproject.com: upstream win-capture ignores
    `ENABLE_COMPAT_UPDATES=OFF` and fetches its compatibility list anyway. `scripts/build.ps1`
    now also configures an empty `COMPAT_URL`, so the request fails before any DNS lookup and the
    list bundled with the app is used. Found by the launch check; a launch now opens no
    connection and no listening socket.

## After 0.1.0: build and repository fixes

### Build

- **Fixed: a fresh clone did not produce a working app.** The Stage 1 build had worked only because
  a full upstream build had already filled the output folder. Building from a fresh clone showed
  three gaps:
  - The `spindle-studio` target built no plugins, helper programs or renderer.
  - It copied no third-party runtime libraries (Qt, FFmpeg, x264, …), so the exe could not start
    (`0xC0000135`).
  - libobs 33 stops loading plugins at the first one missing from its compiled-in list, so a run
    folder with only the allowlisted plugins loaded nothing.

  The target now mirrors upstream's own app target: it builds every enabled module and helper,
  and bundles their libraries. The engine's allowlist still decides what is loaded.
- **Fixed:** in `--qa` mode, an engine start failure opened a dialog, which left unattended runs
  hanging. It now logs the error and exits with code 2.
- `scripts/build.ps1` builds in parallel.
- Verified from a pristine fresh clone of `develop`: clean build, full QA suite 12/12, and a
  1080p60 recording checked with ffprobe. Details are in `docs/TEST_REPORT.md`.

### Repository

- `develop` branch for ongoing work; `main` is kept for approved stable releases.
- Root `LICENSE` (GPL-2.0 text) and `NOTICE` (copyright, OBS Studio attribution, trademark note).
  The headers of files adapted from OBS Studio now credit the upstream code.
- `docs/DEPENDENCIES.md`: pinned upstream commit, package versions and SHA-256 checksums, and
  toolchain versions.
- `docs/BUILD.md`: exact toolchain install commands, branch choice and pin verification.
- `CONTRIBUTING.md`: branch and review rules, licence headers, and what must never be committed.
- A comprehensive `.gitignore` covering credentials, personal configurations, build output,
  binaries and recordings.

## 0.1.0: Stage 1 broadcasting foundation (2026-12-12)

This is the first local checkpoint. It is not a release: no installer, tag or binary is published.

### Build

- New repository. OBS Studio 33.0.3 (`f2aa9ce`) is a pinned, unmodified submodule.
- An unmodified upstream build was proven first (`scripts/build.ps1 -UpstreamOnly`, portable smoke
  run).
- Spindle Studio builds inside the upstream CMake project through a project include
  (`cmake/spindle-inject.cmake`), with no patch to upstream files.
- `scripts/build.ps1` handles configure and build. `scripts/run-qa.ps1` runs the scripted QA
  against a copy of the synthetic fixture.
- The executable has its own name, icon, version resource and DPI-aware manifest.

### Engine (`app/src/engine`)

- A typed, versioned engine contract (`BroadcastEngine`, `EngineTypes`, contract 1.2). The UI
  never touches libobs directly.
- `ObsEngine` runs libobs in process:
  - A module allowlist. `win-capture` is loaded only when the game-capture hook is safe to use.
  - Scenes, sources, items, transforms, crop, visibility, lock and order.
  - Audio channels, recording, video reset with validation, and performance statistics.
- Real-time paths are protected:
  - Meters use libobs volmeter callbacks with lock-free hand-off to the UI.
  - Preview drawing happens on the graphics thread.
  - There is no GPU readback.
- Scene collections:
  - Load and save with retries.
  - Unsupported sources, items, filters and devices are carried through as opaque JSON.
  - Clearing waits for libobs' destroy queue and refuses to load or save if anything leaks.

### Workspace (`app/src/ui`)

- Dark charcoal and midnight theme with pearlescent accents, original icons and system fonts.
- Pages: Broadcast, Scenes, Audio and Settings. Music, Chat, Alerts, Automation, Assets and
  Insights are clearly labelled as planned.
- Collapsible sidebar, inspector, saved workspace, and a performance strip that shows only real
  values.
- The record control has starting, active, stopping and failed states. Go Live is unavailable and
  labelled Stage 2.
- Preview with Fit and zoom, and safe-area guides that are drawn only in the preview.
- Scene and source editing with confirmations. Properties use the upstream properties view.
- Audio mixer with meters, mute, volume, track routing and a monitoring feedback guard.
- Settings with validated video, output and recording options. No codec, bitrate or colour change
  is made silently.
- Onboarding creates an isolated test profile with generated test media.

### Migration (`app/src/migration`)

- A read-only discovery report of an OBS configuration folder. It reads allow-listed keys only, so
  stream keys, tokens and passwords are never read.
- Imports work on copies: a manifest, a hash, a backup and history. Imports are never run on
  launch.
- Missing files, devices and plugins are reported, and rollback is available.

### Quality

- Scripted QA (`--qa`) covers: preview, scene CRUD and switching, transforms, audio, settings,
  recording, the error path, migration round-trips, performance, restart persistence and
  125 / 150 % scale.
- Bugs found by QA and fixed are listed in [docs/TEST_REPORT.md](docs/TEST_REPORT.md). The most
  important was data loss when switching scene collections.

### Documentation

[README.md](README.md), [ARCHITECTURE](docs/ARCHITECTURE.md), [BUILD](docs/BUILD.md),
[MIGRATION](docs/MIGRATION.md), [TEST_REPORT](docs/TEST_REPORT.md), [ROADMAP](docs/ROADMAP.md),
[LICENSES](LICENSES/), screenshots and evidence.
