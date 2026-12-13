# Dependencies

Everything a Spindle Studio build depends on is pinned, either by a commit or by a version and a
SHA-256 checksum. Nothing is fetched from a moving branch. Licences are listed in
[LICENSES/THIRD_PARTY.md](../LICENSES/THIRD_PARTY.md).

## Source

| Dependency | Pinned to | How it is fetched |
| --- | --- | --- |
| OBS Studio | tag **33.0.3**, commit `f2aa9ce69caa7239ef26660b5889de4f53d9880e` | Git submodule `upstream/obs-studio`; this repository records the commit |
| libdshowcapture, obs-browser, obs-websocket | commits recorded by OBS Studio 33.0.3 | Nested submodules of `upstream/obs-studio` (`--recursive`) |

The OBS Studio checkout is never modified. Spindle Studio is added from outside through
`cmake/spindle-inject.cmake`. Check the pin with:

```powershell
git submodule status --recursive
```

The first line must read `f2aa9ce69caa7239ef26660b5889de4f53d9880e upstream/obs-studio (33.0.3)`,
with no `+` or `-` in front.

## Prebuilt packages (downloaded by the upstream configure)

OBS Studio's `CMakePresets.json` (the `dependencies` preset) names these packages. CMake
downloads them into `upstream/obs-studio/.deps` with `file(DOWNLOAD ... EXPECTED_HASH SHA256=...)`
and stops if a checksum does not match.

| Package | Version | Source | SHA-256 (windows-x64) |
| --- | --- | --- | --- |
| obs-deps (FFmpeg, x264, curl, …) | 2026-10-23 | `github.com/obsproject/obs-deps/releases` | `7508972a867a0ef68c26cd8bdba61fd999edd0a92fa9eb9585774de9bf51bfbe` |
| obs-deps x86 (for the 32-bit game-capture helpers, which upstream configures in `upstream/obs-studio/build_x86`) | 2026-10-23 | same | `bca7f4d6603028a7ac9cfa6a88aa3ff0e9402627593633e26cc0b3a5e5312a9b` |
| Qt 6.11.1 (obs-deps-qt6) | 2026-10-23 | same | `78cd7a138464bb6edcdd3b85fcd63a5a7c69e369629963f3bc395bab74fb3f47` |
| Chromium Embedded Framework | 7871, revision 2 | `cdn-fastly.obsproject.com/downloads` | `3f120367db3f2314041fef20e67904e5c2c2adf550addbd0e1d2cbbac20a8b9a` |

About 680 MB is downloaded and about 3.2 GB extracted. CEF is needed only because the upstream
preset builds `obs-browser`. Spindle Studio does not load it.

Versions found inside obs-deps 2026-10-23 (read from its headers):

| Library | Version |
| --- | --- |
| FFmpeg | n8.1.2 (libavcodec 62.28.102) |
| x264 | build 164 |
| libcurl | 8.12.1 |
| mbedTLS | 3.6.4 |
| SRT | 1.5.2 |
| zlib | 1.3.1 |

## Toolchain

The upstream `windows-x64` preset requires the generator, toolset and SDK. CMake stops at
configure if any of them is missing.

