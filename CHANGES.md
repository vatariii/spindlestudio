# Changes

## Unreleased (`develop`)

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
