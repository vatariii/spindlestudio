# Stage 1 test report

**Build:** Spindle Studio 0.1.0 (Stage 1 foundation), engine contract 1.2, libobs 33.0.3
(commit f2aa9ce), RelWithDebInfo, Direct3D 11.
**Machine:** Intel i9-14900F, NVIDIA RTX 4070 Ti SUPER, 32 GB RAM, Windows 11 build 26300.
Other applications were running throughout (see *Performance*).
**Date:** 2026-12-12.

Evidence in this repository was produced by `scripts/run-qa.ps1` on the final build:

- [evidence/qa/](evidence/qa/) holds the results (JSON and text) of the full suite
  (`run1-100`), the restart check (`run2-restart`) and the 125 % and 150 % screenshot runs.
- [screenshots/](screenshots/) holds the screenshots.
- [evidence/recording-1.ffprobe.txt](evidence/recording-1.ffprobe.txt) and
  [evidence/recording-2.ffprobe.txt](evidence/recording-2.ffprobe.txt) hold ffprobe and
  full-decode results for the recordings.
- [evidence/recording-engine-log.txt](evidence/recording-engine-log.txt) holds the libobs
  output statistics.
- [evidence/migration-report.txt](evidence/migration-report.txt) holds the discovery report.

## Status of each feature

Legend: **Tested** = implemented and exercised by the scripted QA, with evidence. **Seen** =
implemented and checked by looking at the running app (screenshots). **Untested** = implemented
but not exercised by Stage 1 QA. **Planned** = not implemented, labelled as planned in the app.
**Blocked** = cannot be done in this environment.

### Workspace and design

| Feature | Status | Evidence / note |
| --- | --- | --- |
| Native C++/Qt workspace on in-process libobs (no fallback shell) | Tested | every QA step |
| Navigation: Broadcast, Scenes, Audio, Music, Chat, Alerts, Automation, Assets, Insights, Settings | Seen | screenshots |
| Planned modules labelled, no fake values, no dead buttons | Seen | `planned-music-100.png`, `planned-automation-100.png` |
| Collapsible sidebar, saved across restart | Tested | `run2-restart`: `sidebarExpanded=false` |
| Workspace preferences (page, splitters, geometry, zoom, safe areas) saved | Untested | only sidebar and transition are checked after restart |
| 100 / 125 / 150 % scale | Seen | `*-125.png`, `*-150.png`; header clipping found and fixed (below) |
| Keyboard: Ctrl+1…0 navigation, Ctrl+R record, F2, Del, Ctrl+Up/Down, Space, Enter; focus states | Untested | wired, not exercised by QA |
| Reduced motion (system / on / off), low-impact mode | Untested | |
| Accessible contrast | Untested | palette chosen for contrast, not measured with a tool |
| Performance strip shows only real engine data | Tested | values match libobs statistics in the log |
| Record control async states (starting, active, stopping, failed) | Tested | `record.phases`, `error-path.phase=failed` |
| Go Live unavailable (disabled, labelled Stage 2) | Seen | `broadcast-100.png` |

### Broadcast

| Feature | Status | Evidence / note |
| --- | --- | --- |
| Native program preview | Tested | `screens.preview`: 30 colour buckets in the preview region (PrintWindow capture) |
| Preview Fit | Tested | default in every run |
| Preview 50 / 100 / 200 % zoom, middle-drag pan | Untested | |
| Safe-area guides drawn only in the preview | Untested | drawn into the display only by design; not toggled in QA |
| Scenes: create, duplicate, rename, reorder, delete | Tested | `scene-crud` (duplicate name refused) |
| Delete / remove confirmations | Untested | dialogs exist; QA calls the engine path |
| Scene switch | Tested | `scene-switch`: program changed in 72 ms, screenshot |
| Sources from test scenes: colour, image, media (tone), text | Tested | onboarding builds them; recorded |
| Add source: slideshow, display / window / game capture, video device, audio input / output / application | Untested | offered in "Add source"; game capture and webcam load from the fixture |
| Visibility, lock, order, transform, crop | Tested | `visibility-transform` read back position, scale, rotation, crop |
| Source properties (upstream properties view) | Untested | |

### Audio

| Feature | Status | Evidence / note |
| --- | --- | --- |
| Live meters | Tested | `audio.tonePeakDbfs` = −20.0 (test tone is −20 dBFS) |
| Mute, volume | Tested | mute applied, −12 dB read back, restored |
| Track routing (6 mixers), track plan labels | Tested | mixers read back; `audio-100.png` |
| Monitoring device, feedback guard (refuses monitoring desktop or application capture) | Untested | guard not exercised (no desktop capture in QA) |
| Global desktop and mic devices (off by default) | Untested | |
| Multi-track recording (separate live / VOD / local tracks) | Untested | track selection exists; QA records track 1 |

