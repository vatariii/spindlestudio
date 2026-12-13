# Third-party components and licences

## Spindle Studio

- Spindle Studio links libobs, the OBS Studio frontend API and the OBS Studio properties view, so
  the program as a whole is distributed under the **GNU General Public License, version 2 or (at
  your option) any later version**.
  - The full text is in [LICENSE](../LICENSE).
  - Copyright and upstream attribution are in [NOTICE](../NOTICE).
  - Every source file carries `SPDX-License-Identifier: GPL-2.0-or-later`.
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

## Separate projects Spindle Studio builds against or reads

| Project | Licence | Relationship |
| --- | --- | --- |
| Tonearm | GPL-2.0-or-later | Built from its own repository by `scripts/build-tonearm.ps1` and loaded as a libobs module from `spindle-plugins\`. Not vendored; its licence files travel with the built module |
| Spindle | the Spindle project's own licence | Its request database is read read-only. No Spindle code is included |

## Libraries in a Windows build

The OBS Project's prebuilt dependency packages (`obs-deps 2026-10-23`, `obs-deps-qt6 2026-10-23`)
are downloaded and checksum-verified by the upstream build; they are not stored in this
repository. Versions and SHA-256 checksums: [docs/DEPENDENCIES.md](../docs/DEPENDENCIES.md).
Shared libraries in the build output:

| Library | Licence (as published by its project) |
| --- | --- |
| Qt 6.11.1: Core, Gui, Widgets, Svg, Network, Xml | Qt open-source licence: LGPL-3.0, GPL-2.0 or GPL-3.0. The obs-deps package ships the GPL-2.0 text, which matches Spindle Studio's licence. Linked dynamically |
| FFmpeg n8.1.2 (avcodec, avdevice, avfilter, avformat, avutil, swresample, swscale) | GPL-2.0-or-later as built by obs-deps (the package ships `COPYING.GPLv2`) |
| x264 (build 164) | GPL-2.0-or-later |
| libcurl 8.12.1 | curl licence (MIT-style) |
| librist | BSD-2-Clause |
| SRT 1.5.2 | MPL-2.0 |
| libdatachannel | MPL-2.0 (used by `obs-webrtc`, which Spindle Studio does not load) |
| zlib 1.3.1 | zlib licence |
| LuaJIT | MIT (used by `obs-scripting`, which Spindle Studio does not load) |
| w32-pthreads (built from OBS Studio's `deps/`) | LGPL-2.1-or-later |
| nv-codec-headers (`ffnvcodec`, headers only; used by `obs-nvenc`) | MIT |

FFmpeg in obs-deps is linked with further codec libraries (for example aom, SVT-AV1, libvpx,
Opus, LAME and mbedTLS). Each one's licence file is in the package's `licenses/` folder
(`upstream/obs-studio/.deps/obs-deps-2026-10-23-x64/licenses` after a configure).

- A binary release must ship those licence texts and the `licenses/qt6` folder from the Qt
  package. Collecting them automatically into the package is listed in
  [ROADMAP.md](../docs/ROADMAP.md) under Releases.
- The build output contains every plugin the upstream configure enables, because libobs 33
  needs them on disk. Spindle Studio loads only its allowlist. A release should be configured
  without the unused plugins (see [DEPENDENCIES.md](../docs/DEPENDENCIES.md)), so it does not ship
  their code or libraries.
- The Chromium Embedded Framework (CEF) is downloaded by the upstream configure step for
  `obs-browser`. Spindle Studio does not load `obs-browser` in Stage 1, so a release should not
  ship CEF until browser sources are supported.

## Spindle Studio's own assets

| Asset | Origin |
| --- | --- |
| `app/resources/spindle-studio.ico`, `res/images/spindle-mark.png` | Original Spindle Studio mark |
| `res/images/help.svg`, `help_light.svg` | Original line icons drawn for this project |
| Test card, 1 kHz test tone | Generated at run time by `app/src/core/TestMedia.hpp`; no external media. The BRB scene uses a colour source and a text source |
| `tests/fixtures/obs-config` | Synthetic OBS configuration written for testing. Its "secrets" are obvious placeholders, not credentials |
| `docs/screenshots`, `docs/evidence` | Captured from Spindle Studio running against the synthetic fixture |

No third-party game, music or brand assets are included.
