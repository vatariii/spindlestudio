# Spindle Studio

A local-first, native Windows broadcaster built on **libobs** (the engine of OBS Studio), with its own
C++/Qt 6 workspace. This branch carries **Stage 2: broadcasting, connected services and music**. It
is in review. It is not a production replacement for OBS Studio yet.

> Spindle Studio is not affiliated with or endorsed by the OBS Project, Twitch or Apple.
> It is free software under GPL-2.0-or-later ([LICENSE](LICENSE)), built on OBS Studio
> ([NOTICE](NOTICE)).

![Broadcast workspace](docs/screenshots/stage2-final/ws-broadcast.png)

## What works today

Each item's test status, and what is still blocked: [docs/STAGE2_CLOSEOUT.md](docs/STAGE2_CLOSEOUT.md)
(the R01–R15 closeout) and [docs/TEST_REPORT.md](docs/TEST_REPORT.md).

**Broadcasting**

- Native program preview with zoom and safe-area guides drawn only in the preview.
- Scenes, sources, transforms, visibility, lock and order change real engine state.
- Streaming to any RTMP or RTMPS server, with a state machine: the transport shows *Live* only after
  the output reports it has started. Going live always passes a confirmation sheet; the stream key
  stays hidden there and is stored only in the Windows Credential Manager. Nothing starts a stream
  on its own.
- Automatic reconnect, a separate Twitch VOD audio track, and a local test mode for checking the
  pipeline without going public.
- The studio recording preset: 1440p60 NVENC AV1, CQP 18, Hybrid MP4, Rec. 709 limited, with
  tracks 1 (live mix), 2 (VOD-safe) and 3 (microphone). Streaming uses NVENC H.264.
- Sources: browser (obs-browser), media with alpha, colour, image, text, capture, devices and
  application audio. Transitions: cut, fade, swipe, slide, fade to colour, luma wipe and stinger.

**Audio**

- An audio console: stereo dBFS meters with peak hold and a clip latch, faders, mute, monitoring,
  filters, an inspector and a 1–6 track matrix. Desktop audio and the microphone start
  off; choosing one never turns the other on.
- Per-source filter chains: noise suppression (RNNoise), gate/expander, EQ, compressor, limiter,
  gain.
- Six named tracks with per-source routing.

**Connected services**

- Twitch sign-in with the device flow and a public Client ID (no client secret). Tokens live only
  in the Credential Manager. EventSub with de-duplication, a bounded queue and backoff feeds the
  Activity page. Everything runs inside the app; nothing listens on a port.
- Music workspace: now playing from Windows media sessions, the Spindle request queue, and a
  Tonearm studio (10 presets, 4 layouts) that edits a private preview and changes the live overlay
  only when you apply. Queue control uses a versioned local protocol that Spindle does not offer
  yet, so the queue is read-only for now.
- Overload diagnostics in the status strip: they name the cause (render, encode, network,
  reconnect, disk, capture, or unknown) with the numbers and a suggested fix, and never change
  anything themselves.
- Assets workspace for local media, with metadata read in the background.
- Diagnostics export with secrets, user paths and URL paths removed.

**Migration from OBS Studio**

- Read-only discovery, then import of copies with a manifest and rollback. Unsupported data is
  carried through untouched. Imported web pages are held until you allow each one.

Chat, Alerts, Automation and Insights are labelled as upcoming stages and show no fake data.

## Build and run

Install the toolchain first ([docs/BUILD.md](docs/BUILD.md) has the exact commands), then:

```powershell
git clone --branch develop --recurse-submodules --shallow-submodules https://github.com/vatariii/spindlestudio.git
cd spindlestudio
powershell -File scripts/build.ps1
cd build\x64\rundir\RelWithDebInfo\bin\64bit
.\spindle-studio.exe --config-dir "$env:TEMP\spindle-try"
```

Tonearm is optional and built separately with `scripts/build-tonearm.ps1` (see
[docs/BUILD.md](docs/BUILD.md)). Pinned versions and checksums:
[docs/DEPENDENCIES.md](docs/DEPENDENCIES.md).

Scripted QA: `powershell -File scripts/run-qa-stage2.ps1 -Clean`. Its streaming steps connect only
to a local ffmpeg RTMP listener.

## Using it next to OBS Studio

Spindle Studio keeps its own configuration folder and never writes to OBS Studio's folders, its
installation, its graphics hook or its stream keys. To go back to OBS Studio, close Spindle Studio
and open OBS Studio as usual; nothing needs to be undone. [docs/MIGRATION.md](docs/MIGRATION.md)
explains what an import copies and how to roll it back.

## Branches and releases

| Branch | Purpose |
| --- | --- |
| `main` | Approved stable releases only. Nothing is merged here without review and approval |
| `develop` | Ongoing work. Each stage is built and tested here first |

There are no published releases yet. A release is created only after the implementation has been
reviewed and approved. Rules for changes, including what must never be committed:
[CONTRIBUTING.md](CONTRIBUTING.md).

## Documents

| Document | Contents |
| --- | --- |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Engine contract, streaming state machine, connected services, safety boundaries |
| [docs/BUILD.md](docs/BUILD.md) | Toolchain install, sources, build and run commands, Tonearm, QA |
| [docs/DEPENDENCIES.md](docs/DEPENDENCIES.md) | Pinned upstream commit, package checksums, toolchain versions |
| [docs/MIGRATION.md](docs/MIGRATION.md) | OBS Studio discovery, import, held web pages, preservation and rollback |
| [docs/STAGE2_CLOSEOUT.md](docs/STAGE2_CLOSEOUT.md) | Stage 2 closeout: R01–R15 gates, security review, owner steps |
| [docs/TEST_REPORT.md](docs/TEST_REPORT.md) | Stage 2 status matrix, QA evidence, measurements, review checklist |
| [docs/DECISIONS.md](docs/DECISIONS.md) | Decision records: Enhanced Broadcasting, capture compatibility list, polling, diagnostics |
| [docs/SPINDLE_CONTROL_PROTOCOL.md](docs/SPINDLE_CONTROL_PROTOCOL.md) | The versioned local protocol for Spindle request control |
| [docs/TWITCH_SETUP.md](docs/TWITCH_SETUP.md) | Owner checklist: registering a public Client ID and signing in |
| [docs/TEST_REPORT_STAGE1.md](docs/TEST_REPORT_STAGE1.md) | The Stage 1 report, kept for reference |
| [docs/ROADMAP.md](docs/ROADMAP.md) | What is open, and the next stages |
| [CHANGES.md](CHANGES.md) | Change summary per stage |
| [LICENSE](LICENSE), [NOTICE](NOTICE) | GPL-2.0 text; copyright and OBS Studio attribution |
| [LICENSES/THIRD_PARTY.md](LICENSES/THIRD_PARTY.md) | Third-party libraries and their licences |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Branches, review, and what must never be committed |