### Settings and recording

| Feature | Status | Evidence / note |
| --- | --- | --- |
| Base / output resolution, FPS | Tested | `settings`: invalid input refused, 1280×720@30 applied, restored |
| Colour format, space, range | Tested | recording is BT.709, limited (`color_range=tv`) |
| Recording folder, format (Hybrid MP4), automatic encoder | Tested | NVIDIA NVENC H.264 chosen automatically |
| Explicit encoder options dialog | Untested | |
| No silent codec, bitrate or colour changes | Untested | by design only explicit options are stored; not tested |
| Settings persist across restart | Tested | `run2-restart`: scene rename, transform, transition 450 ms |
| Onboarding creates an isolated test profile, no OBS changes | Tested | every QA run starts with it; `onboarding-100.png` |
| Local recording plays | Tested | ffprobe + full decode (below) |
| Error path (unwritable folder) | Tested | refused with a visible error; next recording succeeded |
| AV1 / CQP 18 / Hybrid MP4 recording profile from the target setup | Untested | AV1 encoder is listed when the GPU offers it; not recorded |

### Migration and safety

| Feature | Status | Evidence / note |
| --- | --- | --- |
| Read-only discovery report | Tested | `migration-report.txt`; fake-secret marker absent |
| Import copies with manifest and hash | Tested | fixture tree hash unchanged |
| Unsupported data preserved (sources, items in order, filters, devices) | Tested | `introItemsAfterSave`, `micFiltersAfterSave` |
| Missing assets, devices and plugins reported | Tested | 3 missing files, plugin hints, device-bound list |
| Rollback | Tested | file moved to `.removed`, history marked |
| Switching collections keeps the original intact | Tested | `switchBackIdentical=true`, 8 → 8 saved sources |
| Real user OBS export | Untested | not provided; optional |
| `%APPDATA%\obs-studio` unchanged | Tested | 3,956 files, 0 hash mismatches, 0 added. Baseline taken before Spindle Studio was first built or run; the earlier upstream smoke test ran in portable mode with its own config folder, and the scene files still carry their 11 December timestamps |
| `%ProgramData%\obs-studio-hook` unchanged | Tested | files still dated 2026-11-30 / 2026-10-29; hash differs from this build's hook |
| No network listeners, no browser sources, no stream keys | Untested | by design (modules not loaded, no streaming output); not measured with netstat |

### Not in Stage 1

| Feature | Status |
| --- | --- |
| Streaming, Go Live, Twitch Enhanced Broadcasting | Planned (Stage 2) |
| Twitch broker (OAuth device code / PKCE, credential store, EventSub) | Planned (Stage 2) |
| Event bus, SQLite, Automation Studio, Kerlo Bot, channel-points rules | Planned (Stages 2–4) |
| Chat, Alerts, Music, Assets, Insights modules; plugin API | Planned |
| Microphone filters (e.g. the Seiren Mini chain) | Planned; imported filters are preserved |
| Virtual camera | Blocked: needs the x86 ATL libraries; not needed for Stage 1 |

## Recording evidence (final run)

| | Recording 1 (`record` step, 10 s) | Recording 2 (after the error path) |
| --- | --- | --- |
| Container | MP4 (Hybrid MP4 writer) | MP4 |
| Video | H.264 High, 1920×1080, 60/1, yuv420p, BT.709 primaries / transfer / matrix, limited range | same |
| Audio | AAC LC, 48 kHz, stereo | same |
| Duration | 10.08 s | 1.57 s |
| Decoded video frames | 605, ffmpeg `-xerror` exit 0 | 93, exit 0 |
| Audio level | max −19.9 dB (test tone at −20 dBFS) | max −19.9 dB |
| libobs output | 606 frames, 0 dropped, 8 lagged (1.3 %), encoder-lag repeats 26 / 622 (4.2 %) | 95 frames, 0 dropped, 24 lagged (10.8 %), repeats 60 / 110 (54.5 %) |

A frame decoded from recording 1 at 2 s: [evidence/recording-1-frame-2s.png](evidence/recording-1-frame-2s.png).

