# Building Spindle Studio

## Versions

| Item | Value |
| --- | --- |
| Spindle Studio | 0.2.0, "Stage 2", engine contract 1.4 |
| Upstream | OBS Studio **33.0.3**, commit `f2aa9ce69caa7239ef26660b5889de4f53d9880e` (git submodule `upstream/obs-studio`, unmodified) |
| Prebuilt packages | obs-deps 2026-10-23, Qt 6.11.1, CEF 7871: downloaded and SHA-256-verified by the upstream configure |
| Compiler | Visual Studio Build Tools 2026, MSVC **14.44**, Windows SDK **10.0.26100.0** |
| CMake | 3.28 or later (built here with 4.4.4) |

Exact versions, checksums and the reasons for each pin: [DEPENDENCIES.md](DEPENDENCIES.md).

## Install the toolchain

The upstream `windows-x64` preset names the generator, the toolset version and the SDK version
explicitly. Configure stops if one of them is missing, so install exactly these components:

```powershell
winget install --id Microsoft.VisualStudio.BuildTools --exact --source winget --override "--wait --passive --norestart --nocache --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --add Microsoft.VisualStudio.Component.VC.14.44.17.14.x86.x64 --add Microsoft.VisualStudio.Component.VC.14.44.17.14.ATL --add Microsoft.VisualStudio.Component.Windows11SDK.26100"
```

```powershell
winget install --id Kitware.CMake --exact --source winget
```

```powershell
winget install --id Git.Git --exact --source winget
```

Open a new terminal afterwards so `cmake` and `git` are on `PATH`.

## Get the sources

| Branch | Contents |
| --- | --- |
| `main` | Approved stable releases only |
| `develop` | Ongoing work, reviewed before it is merged to `main` |

```powershell
git clone --branch develop --recurse-submodules --shallow-submodules https://github.com/vatariii/spindlestudio.git
```

```powershell
cd spindlestudio
```

Already cloned without submodules:

```powershell
git submodule update --init --recursive --depth 1
```

Check that the upstream pin is exact and unmodified:

```powershell
git submodule status --recursive
```

The first line must be `f2aa9ce69caa7239ef26660b5889de4f53d9880e upstream/obs-studio (33.0.3)`,
with no `+` or `-` at the start.

## Build

```powershell
powershell -File scripts/build.ps1
```

This configures once, then builds the `spindle-studio` target. That target also builds every
enabled upstream plugin and helper program, plus the renderer, and copies their runtime libraries
next to the exe. libobs 33 needs all of them on disk; the engine loads only its allowlist (see
[DEPENDENCIES.md](DEPENDENCIES.md)). The first configure downloads about 680 MB of upstream
packages and checks each one against its SHA-256. The first build compiles libobs, the plugins
and the app. The commands it runs are:

```powershell
cd upstream/obs-studio
cmake --preset windows-x64 -B ../../build/x64 `
      -DCMAKE_PROJECT_INCLUDE=<repo>/cmake/spindle-inject.cmake `
      -DENABLE_COMPAT_UPDATES=OFF -DENABLE_VIRTUALCAM=OFF `
      -DENABLE_SERVICE_UPDATES=OFF -DCOMPAT_URL=
