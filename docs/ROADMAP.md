# Roadmap

Spindle Studio is built in stages, and each stage ends with evidence: a build anyone can reproduce,
scripted QA, and a test report. Nothing below is implemented unless the
[test report](TEST_REPORT.md) says so. The stages match what each upcoming-stage page in the app
shows.

Tonearm, Spindle, Kerlo, Liquid Glass and Enchantments keep their own repositories and releases.
Spindle Studio builds against or reads from them through documented interfaces and never absorbs
their code.

## Stage 1: broadcasting foundation (done)

- Native C++/Qt workspace on in-process libobs 33.0.3, typed engine contract.
- Scenes, sources, transforms, audio and settings change real engine state.
- Local recording, verified with ffprobe.
- Non-destructive OBS discovery, import of copies, opaque preservation, rollback.

## Stage 2: broadcasting, connected services, music (this stage, in review)

Done, with the evidence in the test report:

- RTMP streaming with a state machine that shows Live only after the output starts, a confirmed
  Go Live sheet, keys in the Credential Manager, reconnect, and a Twitch VOD track.
- The studio recording preset (1440p60 NVENC AV1 CQP 18, Hybrid MP4, tracks 1–3).
- Browser sources (obs-browser, read-only page control), media with alpha, all transitions
  including stinger.
- dBFS meters with peak hold and clip latch; filter chains (noise suppression, gate/expander, EQ,
  compressor, limiter, gain); six named tracks.
- Twitch device sign-in, EventSub and Activity (in process, no IPC).
- Music workspace: now playing, Spindle queue (read-only), Tonearm as a native source.
- Assets workspace; sanitised diagnostics export; process-family metrics.
- Premium redesign: new palette and type scale, grouped Settings.
- Migration: imported web pages held for review; nested scenes, groups and unknown filters in the
  round trip.

Still open in Stage 2 and waiting on the owner (see the test report):

- A Twitch Client ID registered by the owner, then sign-in, EventSub and a stream key fetched for
  real.
- A deliberate, owner-approved test broadcast to Twitch.
- Importing a copy of the real OBS collections after the owner has reviewed the discovery report.

Not possible in Stage 2:

- **Twitch Enhanced Broadcasting** needs OBS Studio's frontend and an interface Spindle Studio
  cannot use without it. Revisit if Twitch documents a public interface for it.

## Stage 3: on-stream experience

- **Chat:** read-only chat in the workspace (Activity already receives chat messages once the
  user grants chat reading), then on-stream chat rendered by Liquid Glass Messages, and
  moderation with confirmation.
- **Alerts:** EventSub-driven alerts with Enchantments visual packs, a bounded queue with replay
  and skip, and asset packs with licence tags.
- **Music:** ducking driven by real meters; Tonearm settings from the Music page.
- A native overlay renderer for alerts and chat, so first-party overlays need no browser source.
- Hotkey editing (Stage 2 shows the fixed shortcuts).

## Stage 4: automation and insights

- **Automation Studio and Kerlo Bot:** typed events in, reviewed actions out, with channel-point
  rules mapped to scene and source actions, a dry run, and an audit log for every rule. No
  arbitrary shell actions by default, and explicit consent for destructive or broadcast-affecting
  actions.
- **Insights:** a local history of stream health and channel metrics, using the Twitch API only
  after the user authorises it. No telemetry upload.
- **Plugin API:** a stable, versioned interface for third-party extensions. Unknown OBS plugins
  stay preserved, not loaded, until then.
- Soak tests and the controlled benchmark matrix against OBS Studio.

## Cross-cutting work

- **Accessibility:** measured contrast, screen-reader names on every control, full keyboard
  paths.
- **Benchmarks:** the controlled recipe in the test report, run against OBS Studio on the same
  machine before any efficiency claim.
- **Upstream updates:** move the pinned OBS Studio tag deliberately, re-running the full QA each
  time.
- **Releases:** signed installers with the corresponding GPL source and every bundled library's
  licence text. No release happens without the owner's explicit decision.
- **Lean packaging:** configure upstream without the plugins Spindle Studio never loads, so they
  are neither built nor shipped. This changes libobs' compiled-in module list, so it needs its own
  full QA run.
