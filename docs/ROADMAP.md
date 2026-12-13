# Roadmap

Spindle Studio is built in stages, and each stage ends with evidence: a build anyone can reproduce,
scripted QA, and a test report. Nothing below is implemented unless the
[test report](TEST_REPORT.md) says so. The stages match what each Planned page in the app shows.

Tonearm, Spindle, Kerlo, Liquid Glass and Enchantments keep their own repositories and releases.
Spindle Studio talks to them through versioned local interfaces and never absorbs their code.

## Stage 1: broadcasting foundation (this release)

- Native C++/Qt workspace on in-process libobs 33.0.3, typed engine contract.
- Scenes, sources, transforms, audio and settings change real engine state.
- Local recording, verified with ffprobe.
- Non-destructive OBS discovery, import of copies, opaque preservation, rollback.

## Stage 2: Go Live and connected services

**Streaming**

- An RTMP(S) streaming output that starts only after a confirmation sheet showing the destination,
  encoder, bitrate and tracks.
- A test-stream mode using Twitch's bandwidth test, so nothing is public.
- Twitch Enhanced Broadcasting, only after its own review: it lets the platform choose encoder
  settings, which conflicts with "never change codec or bitrate silently" unless the user is shown
  and accepts the plan.
- Encoder overload detection that names the cause (GPU contention, encoder busy, disk), plus a
  moving benchmark pattern so repeated frames are visible.
- The AV1 / CQP 18 / Hybrid MP4 recording profile and multi-track recording (live, VOD, music,
  local).

**Twitch broker (separate process)**

- OAuth device code or PKCE. No embedded client secret.
- Tokens only in Windows Credential Manager: never in settings, SQLite, logs, screenshots or Git.
- EventSub over WebSocket, translated into typed events.
- Authenticated, loopback-only IPC with origin checks, and no wildcard `postMessage`.

**Platform**

- A typed event bus shared by the engine, the broker and integrations. Bounded queues, and nothing
  on the render or audio threads.
- A SQLite history (stream sessions, health samples, events) that stores no secrets.
- **Assets:** a local library with content hashes, licence notes, usage tracking and relinking of
  missing files.
- **Chat (first part):** read-only Twitch chat in the workspace. Text only, and chat content is
  never executed as HTML or script.
- A microphone filter chain (noise suppression, gate, compressor, limiter) with presets.

## Stage 3: on-stream experience

- **Chat:** an on-stream chat rendered by Liquid Glass Messages, and moderation with confirmation.
- **Alerts:** EventSub-driven alerts with Enchantments visual packs, a bounded queue with replay
  and skip, and asset packs with licence tags.
- **Music:** now-playing and routing through Tonearm over an authenticated local channel, a
  dedicated music track kept out of the VOD by default, and ducking driven by real meters. No
  bundled or downloaded copyrighted music.
- A native overlay renderer for alerts and chat, so no browser source is needed for first-party
  overlays.

## Stage 4: automation and insights

- **Automation Studio and Kerlo Bot:** typed events in, reviewed actions out, with channel-point
  rules mapped to scene and source actions, a dry run, and an audit log for every rule. No
  arbitrary shell actions by default, and explicit consent for destructive or broadcast-affecting
  actions.
- **Insights:** a local history of stream health and channel metrics, using the Twitch API only
  after the user authorises it. No telemetry upload.
- **Plugin API:** a stable, versioned C ABI or out-of-process interface for third-party
  extensions. Unknown OBS plugins stay preserved, not loaded, until then.

## Cross-cutting work

- **Accessibility:** measured contrast, screen-reader names on every control, and full keyboard
  paths.
- **Benchmarks:** the controlled recipe in the test report, run against OBS Studio on the same
  machine before any efficiency claim.
- **Upstream updates:** move the pinned OBS Studio tag deliberately, re-running the full QA each
  time.
- **Releases:** signed installers with the corresponding GPL source and every bundled library's
  licence text, collected automatically. No release happens without the owner's explicit decision.
- **Lean packaging:** configure upstream without the plugins Spindle Studio never loads
  (`obs-browser` and CEF, `obs-websocket`, `obs-webrtc`, scripting, `decklink`, `aja`, …), so
  they are neither built nor shipped. This changes libobs' compiled-in module list, so it needs its
  own full QA run.