"Encoder-lag repeats" is libobs' "skipped frames due to encoding lag". With a texture encoder
(NVENC), libobs counts a frame as skipped when the encoder is still busy and it re-encodes the
previous frame at the next timestamp (`obs-video-gpu-encode.c`). The file keeps a full 60 fps
timeline, but those frames repeat the one before. The performance strip shows this counter and turns
amber while it rises.

## QA runs today

| Time | Run | Result | Perf sample (min fps / max render ms) |
| --- | --- | --- | --- |
| earlier | Full suites while building (before bug 1 was found) | passed | 60.0 / 0.40–0.51 |
| before fix | Reproduction: baseline → migration → baseline | **Failed**: found the collection-switch data loss (bug 1) | — |
| 22:14 | Same reproduction after the fix | 3 / 3 | — |
| 22:15 | Full suite | 12 / 12 | 60.0 / 0.71 |
| 22:16 | Restart check | 2 / 2 | — |
| 22:19 | Full suite after UI fixes | 11 / 12 | **38.0 / 15.3, failed** |
| 22:20 | Perf sample alone (15 s), GPU logged with nvidia-smi | 2 / 2 | 57.1 / 5.7 |
| 22:26 | `run-qa.ps1` (full, restart, 125 %, 150 %) | 12 / 12, 2 / 2, 2 / 2, 2 / 2 | 59.0 / 5.8 |
| 22:29 | `run-qa.ps1` on the final build (**evidence in this repo**) | 11 / 12, 2 / 2, 2 / 2, 2 / 2 | **55.1 / 5.4, failed** |

The scripted suite takes about 70 s per pass. Together with the reproductions, the GPU
measurements, and checking recordings and about 40 screenshots by eye, Stage 1 QA took roughly
15 minutes.

### Performance: what was measured, not claimed

The perf-sample gate requires the idle preview to hold at least 95 % of 60 fps for 10 s. It
passed in every run up to 22:15, then failed at 22:19, passed at 22:20 and 22:26, and failed in
the final run. Maximum render time rose from 0.4–0.7 ms in the early runs to 5–15 ms later. During the
later runs `nvidia-smi` measured the GPU at **70–97 % utilisation and the NVENC encoder at 10 %
with Spindle Studio closed**. Other applications were using the GPU: Discord with its clip
recorder, Chrome, Steam and Edge Game Assist. The encoder-lag repeats in recordings (0 in the
quiet run; 4–55 % later) follow the same pattern. These failures describe this machine under
shared load. They are not a measurement of Spindle Studio alone, and no efficiency claim is made
from them.

**Benchmark recipe (not run as a claim):**

1. Close GPU and NVENC users (game overlays, clip recorders, browsers with video). Confirm with
   `nvidia-smi` that GPU use is under 5 % and the encoder at 0 %.
2. Use the same scene in both apps: the generated test card plus a moving element (a scrolling bar
   or timecode, so repeated frames are visible) and the 1 kHz tone.
3. Run Spindle Studio and OBS Studio 33.0.3 (portable) one at a time, each for 10 minutes. Use
   1080p60 (or the 1440p60 target), the same encoder and settings, and record to the same disk.
4. Record the libobs log statistics (lagged and skipped frames), PresentMon or `nvidia-smi
   --query-gpu=utilization.gpu,utilization.encoder -l 1`, process CPU and private bytes, and the
   average render time from `obs_get_average_frame_time_ns`.
5. Repeat three times and report the medians with the spread.

## Bugs found by QA and fixed in this stage

1. **Critical: collection switch lost all sources.**
   - When switching collections A → B → A, the old scenes were kept alive by a queued
     main-thread call holding a strong reference.
   - The reloaded A therefore came back with renamed sources ("Background 2") and scene items
     attached to the removed originals. The next save wrote empty scenes.
   - Fix: drop the scene reference synchronously on the main thread, and clear collections the way
     OBS Studio does (pump events, wait for the destroy queue, verify nothing is left).
   - Leaked sources now lock loading and saving until restart.
   - A switch is refused if the current collection can't be saved.
   - The QA migration step now checks that the round trip is identical.
2. **Unsupported sources were silently dropped.** libobs does not create unregistered types, so
   browser and plugin sources, their scene items and filters disappeared on save. They are now
   carried through as opaque JSON in their original positions.
3. **Primary buttons inside cards were invisible.** A stylesheet ID selector outranked the button
   style.
4. **Scenes panel title clipped at every scale.** A fixed minimum width overrode the header's own
   minimum.
5. **Record bar showed a stale folder** after the profile's recording folder changed.
6. **Long source names and the recording detail line were cut off mid-word.** They now end with an
   ellipsis and show the full text in a tooltip.
