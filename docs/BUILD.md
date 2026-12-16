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

The first launch shows onboarding: it creates a "Spindle Test" profile and collection with a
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