| Tool | Required | Used for the Stage 1 build |
| --- | --- | --- |
| Visual Studio Build Tools | 2026 (generator `Visual Studio 18 2026`), workload "Desktop development with C++" | 18.13.0 (18.13.12503.80) |
| MSVC toolset | **v143, version 14.44** (preset `toolset: v143,version=14.44`) | 14.44.35207 (compiler 19.44.35230) |
| Windows SDK | **10.0.26100.0** (preset `architecture: x64,version=10.0.26100.0`) | 10.0.26100.0 |
| CMake | 3.28 or later (Spindle Studio's own minimum); the upstream presets need presets schema support | 4.4.4 |
| Git | any recent version, with access to github.com | 2.56.0 |
| OS | Windows 10 or 11, x64 | Windows 11, build 26300 |

The preset selects 14.44 for the 64-bit build. Upstream also configures a nested 32-bit build
(`upstream/obs-studio/build_x86`) for the game-capture helpers, and that configure does not pass a
toolset version. So it uses the newest installed MSVC: here 14.52 (compiler 19.52.37032), which
the Build Tools installed alongside 14.44. This only affects the 32-bit `graphics-hook`,
`get-graphics-offsets` and `inject-helper`, and it matches upstream OBS Studio's own behaviour.

## What is built, and what is loaded

**Built and present on disk:** every plugin and helper program the upstream configure enables,
plus their third-party runtime libraries. libobs 33 loads plugins from a list compiled into libobs
(all enabled modules). It loads them in order and stops at the first one missing from disk, so
the run folder must contain all of them. The `spindle-studio` target therefore depends on every
enabled module, just as upstream's own `obs-studio` target does, and copies the libraries
with upstream's `_bundle_dependencies()` (see `app/CMakeLists.txt`).

**Loaded:** only the allowlist in `app/src/engine/ObsEngine.cpp` (`kAllowedModules`). libobs
skips every other module as "not on safe list" without running any of its code.

- `image-source`, `obs-ffmpeg`, `obs-nvenc`, `obs-x264`, `obs-outputs`, `obs-filters`,
  `obs-transitions`
- `win-dshow`, `win-wasapi`, `obs-text`, `text-freetype2`, `nv-filters`
- `rtmp-services` (Stage 2; built with `ENABLE_SERVICE_UPDATES=OFF`, so no update request) and
  `obs-browser` (Stage 2; CEF 7871, page-control level clamped to read-only)
- `win-capture`, only when the shared game-capture hook check passes. Built with an empty
  `COMPAT_URL`, because OBS Studio 33.0.3's win-capture ignores `ENABLE_COMPAT_UPDATES=OFF` and
  would otherwise fetch its compatibility list from obsproject.com on every load. It uses the list
  bundled in its `data` folder.
- Optional, from Spindle Studio's own `spindle-plugins\` folder only: `tonearm` (built by
  `scripts/build-tonearm.ps1`; see below)
- Renderer: `libobs-d3d11`. Helper programs: `obs-ffmpeg-mux`, `obs-nvenc-test`, `obs-x264-test`,
  `obs-amf-test`, and the 32- and 64-bit `graphics-hook`, `get-graphics-offsets` and
  `inject-helper`

Never loaded: `obs-websocket`, `obs-webrtc`, `obs-vst`, `frontend-tools`, `obs-scripting`,
`decklink`, `aja`, `vlc-video` and the remaining upstream plugins.

## Stage 2 additions

| Dependency | Version | Licence | How it is used |
| --- | --- | --- | --- |
| Qt Network (from obs-deps-qt6) | 6.11.1 | as Qt above | HTTPS to `id.twitch.tv` and `api.twitch.tv`; TLS through Qt's Schannel backend plugin, which the build copies |
| Tonearm | 0.4.2, built from the owner's checkout (the commit is recorded in `spindle-plugins\tonearm.json`) | GPL-2.0-or-later | Separate project, not vendored. `scripts/build-tonearm.ps1` builds it against this libobs; its `LICENSE` and `NOTICE.md` are copied next to its data |
| Windows Runtime (`windowsapp`) | Windows SDK 10.0.26100.0 | system library | Windows media session (now playing) through C++/WinRT headers from the SDK |
| SQLite (`winsqlite3`) | the copy that ships with Windows | system library (public domain) | Reading Spindle's `requests.db` read-only |
| Windows Credential Manager (`advapi32`) | system | system library | Stream keys and Twitch tokens |

No new third-party source code is vendored in Stage 2. The QA script uses FFmpeg and ffprobe from
the machine (`Gyan.FFmpeg.Essentials` via WinGet); they are test tools, not part of the build.

Keeping unused plugins off disk entirely would mean configuring upstream with them disabled
(`ENABLE_BROWSER=OFF` and similar). That changes the compiled-in module list, so it is planned as
release-packaging work and needs its own QA run (see [ROADMAP.md](ROADMAP.md)).

## Updating a dependency

1. Move the submodule to a new upstream **tag**, never a branch:
   `git -C upstream/obs-studio fetch --depth 1 origin tag <tag>`, check out the tag, then commit the
   new submodule commit.
2. The prebuilt packages and their checksums come with the new tag's `CMakePresets.json`. Update the
   tables above from it.
3. Re-run `scripts/build.ps1 -Reconfigure` and the full `scripts/run-qa.ps1`, and record the result
   in the test report before merging.