7. **QA could write into the user profile.** Onboarding defaults the recording folder to
   `Videos\Spindle Studio`. QA onboarding now points it at the QA output folder, and after all
   runs that folder does not exist in the profile.

## Build from a fresh clone (`develop`, 2026-12-12)

The Stage 1 evidence above came from a build folder that an earlier full upstream build had already
filled. To check that the documented steps work on their own, `develop` was cloned into a new
folder and built with nothing reused except the verified dependency archives.

**Method**

1. `git clone --branch develop --recurse-submodules --shallow-submodules`. OBS Studio was fetched
   from GitHub at `f2aa9ce` (33.0.3), with all nested submodules and a clean status.
2. The four upstream archives were copied in from the earlier download, after each one was checked
   against the SHA-256 pinned in upstream's `CMakePresets.json`. Upstream skips the download when
   an archive is present, so this tests unpacking, configure and the build, not the download.
3. `powershell -File scripts/build.ps1`, then `scripts/run-qa.ps1 -Scales "1.5"`.

**What it found.** The first attempts failed, and each failure led to a fix on `develop`:

| Attempt | Result | Cause and fix |
| --- | --- | --- |
| 1 | Built, but the exe would not start (`0xC0000135`, DLL not found) | The target built no plugins and copied no Qt or FFmpeg libraries. The target now builds them and bundles their libraries the way upstream does |
| 2 | Started; the engine loaded no modules; QA hung on an error dialog | libobs 33 stops at the first module missing from its compiled-in list, so every enabled module must be on disk. The target now builds all of them, and the allowlist still decides what loads. In QA mode an engine failure now exits with code 2 instead of showing a dialog |
| 3 | **Pass**, from a pristine tree (`git clean -xdff` in the clone and in every submodule) | — |

**Final result (attempt 3)**

| Check | Result |
| --- | --- |
| Configure and first build | Exit 0, no compiler errors, 4 min 55 s with `--parallel` |
| Plugins on disk / loaded | 27 / 13. The 14 that are not allowlisted are skipped as "not on safe list"; libobs only reads their file headers and runs none of their code |
| Full suite (`run1-100`) | **12 / 12**, including the performance check (minimum 60 fps, maximum render time 2.48 ms) |
| Restart check / 150 % screenshots | 2 / 2 and 2 / 2 |
| Recording | H.264 High, 1920×1080, 60/1, yuv420p, BT.709, limited range; AAC LC 48 kHz stereo. 10.08 s, all 605 frames decoded with exit 0, peak −19.9 dB. libobs logged no lagged frames and no encoder-lag repeats (it logs both only when non-zero) |

This run's output stayed in the throwaway clone and is not committed, because its paths contain
the local user folder. The committed evidence is still the Stage 1 run above.

## Top risks

1. **Encoder contention.** NVENC is shared with other applications. Recordings stayed complete,
   but up to about half their frames were repeats. Stage 2 needs an overload warning that names
   the cause, plus the moving test pattern so repeats are visible in QA.
2. **Performance gate depends on the environment.** The suite needs a controlled-benchmark mode
   (recipe above) before any efficiency number can be published.
3. **In-process libobs.** A crashing plugin takes down the app, and each OBS Studio upgrade (libobs
   API, properties-view, win-capture hook logic) needs re-verification against the pinned tag.
   The build also calls upstream's internal CMake helper `_bundle_dependencies()`, which can
   change between tags. Configure stops with a clear message if it disappears.
4. **Opaque preservation** is tested with one synthetic fixture. Nested scenes, groups containing
   unsupported sources, and item show/hide transitions of unknown types need more fixtures and real
   exports.
5. **GPL-2.0 obligations.** Any binary release must ship the corresponding source: this repository,
   the exact upstream commit and the build scripts. Closed-source distribution of this code is not
   possible.
6. **Accessibility** (contrast ratios, screen reader names on every control, full keyboard paths)
   is designed in but not yet measured.

## Next stage

**Stage 2: Go Live and connected-services foundation.**

- A streaming output behind a deliberate confirmation (Twitch first, including Enhanced
  Broadcasting).
- The Twitch broker process: device-code or PKCE OAuth, Windows Credential Manager, EventSub.
- A typed event bus with SQLite history, plus authenticated loopback IPC.
- Encoder overload detection and a moving benchmark pattern.
- Multi-track recording for live, VOD and local tracks, and the AV1 recording profile.
- A microphone filter chain, and the first Assets features.

See [ROADMAP.md](ROADMAP.md).
