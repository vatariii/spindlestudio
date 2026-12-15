# Roadmap

Spindle Studio is built in stages. Each stage ends with evidence: a build anyone can reproduce,
scripted QA and a test report. Nothing below is implemented unless the
[test report](TEST_REPORT.md) says so. The stage names match the upcoming-stage pages in the app.

Tonearm, Spindle, Kerlo, Liquid Glass and Enchantments keep their own repositories and releases.
Spindle Studio builds against them, or reads from them, through documented interfaces and never
absorbs their code.

## Stage 1: Native Foundation (done)

- A native C++/Qt workspace on in-process libobs 33.0.3, with a typed engine contract.
- Scenes, sources, transforms, audio and settings that change real engine state.
- Local recording, verified with ffprobe.
- Non-destructive OBS discovery, import of copies, opaque preservation and rollback.

## Stage 2: Complete Broadcasting Studio (this stage, in review)

The [Stage 2 closeout](STAGE2_CLOSEOUT.md) and the [test report](TEST_REPORT.md) are the record.
The closeout matrix (R01–R15) gives the status of every requirement, including what waits on the
owner.

- **Broadcast workspace:**
  - a header with the scene and live/record state;
  - an aspect-correct preview;
  - Scenes and Sources on the left;
  - a collapsible inspector, an adjustable mixer and a real transition selector;
  - Now playing and Activity docks;
  - collapse/restore, saved layout, reset, and "Broadcast focused" and "Compact" presets.
- **Audio console:**
  - stereo dBFS meters with peak hold and clip latch;
  - gain faders in dB;
  - mute, monitoring, filters and track routing;
  - a selected-channel inspector with its filter chain;
  - a 1–6 track matrix that names the live, VOD and recording tracks.
- **Streaming and recording:**
  - RTMP with an honest state machine and a confirmed Go Live sheet;
  - keys in Windows Credential Manager, reconnect and a Twitch VOD track;
  - the 1440p60 NVENC AV1 studio recording preset.
- **Music:**
  - artwork-led now playing;
  - Spindle's request queue: read-only from its database today, with full control through the
    [Spindle control protocol](SPINDLE_CONTROL_PROTOCOL.md) once Spindle serves it;
  - Tonearm as a native source with all ten presets and four layouts, an isolated audition and
    explicit apply.
- **Twitch:**
  - device sign-in, EventSub and Activity;
  - never shown as connected before sign-in succeeds.
- **Diagnostics:** overload diagnostics that name the cause (rendering, encoding, network, disk or
  capture), or say it is unknown.
- **Settings and Assets** in the same design system.

Twitch Enhanced Broadcasting is not available: Twitch has not published a way for independent
apps to use it. Spindle Studio sends one video quality. See [decision record D1](DECISIONS.md#d1-twitch-enhanced-broadcasting-one-rendition-not-offered).

## Stage 3: Complete Creator Ecosystem

Core creator automation belongs here. Moving any of it to Stage 4 needs the owner's agreement.

- **Liquid Glass:** on-stream chat and overlays rendered natively, with no browser source needed
  for first-party overlays.
- **Enchantments:** alert and visual packs, with licence tags and a bounded alert queue with
  replay and skip.
- **Kerlo Bot:**
  - chat commands and moderation with explicit confirmation;
  - channel points;
  - Kerlo diagnostics.
- **Automation Studio:**
  - typed events in, reviewed actions out;
  - channel-point rules mapped to scene and source actions;
  - a dry run and an audit log for every rule;
  - no arbitrary shell actions by default;
  - explicit consent for destructive or broadcast-affecting actions.
- **Interactive experiences** driven by EventSub.
- **Activity and creator analytics:**
  - a local history of stream health and channel metrics;
  - the Twitch API is used only after the user authorises it;
  - no telemetry upload.
- **Extensible integrations:** a versioned interface for companion apps and third-party
  extensions. Unknown OBS plugins stay preserved, but are not loaded, until that interface exists.
- **Music:** ducking driven by real meters.
- **Hotkeys:** editing (Stage 2 shows the fixed shortcuts).

## Stage 4: Optimization, Perfection & Release

- **Performance:**
  - soak tests;
  - the controlled benchmark matrix against OBS Studio on the same machine, run before any
    efficiency claim.
- **Accessibility:** measured contrast, screen-reader names on every control and full keyboard paths.
- **Lean packaging:**
  - configure upstream without the plugins Spindle Studio never loads;
  - this changes libobs' compiled-in module list, so it needs its own full QA run.
- **Capture compatibility updates:** a maintained, reviewed update path for the game-capture
  compatibility list. It is disabled today; see the maintenance strategy in the test report.
- **Upstream updates:** move the pinned OBS Studio tag deliberately, and re-run the full QA each
  time.
- **Releases:**
  - signed installers with the corresponding GPL source and every bundled library's licence text;
  - no release happens without the owner's explicit decision.