cd ../..
cmake --build build/x64 --config RelWithDebInfo --target spindle-studio --parallel
```

Output: `build\x64\rundir\RelWithDebInfo\bin\64bit\spindle-studio.exe`, next to the libobs
DLLs, in the upstream runtime layout (`rundir\RelWithDebInfo\core` for plugins, `data` for their
data).

The commit the exe was built from is stamped at build time, not at configure time:
`app/cmake/GitStamp.cmake` runs on every build and rewrites `GitStamp.hpp` only when the commit
or the dirty state changed. Settings › About, diagnostics and QA results show the short hash, with
`+dirty` when the working tree had uncommitted changes; QA results also carry the full commit.

Why these options:

- `CMAKE_PROJECT_INCLUDE` adds the Spindle Studio frontend from outside the upstream tree.
  `upstream/obs-studio` stays unmodified; `git -C upstream/obs-studio status` is clean. See
  `cmake/spindle-inject.cmake` for how the hook works.
- `ENABLE_VIRTUALCAM=OFF`: the virtual camera module needs the x86 ATL libraries, which are not in
  the Build Tools install used here. Spindle Studio does not use it.
- `ENABLE_COMPAT_UPDATES=OFF`: skips OBS Studio's update-compatibility manifest download, which
  Spindle Studio does not use.
- `ENABLE_SERVICE_UPDATES=OFF`: rtmp-services keeps the service list it was built with instead of
  downloading OBS Studio's list from obsproject.com each time it loads.
- `COMPAT_URL=` (empty): win-capture in 33.0.3 ignores `ENABLE_COMPAT_UPDATES` and requests its
  game-capture compatibility list from this URL on every load. With no host in the URL, curl
  rejects the request before any DNS lookup, and win-capture uses the list in its `data` folder.
  The log shows one warning, `Remote update of URL "/v1/package.json" failed`, which is expected.
  `scripts/build.ps1` configures an older build directory again once if its cache still holds
  the upstream URL.

After you **add a new source file**, the first build regenerates the project (the source list uses
`CONFIGURE_DEPENDS`) and can link against the stale project. Run the build a second time.

## Unmodified upstream build (baseline)

```powershell
powershell -File scripts/build.ps1 -UpstreamOnly
```

This builds the stock `obs-studio` target (`obs64.exe`) in `build\x64-upstream` with the upstream
preset and no Spindle options. For Stage 1 the unmodified tree was built first and OBS Studio
33.0.3 was started in portable mode (`obs64.exe --portable`), so it used `rundir\...\config`
instead of `%APPDATA%\obs-studio`.
Spindle Studio was built after that from the same checkout.

## Tonearm (optional, for the Music workspace overlay)

Tonearm is a separate GPL-2.0-or-later project. Build it against this checkout's libobs and place
it in Spindle Studio's own plugin folder:

```powershell
powershell -File scripts/build-tonearm.ps1 -TonearmSource "<path to tonearm-media checkout>"
```

The default source is `$env:TONEARM_SOURCE`, then `..\Tonearm Workspace\tonearm-media` next to
this repository. The script builds out of tree in `build\tonearm` with the same compiler toolset,
refuses to install if the Tonearm checkout changed during the build, and writes
`spindle-plugins\64bit\tonearm.dll`, its data and `spindle-plugins\tonearm.json` (version,
source commit, SHA-256). Without it, the Music page explains how to add the overlay and everything
else works.

## Run

libobs finds its data and plugins relative to the working directory, so start the exe from its
folder:

```powershell
cd build\x64\rundir\RelWithDebInfo\bin\64bit
.\spindle-studio.exe                                  # %APPDATA%\Vatari\Spindle Studio
.\spindle-studio.exe --config-dir "$env:TEMP\spindle-try"  # isolated settings, collections, logs
.\spindle-studio.exe --scale 1.5                      # force a UI scale for DPI checks
```

When the command line lacks the browser engine's switches (see
[ARCHITECTURE.md](ARCHITECTURE.md#browser-engine-switches)), the exe starts itself again with them
and the first process exits at once. It does not under a debugger. To keep the browser engine's
own background services (Widevine, Google account features), set
`SPINDLE_STUDIO_CHROMIUM_BACKGROUND_NETWORKING=1` before starting it.

The first launch shows onboarding: it creates a "Default" profile and collection (earlier versions
named them "Spindle Test"; existing ones keep their names) with optional starter scenes: a
generated test card, a 1 kHz test tone at −20 dBFS, a caption and a break scene. Desktop audio and
microphone capture stay off until you enable them. Recordings go to the folder chosen there
(default `%USERPROFILE%\Videos\Spindle Studio`).

## QA

```powershell
powershell -File scripts/run-qa.ps1 -OutRoot C:\SpindleQA -Scales "1.25,1.5" -Clean
```

Runs the Stage 1 scripted QA against a copy of the synthetic OBS fixture, with isolated config
folders, then a second launch to verify persistence, then screenshot runs at 125 % and 150 %.
Results, screenshots and recordings are written under `-OutRoot`.

Stage 2 QA needs `ffmpeg.exe` and `ffprobe.exe` (on `PATH`, from WinGet's `Gyan.FFmpeg.Essentials`,
or `-FFmpeg <path>`):

```powershell
powershell -File scripts/run-qa-stage2.ps1 -Clean [-BrowserFixture <local index.html>]
powershell -File scripts/run-qa-stage2.ps1 -Only twitch,migration    # focused run
powershell -File scripts/run-qa-stage2.ps1 -ChecksOnly               # ffprobe checks again
powershell -File scripts/run-qa-stage2.ps1 -Only meters,overload,twitch-auth -Scale 1.5
```

`-Scale` sets the display scaling of the QA window (1.5 = 150 %). The final-refinement steps are
`workspace`, `meters`, `tonearm`, `spindle-control`, `pages`, `overload`, `twitch-auth` and
`stream-record` (recording and a local stream at the same time with the studio preset).
`spindle-control` runs against a fake owner on a random pipe name and only probes the production
pipe; `twitch-auth` runs against a mock on 127.0.0.1.

It generates its own media (alpha WebM, looping MP4, stinger), streams only to an ffmpeg listener
on 127.0.0.1 that the app starts itself, uses an isolated config folder and Credential Manager
namespace, and finishes with ffprobe checks of the stream files, the VOD track and the AV1
recording (codec, size, frame rate, colour, one distinct tone per track). Nothing is sent to Twitch
or any other service. The browser fixture URL is never written to logs or results.

Stage 3 QA uses the same ffmpeg and adds creator steps:

```powershell
powershell -File scripts/run-qa-stage3.ps1                         # star stinger migration and restart
powershell -File scripts/run-qa-stage3.ps1 -Only chat,alerts,alertsync,automation,insights,pages
powershell -File scripts/run-qa-stage3.ps1 -Only overlay -LiquidGlassSource <overlay folder>
powershell -File scripts/run-qa-stage3.ps1 -Only alerts -AlertPack <alert pack folder>
powershell -File scripts/run-qa-stage3.ps1 -Only spindle-e2e -SpindlePython <python> -SpindleHarness <harness>
powershell -File scripts/run-qa-stage3.ps1 -Only creator-soak -SoakSeconds 600
```

- **Owner folders** (`-LiquidGlassSource`, `-AlertPack`) are read only, hashed before and after,
  and used only when passed. The overlay's `twitch-auth.js` and `.git` are never read. Without
  them, `overlay` and `alerts` are skipped.
- **Generated media:** `alertsync` and `creator-soak` use a generated alert pack (a white box and
  a 1 kHz tone), never the owner's media.
- **Spindle:** `spindle-e2e` runs Spindle's own control server from its
  `tools/studio_control_harness.py` (Spindle's `feature/studio-control` branch), on a test pipe
  with a temporary database and a stub catalog. `-SpindlePython` must be a Python with Spindle's
  requirements; nothing is installed into it.
- **Soak:** `creator-soak` drives TEST chat, Activity, alert and dry-run automation load for
  `-SoakSeconds` while cycling the pages. It writes `creator-soak.json` with memory, handles,
  GDI/USER objects, threads, frame rate and model sizes every 10 s. A run under 30 minutes is
  judged after a warm-up of up to 8 minutes. A run of 30 minutes or more is judged on its second
  half, with tighter limits (12 MB, 0.5 MB/min), because memory outside the heaps (graphics
  driver, Qt) keeps settling for about an hour. `-SoakParts chat,other,alerts,pages,pause`
  runs only some of the load, to find which one drives a trend.
- **Leak probe:** `-Only leak-probe` is a diagnostic, not part of a normal run. It injects events
  in rounds and reports heap bytes per event, with parts of the app disconnected
  (`-ProbeCutFirst <n>`, `-ProbeChatCut 1|2`). A store that fills once shows in round 1 only.
- **Checks:** every run checks that OBS Studio's files, Spindle Studio's own settings and the
  owner folders are unchanged.
- **Output:** results go under `%TEMP%\spindle-studio-qa-stage3` (or `-OutRoot`).

Stage 4 QA uses the same ffmpeg. The QA scripts read `-BuildDir` (default `build\x64`, or
`$env:SPINDLE_BUILD_DIR`), so a development build can be tested while another build is in use:

```powershell
powershell -File scripts/run-qa-stage4.ps1 -BuildDir build/x64-dev               # the Stage 4 checks
powershell -File scripts/run-qa-stage4.ps1 -Only s4findings                      # the audit findings' tests
powershell -File scripts/run-qa-stage4.ps1 -Only s4layout -Scale 1.5             # layout matrix at 150 %
powershell -File scripts/run-qa-stage4.ps1 -Only alertstress,alertstress-tone -Load 28 -Repeat 2
powershell -File scripts/run-qa-stage4.ps1 -OutRoot <earlier run> -Reanalyse -Tag s4-again
powershell -File scripts/run-qa-soak4.ps1 -OutRoot C:\SpindleQA\s4-soak -Minutes 240 -LiquidGlassSource <overlay folder>
powershell -File scripts/run-qa-bench4.ps1 -OutRoot C:\SpindleQA\s4-bench -Minutes 10 -Passes 5 -LiquidGlassSource <overlay folder>
```

- **`stage4`** (the default) runs `s4switches`, `s4quiet`, `s4insights`, `s4nowplaying`,
  `s4audioprops`, `s4studio`, `s4hotkeys`, `s4scenes`, `s4chat`, `s4flow`, `s4activity`,
  `s4nativeclip`, `s4findings`, `s4overlaysync`, `s4quit` and `s4layout`, each in a fresh app.
  `s4findings` holds one test per audit finding (`$env:SPINDLE_QA_FINDINGS=F-26,F-11` runs only
  those). `s4overlaysync` (F-06, F-07) puts a synthetic probe overlay through Studio's copy and
  bridge, reloads its page or adds a new source with chat, deletes and clears sent at the same
  moment, and reads the program preview back until it shows exactly the expected messages; it also
  times moderation while a message waits for its author's picture. `s4chatstall` measures how long
  chat line changes hold the UI thread; it is not in `stage4`.
- **Alert stress** (`alertstress`, `alertstress-tone`) records twenty alerts, spaced and queued back
  to back, beside a one-file baseline, and measures each alert's picture-to-sound offset and any gap
  in the sound. `-Load <n>` keeps n CPU threads busy during the run; `-Repeat <n>` runs it n times.
- **Soak** (`run-qa-soak4.ps1`): the studio preset on air for `-Minutes` (stream to a local RTMP
  listener, AV1 Hybrid MP4 recording with three tracks), a real window capture of the QA GPU load
  (`tests/tools/gpuload`, calibrated to `-GpuTarget` percent), TEST chat at 10 lines a second, other
  TEST events, an alert every `-AlertEverySec`, page and scene changes, armed automation against a
  fixture outlet and, with `-LiquidGlassSource`, the overlay. It stops early, keeping its results,
  if the GPU reaches `-TempLimit` °C twice in a row or the recording drive falls below 8 GB.
  `tests/tools/soak/analyze_soak.py` computes the slopes and gates after the first 30 minutes.
- **Comparison** (`run-qa-bench4.ps1`): the same workloads (W1 test card and tone; W2 adds three
  looping clips, the overlay, a Tonearm source and alerts; W3 adds the GPU load) in Spindle Studio
  and in a portable copy of stock OBS Studio built with `scripts/build.ps1 -UpstreamOnly`, one app
  at a time, measured from outside (`tests/tools/bench/procmon.py`, `nvidia-smi`, the libobs log).
  OBS Studio runs from `<OutRoot>\obs-portable` with a configuration written by
  `tests/tools/bench/obs_bench.py`, driven by `obs_bench.lua` through its own Scripts tool. The
  copy leaves out `win-capture` (stock OBS would copy its capture hook into
  `%ProgramData%\obs-studio-hook`) and `obs-websocket`; no workload uses them. Each keeps an empty
  file in its place, because libobs stops loading core modules at the first missing one; it logs
  the empty file as "not an OBS plugin" and never loads it. Tonearm is copied from Spindle Studio's
  build. The order follows the qualification protocol: an unmeasured thermal warm-up
  (`-ThermalWarmupSec`, 300), then per pass the workloads, and which app goes first in each, in a
  seeded random order (`-Order random -Seed 20261216`, written to `s4-bench-order.json` before the
  first run); each run has `-WarmupSec` (120) left out of every statistic, `-Minutes` measured, and
  `-PauseSec` (120) of rest before it. Each recording is decoded in full right after its run and,
  if it decodes cleanly, deleted (`-KeepRecordings` keeps them). Results:
  `<OutRoot>\s4-bench-summary.md`: every run, medians and spread, paired differences with a sign
  test interval, and the protocol's suggested acceptance gates. Two rows come from the libobs
  profiler summary each app logs at exit: frames on time (frame intervals within 2 % of 16.7 ms)
  and the 99th percentile of `render_displays`. The GPU 3D figure Windows charges to each app
  counts queued presents and flips as engine time, so it is reported but is not a measure of work;
  `nvidia-smi` utilisation and board power are. Neither app's window is in front during a run:
  Windows 11 then ignores a timer-resolution request unless the process opts out, which Spindle
  Studio does while an output runs (`ObsEngine::updateFramePacing`) and stock OBS Studio does not.
  Each Spindle Studio sample records how long `Sleep(1)` took (`sleep1Ms`): 1-2 ms with the 1 ms
  timer, about 15.6 ms without it.
- **The GPU load** (`tests/tools/gpuload`) is built by the soak and the comparison. It calibrates
  its work per frame to a target total 3D use, or takes a fixed amount with `--loops <n>`, so two
  apps can be compared under the same load. In W3 the comparison also reports the frame rate the load
  itself reached (it is capped at 60): the more of the GPU an app leaves, the faster the load runs.
- **Chromium switches.** Every QA launcher passes the switches from
  `scripts/qa-chromium-switches.ps1`, so the app does not need to start itself again (see
  [ARCHITECTURE.md](ARCHITECTURE.md#browser-engine-switches)) and its process id stays the one the
  script started. `s4switches` checks that the app's list and the script's list agree, and that a
  launch without them starts itself again with them; `s4quiet` shows a local page for 60 s and fails
  on any connection to another computer or any downloaded browser component.
- **Checks:** every run hashes OBS Studio's files (not `service.json`), Spindle Studio's own
  settings and collections, `%ProgramData%\obs-studio-hook` and the owner folders it reads, before
  and after.
