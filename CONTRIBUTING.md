# Contributing

## Branches

- **`main`** holds approved stable releases only. Changes reach it by merging `develop` after
  review and the owner's approval, never by direct commits.
- **`develop`** is where work happens. Larger pieces of work can use short-lived branches cut from
  `develop` (for example `stage-2/twitch-broker`) and merged back after review.
- No tag, GitHub release or installer is published without the owner's explicit approval.

## Licence

Spindle Studio is GPL-2.0-or-later (see [LICENSE](LICENSE) and [NOTICE](NOTICE)). By
contributing, you agree that your contribution is released under the same licence.

- Start every new source file with `// SPDX-License-Identifier: GPL-2.0-or-later` (`#` in CMake,
  PowerShell and Python).
- If code is adapted from OBS Studio or another project, say so in the file header (project, file,
  licence) and add it to [NOTICE](NOTICE).
- Code under a licence that is incompatible with GPL-2.0-or-later cannot be added.

## Never commit

The `.gitignore` covers these, but check `git status` and `git diff --cached` before every commit:

- **Credentials**: stream keys, OAuth tokens, client secrets, passwords, cookies, `.env` files,
  certificates and private keys.
- **Personal configurations**: any real OBS Studio or Spindle Studio profile, scene collection,
  `service.json`, or a copy of `%APPDATA%\obs-studio`. Tests use the synthetic fixture in
  `tests/fixtures/obs-config`, whose "secrets" are obvious placeholders.
- **Personal data**: user names in paths (`C:\Users\<name>\…`), e-mail addresses, private media.
  Run QA with neutral output paths (for example `-OutRoot C:\SpindleQA`) before you copy
  evidence into `docs/`.
- **Build output and caches**: `build/`, `upstream/obs-studio/.deps`, CMake caches, compiled
  binaries (`.exe`, `.dll`, `.pdb`, `.lib`), archives and installers.
- **Recordings** and other large media, except small screenshots and evidence in `docs/`.
- **Third-party assets** (game, music, brand or font files) without written permission.

A quick check of what is staged:

```powershell
git diff --cached --stat
```

```powershell
git grep --cached -n -i -E "stream[_-]?key|oauth:|client_secret|password|C:\\Users\\"
```

The second command should find nothing except the fixture placeholders and documentation text.

## Changes

- The `upstream/obs-studio` submodule stays unmodified and pinned to a release tag. Spindle Studio
  code goes in `app/` and joins the upstream build through `cmake/spindle-inject.cmake`.
- Real-time paths (render, audio, encoder callbacks) get no locks held across UI work, no
  unbounded queues and no routine GPU readback. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).
- Build with `scripts/build.ps1` and run `scripts/run-qa.ps1` before asking for review. Record what
  was tested, and what was not, in [docs/TEST_REPORT.md](docs/TEST_REPORT.md).
- Commit messages say what changed and why. One topic per commit.
