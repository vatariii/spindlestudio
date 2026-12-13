# Building Spindle Studio

## Versions

| Item | Value |
| --- | --- |
| Spindle Studio | 0.1.0, "Stage 1 foundation", engine contract 1.2 |
| Upstream | OBS Studio **33.0.3**, `https://github.com/obsproject/obs-studio`, commit `f2aa9ce69caa7239ef26660b5889de4f53d9880e` (git submodule `upstream/obs-studio`, unmodified) |
| Upstream dependencies | Downloaded by the upstream preset: `obs-deps-2026-10-23-x64`, `obs-deps-qt6-2026-10-23-x64` (Qt 6.11.1), CEF 7871 (used by obs-browser, which Spindle Studio builds but does not load) |
| Compiler | Visual Studio Build Tools 2026 (generator "Visual Studio 18 2026"), MSVC toolset v143 14.44, Windows SDK 10.0.26100.0 |
| CMake | 4.x (built here with 4.4.4) |
| OS tested | Windows 11 x64, build 26300 |

Install the VS Build Tools with the "Desktop development with C++" workload, including the
**v143 (14.44)** toolset and the Windows 11 SDK, plus CMake and Git.

## Get the sources

```powershell
git clone --recurse-submodules --shallow-submodules https://github.com/vatariii/spindlestudio.git
cd spindlestudio
```

Already cloned without submodules:

```powershell
git submodule update --init --recursive --depth 1
```

## Build

```powershell
powershell -File scripts/build.ps1
```

This configures once and then builds the `spindle-studio` target. The first configure downloads the
upstream dependency packages and takes several minutes; a full first build takes longer. The
commands it runs are:

```powershell
cd upstream/obs-studio
cmake --preset windows-x64 -B ../../build/x64 `
      -DCMAKE_PROJECT_INCLUDE=<repo>/cmake/spindle-inject.cmake `
      -DENABLE_COMPAT_UPDATES=OFF -DENABLE_VIRTUALCAM=OFF
cd ../..
cmake --build build/x64 --config RelWithDebInfo --target spindle-studio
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

Runs the scripted QA (see [TEST_REPORT.md](TEST_REPORT.md)) against a copy of the synthetic OBS
fixture, with isolated config folders, then a second launch to verify persistence, then
screenshot runs at 125 % and 150 %. Results, screenshots and recordings are written under
`-OutRoot`.
