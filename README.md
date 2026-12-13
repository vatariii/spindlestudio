# Spindle Studio

A local-first, native Windows broadcaster built on **libobs** (the engine of OBS Studio), with its own
C++/Qt 6 workspace. This repository is **Stage 1: the broadcasting foundation**. It is a working
local recorder and scene editor, not a production broadcaster yet.

> Spindle Studio is not affiliated with or endorsed by the OBS Project, Twitch or Apple.
> It is free software under GPL-2.0-or-later; see [LICENSES/](LICENSES/).

![Broadcast workspace](docs/screenshots/broadcast-100.png)

## What works in Stage 1

- Native program preview (libobs display) with Fit / 50 / 100 / 200 % zoom and safe-area guides
  drawn only in the preview, never in the output.
- Scenes: create, rename, duplicate, reorder, switch, delete (with confirmation).
- Sources: colour, image, slideshow, media, text, display / window / game capture, video and audio
  devices, application audio. Visibility, lock, order, transform, crop and properties change real
  engine state.
- Audio: live peak meters, mute, volume, monitoring with a feedback-loop guard, per-source track
  routing and a track plan (Live mix, VOD-safe, Mic, Game, Music, Alerts).
- Local recording (Hybrid MP4 by default, hardware encoder first), with pending, active and error
  states, and a real performance strip (fps, render time, lagged and skipped frames, CPU, memory, disk).
- Settings: base and output resolution, FPS, colour format, space and range, recording folder,
  format, encoder and explicit encoder options; global audio and monitoring devices on the Audio
  page. Nothing is changed silently.
- Onboarding creates an isolated test profile and test scenes. It never touches OBS Studio.
- OBS Studio migration: read-only discovery report, then import of copies with manifest, opaque
  preservation of unsupported data, and rollback.

Not in Stage 1: streaming / Go Live (shown as unavailable), Twitch, chat, alerts, music, automation,
assets and insights. These pages are labelled as planned and show no fake data.
Status per feature: [docs/TEST_REPORT.md](docs/TEST_REPORT.md).

## Build and run

```powershell
git clone --recurse-submodules --shallow-submodules https://github.com/vatariii/spindlestudio.git
cd spindlestudio
powershell -File scripts/build.ps1
cd build\x64\rundir\RelWithDebInfo\bin\64bit
.\spindle-studio.exe --config-dir "$env:TEMP\spindle-try"
```

Requirements, the unmodified upstream build and troubleshooting: [docs/BUILD.md](docs/BUILD.md).
Scripted QA: `powershell -File scripts/run-qa.ps1 -Scales "1.25,1.5"`.

## Documents

| Document | Contents |
| --- | --- |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Engine contract, threading, data ownership, safety boundaries |
| [docs/BUILD.md](docs/BUILD.md) | Toolchain, pinned upstream, build and run commands |
| [docs/MIGRATION.md](docs/MIGRATION.md) | OBS Studio discovery, import, preservation and rollback |
| [docs/TEST_REPORT.md](docs/TEST_REPORT.md) | Feature status, QA evidence, measurements, risks |
| [docs/ROADMAP.md](docs/ROADMAP.md) | Next stages and service boundaries |
| [CHANGES.md](CHANGES.md) | Change summary for this stage |
| [LICENSES/](LICENSES/) | GPL-2.0 text and third-party attributions |
