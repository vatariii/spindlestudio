# Roadmap

Spindle Studio is built in stages. Each stage ends with evidence: a build anyone can reproduce,
scripted QA and a report. Nothing below is implemented unless that stage's report says so:
[Stage 1](TEST_REPORT_STAGE1.md), [Stage 2](TEST_REPORT.md) and [Stage 2 closeout](STAGE2_CLOSEOUT.md),
[Stage 3 closeout](STAGE3_CLOSEOUT.md).

Tonearm, Spindle, Kerlo, Liquid Glass and Enchantments keep their own repositories and releases.
Spindle Studio builds against them, or reads from them, through documented interfaces and never
absorbs their code.

## Stage 1: Native Foundation (done)

- A native C++/Qt workspace on in-process libobs 33.0.3, with a typed engine contract.
- Scenes, sources, transforms, audio and settings that change real engine state.
- Local recording, verified with ffprobe.
- Non-destructive OBS discovery, import of copies, opaque preservation and rollback.

## Stage 2: Complete Broadcasting Studio (done)

The [Stage 2 closeout](STAGE2_CLOSEOUT.md) is the record. Its matrix (R01–R15) gives the status of
every requirement, including what waits on the owner.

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
  - Spindle's request queue, read-only from its database, with the
    [Spindle control protocol](SPINDLE_CONTROL_PROTOCOL.md) specified;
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

## Stage 3: Complete Creator Ecosystem (this stage, in review)

The [Stage 3 closeout](STAGE3_CLOSEOUT.md) is the record. Its matrix (C01–C15) gives the status of
every gate, including what waits on the owner.

- **Event bus:** one typed, ordered path from Twitch and Studio events to chat, Activity, alerts,
  the overlay and automation, with TEST events that can never cause an outside action.
- **Chat:**
  - a bounded, searchable chat with badges, Twitch and 7TV emotes and avatars;
  - deletion and clear handling, and pause with a "new messages" button;
  - deliberate sending and moderation, each confirmed, never retried when uncertain.
- **Liquid Glass:**
  - the owner's own overlay, copied privately and fed by a typed bridge instead of its own
    Twitch connection;
  - a private preview, look settings, test messages kept off the program by default;
  - the imported overlay hidden and restorable.
- **Enchantments alerts:**
  - the five alert kinds mapped from the owner's pack, referenced in place;
  - a private audition stage, playback on the program with picture, sound and caption;
  - a bounded queue with replay, skip, hold and history, and a switch from Twitch Alerts so
    nothing alerts twice.
- **Kerlo:** Insights with the app's and the PC's real readings (CPU, memory, network, disk, GPU
  engines), shown as unavailable when they cannot be measured, and an optional session history.
- **Bot and automation:**
  - rules with typed triggers, conditions and a fixed allowlist of actions, with a dry run, an
    audit log, cooldowns and explicit arming;
  - an optional bot account that can only send chat;
  - Spindle's music commands left to Spindle.
- **Channel points:** rewards and redemptions, where only rewards this app manages can be changed,
  each change confirmed.
- **Transitions:** named transitions and per-scene overrides, and the imported star stinger
  restored with its exact settings.
- **Spindle control:** the Music page drives Spindle's opt-in control server (on Spindle's
  `feature/studio-control` branch) end to end, and stays read-only without it.
- **Diagnostics:** a one-off hitch is no longer reported as an overload; only recurring lateness
  is.

## Stage 4: Optimization, Final QA and Personal Packaging

Stage 4 is not further feature work.

- **Optimisation:** measure, then reduce CPU, memory and start-up cost where the measurements show
  a real gain, with no change in behaviour.
- **Final personal-use QA:**
  - the owner's acceptance sequence on the real setup;
  - accessibility (measured contrast, screen-reader names, full keyboard paths);
  - a final regression pass across Stages 1–3.
- **Local packaging:**
  - a local build the owner can install and roll back, with the corresponding GPL source and
    every bundled library's licence text;
  - leaner upstream configuration without the plugins Spindle Studio never loads, with its own
    full QA run.

Out of scope for Stage 4, and deferred until the owner decides otherwise:

- public releases and code signing;
- the controlled benchmark matrix against OBS Studio on the same machine (required before any
  efficiency claim);
- multi-hour soak tests.

No release happens without the owner's explicit decision.

## Later

These were considered and not built. None is promised.

- Hotkey editing and global hotkeys (Stage 3 shows the fixed shortcuts).
- Music ducking driven by real meters.
- A native Liquid Glass renderer (Stage 3 drives the owner's overlay page instead).
- Interactive experiences driven by EventSub.
- A versioned extension interface for companion apps and third-party plugins. Unknown OBS plugins
  stay preserved, but not loaded, until it exists.
- A visual graph editor for automation.
- Long-term channel analytics beyond the local session history.
- Separate windows for docks.
- A maintained update path for the game-capture compatibility list (disabled today).
- Moving the pinned OBS Studio tag, with a full QA run each time.
