# Licence and attributions

## Spindle Studio

- Spindle Studio links libobs, the OBS Studio frontend API and the OBS Studio properties view, so
  the program as a whole is distributed under the **GNU General Public License, version 2 or (at
  your option) any later version**. The full text is in [GPL-2.0.txt](GPL-2.0.txt).
- Anyone who receives a Spindle Studio binary is entitled to its complete corresponding source:
  this repository at the matching commit, the pinned OBS Studio submodule, and the build scripts
  in `scripts/` and `cmake/`.
- Spindle Studio cannot be distributed as closed source.

Spindle Studio is an independent project. It is **not affiliated with, endorsed by or sponsored
by** the OBS Project, Streamlabs, Streamer.bot, Twitch or NVIDIA. "OBS Studio" is used only to
identify the upstream code and file formats that Spindle Studio builds on and imports.

## Upstream code built into Spindle Studio

| Component | Version | Licence | Source |
| --- | --- | --- | --- |
| OBS Studio: libobs, frontend API, properties view, plugins | 33.0.3 (`f2aa9ce`) | GPL-2.0-or-later | <https://github.com/obsproject/obs-studio> (submodule at `upstream/obs-studio`) |

The OBS Studio submodule is unmodified. Spindle Studio adds its application through a CMake
project include (`cmake/spindle-inject.cmake`) instead of patching upstream files.

## Libraries in a Windows build

The OBS Project's prebuilt dependency packages (`obs-deps 2026-10-23`, `obs-deps-qt6 2026-10-23`)
are downloaded by the upstream build. They are not stored in this repository. Libraries found in
the build output:

| Library | Licence (as published by its project) |
| --- | --- |
| Qt 6.11.1: Core, Gui, Widgets, Svg, Network, Xml | LGPL-3.0 (used through dynamic linking) |
| FFmpeg (avcodec, avformat, avutil, swscale, swresample) | LGPL-2.1-or-later or GPL-2.0-or-later, depending on configuration |
| x264 | GPL-2.0-or-later |
| libcurl | curl licence (MIT-style) |
| librist | BSD-2-Clause |
| SRT | MPL-2.0 |
| zlib | zlib licence |
| LuaJIT | MIT |
| w32-pthreads (built from OBS Studio's `deps/`) | LGPL-2.1-or-later |
| nv-codec-headers (`ffnvcodec`, from obs-deps; used by `obs-nvenc`) | MIT |

- The obs-deps packages are built by the OBS Project from the scripts at
  <https://github.com/obsproject/obs-deps>, which hold each library's exact version and licence
  files.
- A binary release must include those licence texts. Collecting them automatically into the
  package is listed in [ROADMAP.md](../docs/ROADMAP.md) under Releases.
- The Chromium Embedded Framework (CEF) is downloaded by the upstream configure step. Spindle
  Studio does not load `obs-browser` in Stage 1, so it should not ship CEF until browser sources
  are supported.

## Spindle Studio's own assets

| Asset | Origin |
| --- | --- |
| `app/resources/spindle-studio.ico`, `res/images/spindle-mark.png` | Original Spindle Studio mark |
| `res/images/help.svg`, `help_light.svg` | Original line icons drawn for this project |
| Test card, 1 kHz test tone | Generated at run time by `app/src/core/TestMedia.hpp`; no external media. The BRB scene uses a colour source and a text source |
| `tests/fixtures/obs-config` | Synthetic OBS configuration written for testing. Its "secrets" are obvious placeholders, not credentials |
| `docs/screenshots`, `docs/evidence` | Captured from Spindle Studio running against the synthetic fixture |

No third-party game, music or brand assets are included.
