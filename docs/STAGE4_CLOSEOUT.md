# Stage 4 closeout: audit corrections, optimisation and release candidate

Spindle Studio 0.4.0 on `develop`, local commits `684f884` to `21dae18`, and one later commit that records the re-audit export
in this file, on top of the Stage 3
closeout `803e44e`. Nothing is pushed. `main` (`4197ee5`) is unchanged; there is no tag, release,
installer or public build.

Every finding, with where it was, how it was shown, the decision, the commit, the regression and
its status, is in the register: [STAGE4_FINDINGS.md](STAGE4_FINDINGS.md). This document gives the
dispositions, the gates, the measurements and what is left for the owner.

Status words: **PASS** (verified by a test that can fail) · **FIXTURE** (verified against a test
double, not the real service) · **CODE REVIEW** (no test exercises it) · **BLOCKED** (needs the
owner, a machine or an account this work does not have) · **DEFERRED** · **FAIL** · **DOCUMENTED**
(a known limit, not changed).

## Hand-off summary

| Group | Items |
|---|---|
| Fixed and verified | F-01, F-02, F-04, F-06, F-07, F-08, F-10, F-11, F-12, F-15, F-17, F-19, F-20, F-21, F-22, F-23, F-25, F-26, F-27, F-28; F-03, F-05 and F-18 with the parts noted below; S4-01 to S4-04, S4-07 to S4-26, S4-29, S4-30 (the minimized-window part), S4-31 (the soak harness: lag and skipped frames); the coverage findings marked verified in the register; RV-1 to RV-11, RV-13, RV-14 |
| Fixture only | F-09, F-13, F-14 (client ID), F-24; the stream case of F-03; MUS-4 (the test owner) |
| Code review only | the cross-account case of F-05; AUT-4, AUT-5, AST-2; TWI-1 (self-test); RV-6's skip path |
| Blocked (owner) | A01 in full: real Twitch sign-in and EventSub, real capture and audio hardware, the owner's collection and star transition, live Spindle delivery, a public broadcast |
| Blocked (machine) | clean virtual machine, installer, upgrade and rollback tests (no VM, no installer toolchain); code signing (no certificate) |
| Deferred | A04 companion work: SPD-4 to SPD-7, TNK-1 to TNK-6, MUS-4 against the real Spindle |
| Failed, kept as evidence | the 240-minute soak, log 530: private memory, process family memory and handle growth (S4-31); log 509, the first full soak (lag, skips and memory, with the old harness); log 415 run 1 (S4-27); log 504 run 2 (S4-06); log 458 (the first UIA-1 tooltip check, a QA fault); the Stage 3 60-minute soak (see the QAL-3 erratum) |
| Documented, not changed | S4-05, S4-06, S4-27, S4-28; the visible-preview part of S4-30; O-5, O-6; TWI-3; QAX-8; QA4-15, 18, 20, 22; RV-15 to RV-18; the residual risks below |

## Gates

| Gate | Result | Why |
|---|---|---|
| Engineering | **FAIL** | all P0 and P1 findings fixed with tests; full regression PASS except one alert timing run (S4-06, kept as a failure); bench W1 and W2 PASS, W3 FAIL on render time only (S4-30); soak FAIL on private memory, process family memory and handle growth (S4-31), PASS on lag, skips, drops, recording and heat; owner items blocked, not passed |
| Personal daily driver | **BLOCKED** | needs the owner's real capture, audio routing, current collection, Twitch sign-in, live Spindle and one approved broadcast (A01, the sequence in 06) |
| Public release | **BLOCKED** | personal gate; clean VM, installer, upgrade and rollback; code signing; an independent re-audit; the owner's approval to merge, tag and publish |

## Audit findings F-01 to F-28

| ID | Sev | Finding | Commit | Status |
|---|---|---|---|---|
| F-01 | P0 | logging blocked libobs threads | `6fd6111` | PASS |
| F-02 | P0 | HealthMonitor destroyed a running thread | `6fd6111` | PASS (residual: a 5 s wait, see below) |
| F-03 | P0 | callbacks, blocking connections and shutdown waits | several | PASS; the stream case FIXTURE |
| F-04 | P0 | diagnostics leaked URL credentials and encoder secrets | `6fd6111` | PASS |
| F-05 | P0 | Spindle control pipe: impersonation and endless retries | `3388cf9` | PASS; the cross-account case CODE REVIEW |
| F-06 | P1 | overlay messages lost while the page loads | `56da29c` | PASS |
| F-07 | P1 | overlay queue blocked behind avatar downloads | `56da29c` | PASS |
| F-08 | P1 | alert first-play dropout and audio skew; fader overwrite | several | PASS |
| F-09 | P1 | Twitch 429 handling and EventSub subscription bursts | `4d9e65a` | FIXTURE |
| F-10 | P1 | Spindle control lease, handshake timeout and oversized frames | `3388cf9` | PASS |
| F-11 | P1 | overlapping temporary visibility in automation | several | PASS |
| F-12 | P1 | cooldown spent before acceptance; full clear at 5,000 users | `0457619` | PASS |
| F-13 | P1 | reward refresh failures and missed earlier redemptions | `0457619` | FIXTURE |
| F-14 | P1 | token refresh used the wrong client ID; token clearing | `4d9e65a` | FIXTURE for the client ID; token wiping limited (TWI-3) |
| F-15 | P1 | recording with no free space; wrong message on collection switch | `240a7e2` | PASS |
| F-16 | P1 | stale stage, version and CEF licensing | `684f884` | PASS (clean build below); packaging terms A04 |
| F-17 | P2 | GPU counters queried all the time | `6fd6111` | PASS |
| F-18 | P2 | slow work on the UI thread | several | PASS (two residuals documented) |
| F-19 | P2 | Settings side cards clipped | `1965291` | PASS |
| F-20 | P2 | Broadcast duplicate scene name and clipped canvas readout | `dbb9498` | PASS |
| F-21 | P2 | Insights render time disagreed with the status strip | `1965291` | PASS |
| F-22 | P2 | chat clear signalled per row; mentions matched substrings | `fdbeb34` | PASS |
| F-23 | P2 | Alerts and Music pages overflowed vertically | several | PASS |
| F-24 | P2 | unbounded Twitch replies; WebSocket header overwrite | `4d9e65a` | FIXTURE |
| F-25 | P3 | onboarding offered a "test workspace" | several | PASS |
| F-26 | P3 | coalesced automation counts lost on restart | several | PASS |
| F-27 | P3 | overlay page transform saw commented-out scripts | `56da29c`, `26bda5e`, `fb68b23` | PASS (MUS-5, RV-1) |
| F-28 | P3 | stale contract version comment | `240a7e2` | PASS |

Every audit finding was checked in the code before it was changed; none was taken on the audit's
word. The register gives each one's audited location (path:line at `803e44e`) and reproduction.

## A01 to A05

| Item | Result | Notes |
|---|---|---|
| A01 owner-gated validation | **BLOCKED** | nothing here signs in to Twitch, captures a game, touches the owner's collection, delivers a real song request or broadcasts. The order of steps and what each must show is the owner checklist below |
| A02 soak and OBS comparison | **FAIL** (partial) | soak: lag, skips, drops, recording PASS; memory and handle growth FAIL (S4-31). Comparison: W1, W2 PASS; W3 render FAIL (S4-30). See [Comparison with OBS Studio](#comparison-with-obs-studio) and [Soak](#soak) |
| A03 workstation features | **PASS** (local) | Studio Mode, sync offset, mono and balance, the Flow editor, scene cards and relink, Chat quick actions, Activity, global hotkeys and the layout matrix at 100, 125 and 150 % (`s4studio`, `s4audioprops`, `s4flow`, `s4scenes`, `s4chat`, `s4activity`, `s4hotkeys`, `s4layout`) |
| A04 companions, installer, licensing, signing | **DEFERRED / BLOCKED** | companion repositories were read, not changed (SPD, TNK items handed over); licence inventory PASS on a clean build; installer, clean VM, upgrade and rollback BLOCKED (no VM, no installer toolchain); unsigned (no certificate) |
| A05 full source coverage | **PASS** | all 272 source files read in full by independent read-only reviewers in two rounds, then the fixes reviewed in a third; new bugs carry their own IDs (ENG, UIA, UIB, UIC, QAL, QA4, SPD, TNK, COR, MUS, TWI, AUT, AST, QAX, RV). Manifest: [evidence/stage4/coverage-manifest.md](evidence/stage4/coverage-manifest.md). Upstream OBS Studio is excluded except where Studio calls it; the companions were reviewed for their contract with Studio |

## Regression

The full regression ran on build `2773d99` (QA build 493), prefix `s4-f1`, each part in its own
isolated folder under `C:\SpindleQA`.

| Log | Part | Result |
|---|---|---|
| 494 | Stage 4 checks (20 steps, file checks) | 20 of 20 PASS |
| 495, 496 | Stage 4 layout at 125 and 150 % | 4 of 4 PASS each |
| 497 | star transition fixture | PASS |
| 498 | focus and activation (no window takes focus) | 15 of 15 PASS |
| 499 | Stage 3 checks at 150 % | 6 of 6 PASS |
| 500 | Stage 2 checks | 25 PASS, 1 planned skip (browser source with no URL given); stream, VOD track and AV1 recording OK |
| 501 | Stage 1 checks | 12 of 12 PASS |
| 502 | scale matrix | PASS |
| 503 | chat stall | PASS |
| 504 | alert timing under 28 busy threads, two runs of two | **FAIL**: run 2 median 25.8 ms against 25 ms (S4-06); the other steps PASS |
| 505 | Twitch fixtures | 3 of 3 PASS |
| 506 | alert timing under load, the same command again | 4 of 4 PASS |

Log 504 is kept as a failure; the gate was not changed. New checks in this round: `s4minimize`
(S4-30) and the output state at the stop in `s4studio` (S4-29).

## Comparison with OBS Studio

Log 507, build `2773d99`, against OBS Studio 33.0.3 built from the same pinned source and run
portable. Five passes in a random order (seed 20261216), 10 measured minutes a run after 2 minutes
of warm-up, 2 minutes of rest between runs. Full report and method:
[evidence/stage4/bench-final.md](evidence/stage4/bench-final.md).

| Workload | Render ms, Studio / OBS (median) | Lagged, worst run | Dropped | Private MB, Studio / OBS | Gates |
|---|---|---|---|---|---|
| W1 card, tone, stream and AV1 recording | 0.542 / 0.515 | 0.000 % | 0 | 1084 / 1021 (+6.2 %) | 6 of 6 PASS |
| W2 W1 plus clips, overlay, Tonearm, alerts | 1.733 / 1.719 | 0.003 % | 0 | 2134 / 2002 (+6.6 %) | 6 of 6 PASS |
| W3 W2 with the GPU kept about 85 % busy | 5.061 / 3.708 | 0.008 % | 0 | 2145 / 2003 (+7.0 %) | 5 PASS, render **FAIL** |

All 30 recordings decode without an error. The W3 render gate (OBS + 0.5 ms) fails by 0.85 ms.
The whole difference is in drawing the preview (`render_displays` p99 8.7 against 4.3 ms), which
under a saturated GPU waits for the GPU to present (S4-30). Studio keeps its preview at 60
frames a second rather than throttling it to pass the gate; minimizing Studio now stops the
preview, as it does in OBS Studio. Output was not affected.

The owner-file guard reported that the installed OBS Studio's profile and scene files changed
during the run. Its own logs show it started outside the bench three times between 03:18 and
03:35 (not portable, no arguments); the bench starts only its portable copy and wrote nothing
there. One measured run overlapped (W2 Studio pass 2, its last 4 minutes); W2 passes with it.

The first full comparison (log 478) stopped when a game started and is kept as evidence; the
diagnostic runs that traced S4-30 are listed in its register entry.

## Soak

Log 530, build `52d1136` (QA build 528, not dirty), 240 minutes in `C:\SpindleQA\s4-soak-final4`.
The workload ran the whole time:
- **Outputs:** the studio preset at 2560 x 1440, 60 fps, streaming NVENC H.264 1080p60 to a local
  RTMP listener and recording NVENC AV1 to Hybrid MP4.
- **GPU load:** the QA load tool kept the GPU about 76 % busy (mean; it was calibrated for 85 %).
- **Events:** chat at ten messages a second, two other events a second, moderation, and an alert
  every 15 s.
- **Automation:** armed against a fixture.
- **UI and overlay:** a scene switch every minute and a page change every 20 s. The Liquid Glass
  overlay was on program, with a reload every ten minutes.

The gates are computed after a 30-minute warm-up.

| Gate | Result | Value (limit) |
|---|---|---|
| Render lag | PASS | 0.001 % (0.1 %); 9 lagged frames of 864,000 |
| Encode skips | PASS | 0.001 % (0.1 %) |
| Network drops | PASS | 0 dropped, 0 reconnects |
| Recording | PASS | 240 min AV1 2560 x 1440 60 fps, three AAC tracks, 0 demux errors, 0 errors in six sampled decodes |
| GDI, USER objects | PASS | 0.000 and 0.021 a minute (0.1) |
| Private memory | **FAIL** | +0.221 MB/min, 95 % upper bound 0.229 (0.05, upper 0.08) |
| Process family memory (without the QA listener) | **FAIL** | +0.466 MB/min, upper 0.601 (0.05, upper 0.08) |
| Handles | **FAIL** | +0.302 a minute, upper 0.374 (0.1) |
| Heat guard, functional checks, full length, exit | PASS | 73 °C maximum, 957 of 957 temperature readings valid |
| Owner files unchanged | not met, not caused by the soak | see below |

**Lag and skipped frames are fixed.** The first full soak (log 509) failed render lag with 1,327
lagged frames and encode skips with 1,471. The soak harness caused them (S4-31): it walked every
process heap under its lock every 10 s, and each walk took up to about 116 ms.

**Memory and handles still fail.** The growth is fastest at the start and slows down:

- **Private memory:** 1242 MB at the start and 1440 MB at minute 30. After that it grew 0.30
  MB/min from minute 60 to 120, and 0.19 MB/min from minute 120 to 215.
- **Handles:** reached about 5,050 by minute 30. They grew 1.2 a minute from minute 60 to 120,
  and 0.06 a minute from minute 120 to 215.

Bounded models, libobs allocations, threads, widgets and the working set were flat or falling.

The investigation (S4-31) ruled out the following causes:
- a per-event leak in any chat, alert or automation consumer;
- the alert media path;
- libobs's async frame cache.

It did not find one leaking allocation site. A heap census showed the growth spread over many
block sizes. Naming the allocating code would need a heap trace (UMDH with gflags, or a WPR heap
trace), and both need administrator rights: that is an owner decision. The gates were not changed.

**Owner-file guard:** the installed OBS Studio's scene collection (`Untitled.json` and its `.bak`)
changed. Its own logs show two normal starts (not portable) at 02:47 and 02:57, outside the soak.
The soak runs only Studio from its QA build folder. The overlap was the run's last 23 minutes.
Without them, the memory slope is 0.226 MB/min, so the verdict is the same.

**Earlier runs, kept as evidence:**

- **Log 508:** stopped by a Windows Update restart at 66 minutes.
- **Log 509:** the full run that failed lag, skips and memory with the old harness.
- **Logs 512 to 526:** the diagnostic runs. 514 and 517 were stopped early, the first for the
  owner's gaming and the second by a power-off.
- **Log 529:** a run of the final build stopped at 84 minutes for the owner's gaming. It showed 0
  lagged frames and private memory growing 0.44 MB/min.

### Erratum to the Stage 3 closeout (QAL-3)

The Stage 3 closeout said the 60-minute creator soak failed "under the earlier rule" and that the
2-hour run passes the new one. Recomputed from the committed samples with the rule in the code,
the 60-minute run also fails the newer rule (11.0 MB, 0.57 MB/min against 12 MB and 0.5 MB/min),
and the 2-hour run passes only under the newer rule (7.9 MB, 0.19 MB/min). Private memory after
minute 70 ranged 418.6 to 444.9 MB, not 425 to 441. The Stage 3 document is kept as it was.

## Clean build, version and licences

An offline clone of `7aceba4`, the last commit that changed code, built with no errors and no C4
warnings (log 531). The clone included every submodule level from the local pinned checkout, and
the hash-pinned dependency packages were copied, so nothing was downloaded. The exe reports
FileVersion and ProductVersion 0.4.0 and build `7aceba4`, not dirty. On that build `s4switches`
and `s4quiet` passed (log 532). The licence inventory (log 533) mapped every loaded module and
every shipped binary to a component listed in `LICENSES/THIRD_PARTY.md`:

| Component | Loaded modules | Binaries in the build output | In THIRD_PARTY.md |
|---|---:|---:|---|
| Spindle Studio | 1 | 1 | yes |
| Qt | 7 | 19 | yes |
| FFmpeg | 7 | 7 | yes |
| x264 | 1 | 1 | yes |
| libcurl | 1 | 1 | yes |
| librist | 1 | 1 | yes |
| SRT | 1 | 1 | yes |
| zlib | 1 | 1 | yes |
| w32-pthreads | 1 | 1 | yes |
| libdatachannel | 0 | 1 | yes |
| LuaJIT | 0 | 1 | yes |
| dxil.dll (Microsoft, bundled with CEF) | 1 | 1 | yes |
| Chromium Embedded Framework | 5 | 5 | yes |
| OBS Studio | 20 | 43 | yes |

Windows' own modules loaded (not shipped): obs-browser-page.exe 77, spindle-studio.exe 155.

This is not a clean-machine check: the toolchain, Qt and the dependency cache are this
workstation's. A clean virtual machine run is BLOCKED.

## Release candidate package

Built from the clean clone of `7aceba4` (log 534). It is **unsigned**, there is no installer, and
it is not published, tagged or uploaded. The archives stay on this computer under `C:\SpindleQA\rc`.
The inventory lists every file in every archive with its size and SHA-256, and the commits of
every submodule: [evidence/stage4/rc1/rc-inventory.md](evidence/stage4/rc1/rc-inventory.md)
(checksums in `SHA256SUMS.txt`).

| Archive | Files | Size | SHA-256 |
|---|---:|---:|---|
| `spindle-studio-0.4.0-7aceba4-win64-unsigned.zip` (program, no symbols) | 1976 | 215.3 MB | `b5b04dc68e6d21fbe93aa407009f90ecc251f409c7e3fb84b3ae2bcd4d4775f4` |
| `spindle-studio-0.4.0-7aceba4-win64-symbols.zip` (`.pdb` files) | 45 | 105.2 MB | `21a33a64208d0c41f2ce824f485156de453740374b8894920d6622def7e59b6b` |
| `spindle-studio-0.4.0-7aceba4-source.zip` (corresponding source, every submodule) | 6015 | 31.9 MB | `2a08398db5041ec2f4d37de417f76d39fe3e88f77ff94fc603d346b4c2ecdf2a` |

**Private-string scan.** The scan checks every packaged file for this computer's user name and
host name, the owner's email address, the game's name and the owner's private folders. It
matched 21 files, and none of the matches is this computer's or the owner's data:

- **18 upstream third-party files.** Chromium's locale strings, `libcef.dll` and OBS Studio's
  `AUTHORS` (a contributor's name) contain an ordinary English word that is also this computer's
  host name. OBS Studio's game-capture compatibility list names the game; it appears twice, once
  in the program and once in the source.
- **2 of Studio's own documents.** `STAGE2_CLOSEOUT.md` and `STAGE3_CLOSEOUT.md` name the game in
  their owner-capture steps. Both are already on `origin/develop` from earlier stages. Rewording
  them is the owner's decision, because earlier closeouts are kept as they were.

**Not done:**
- **Signing:** BLOCKED. There is no code-signing certificate, and the package does not claim to be
  signed.
- **Installer, clean virtual machine, upgrade and rollback:** BLOCKED, for lack of a VM and an
  installer toolchain.
- **`dxil.dll` redistribution terms:** need the owner's review before any public package.

## Screenshot atlas

35 screenshots from the final regression (build `2773d99`) at 100, 125 and 150 % scale:
[screenshots/stage4/README.md](screenshots/stage4/README.md), with each image's caption, scale,
size, fixture and SHA-256 in `captions.json`. Every image was reviewed by eye. They show only the
isolated QA profile: generated test card and tone, test chat lines, QA rules and media. No owner
media, account, key or private overlay appears; the chat overlay preview is shown empty.

## Independent re-audit export

Prepared on this computer for a second, independent Gemini audit (log 535). It is **not sent**,
and no re-audit is claimed. It sits under `C:\SpindleQA\gemini-s4-export`, with a `SHA256SUMS.txt`
covering every attachment.

- **Scope:** Studio at `21dae18` (every committed source, script, QA and document file: 342 files
  in 48 numbered bundles of whole files, each line carrying its path and line number), and the
  files the Spindle `feature/studio-control` branch changes against its merge base with `main`.
  Upstream OBS Studio (an unmodified pinned submodule), Tonearm and Kerlo (unchanged since the
  first audit), build output and owner data are left out; the manifest names all 163 exclusions
  and why.
- **Batches:** 8, none over ten attachments. The first holds the re-audit prompt as a PDF with the
  35-screenshot atlas, and notes that summarise what changed since `803e44e`, the comparison and
  the soak, without asking the auditor to take any of it on trust. The last holds the manifest
  and the log 530 soak analysis.
- **Checks:** the private-string scan finds nothing in the export beyond the redaction rule's own
  placeholder for a user-name path. `twitch-auth.js` is not in the export.
- **Difference from the final commit:** the commit after `21dae18` changes only this closeout:
  this section, the commit range in the first paragraph and three owner checklist items (9 to
  11). No code or other document changes.

## Residual risks

Each is in the register with its evidence. Apart from S4-31's memory and handle growth and S4-30's
render time, which fail their gates, none of them fails a gate.

**Product**

- **S4-31:** under the soak workload, private memory grows about 0.2 MB/min and handles about
  0.3 a minute after warm-up. The browser processes grow about 0.47 MB/min. The growth slows over
  the run (private memory 0.30 MB/min in the second hour, 0.19 MB/min in the third), and no
  single leak site was found. After warm-up, a four-hour evening adds about 50 MB to
  Studio's process. A heap trace needs administrator rights and the owner's approval.
- **F-02:** on quit, a GPU sampler thread that does not stop within 5 s is left to finish on its
  own. It is never destroyed, and a warning is logged.
- **F-07:** a chat message whose picture is slow appears without it for up to 1.5 s, and the
  picture is added when it arrives.
- **F-11:** `restoreOne` compares the current visibility with the remembered state. If a user
  changes a source and changes it back inside one temporary-visibility window, the timer still
  restores it (an ABA case).
- **F-14, TWI-3:** signing out removes the stored tokens, but copies held in memory by live
  requests are not zeroed.
- **F-16:** the redistribution terms of `dxil.dll` need the owner's review before any public
  package.
- **F-18, O-6:** `scan()` reads `script.js` on the UI thread once per change.
  `AssetLibrary::relinkFolder` checks files on the UI thread after the user accepts a relink.
- **S4-05, S4-27:** under CPU saturation (28 busy threads) libobs can raise audio buffering by
  more than Studio's 64 ms floor. In one of ten loaded tone runs it added 106 ms, and in three an
  item started one audio packet (21 ms) late. This is upstream behaviour, and no unloaded run has
  shown it.
- **S4-06:** an alert run can miss the 25 ms median timing gate when one baseline segment drifts
  by one frame. It happened in log 260 (26.4 ms) and once in the final regression (log 504, 28
  busy threads: 25.8 ms, 1 of 8 loaded runs). The alerts themselves sat where they do in passing
  runs. The gate is unchanged, and log 504 is kept as a failure.
- **S4-30, visible preview:** with the GPU saturated by another program, drawing Studio's preview
  costs 2.4 to 3.2 ms of render time a frame, where OBS Studio's preview cost 0.002 to 1.13 ms
  in the same workload. Both create and draw the display the same way, and Studio's preview is
  the smaller one. Output was not affected (0 lagged frames). Studio does not throttle its preview
  to pass the comparison gate. A minimized Studio no longer draws its preview at all.
- **Browser sources:** Studio turns off Chromium's background services (S4-23). Two kinds of
  request remain:
  - Chromium still asks for its list of signed-in accounts (`ListAccounts`). The request goes to
    a local port that is blocked, so nothing leaves the computer.
  - Windows proxy discovery (`wpad`) can still look for a proxy on the local network.

  `SPINDLE_STUDIO_CHROMIUM_BACKGROUND_NETWORKING=1` restores Chromium's defaults. When Studio is
  started under a debugger, it does not relaunch to apply the switches.
- **RV-15:** global hotkeys on Ctrl or Ctrl+Shift with a navigation key are now refused, including
  existing bindings, and Settings › Hotkeys says why. This is a behaviour change, noted in
  `CHANGES.md`.
- **RV-16:** a refused `--qa` start is reported only on standard error and by exit code 2.
- **Groups:** `clearSelectionFlags` clears the selection on a scene's direct items, not on items
  inside groups.
- **O-5:** `obs_source_update` defers video source updates to the graphics thread. The cost moves
  there; stress recordings dropped no frames.

**QA and measurement**

- **S4-28:** the steady-tone analysis can show 2 to 3 ms dips where a burst ends. This comes from
  its own low-pass filter, and the gate (5 ms) is unchanged.
- **QAL-9 (part):** `1dd0536` tightened the audio, VOD and health checks. Still looser than their
  names suggest:
  - the media checks (looping and alpha);
  - the screen checks, which run without a fixture.
- **QA4-15:** the soak's autocorrelation allowance spans 1 to 2 minutes, but the workload repeats
  every 5 and 30 minutes, so the upper confidence bound may be too narrow.
- **QA4-18, QAX-8:** the opt-in graphics-thread sampler unwinds a suspended thread's stack and
  could deadlock. No gate uses it.
- **QA4-20:** the F-27 "head in a comment" case measures from the commented-out `<head>`.
- **QA4-22:** in the comparison, Studio's global audio devices are muted but still capture. Stock
  OBS Studio has none.
- **QAX-5:** the Spindle control check probes the production pipe without connecting. A Spindle
  that starts between the probe and the check could still be reached.
- **Owner-file guard:** a guarded folder must contain at least one file to be checked.
- **RV-17:** the AUT-1 and AUT-6 results are recorded under the F-11 and F-12 step names.
- **RV-18:** the Stage 2 recording check depends on the installed ffmpeg's output format.

**Companions (A04)**

- SPD-4 to SPD-7 (Spindle server), TNK-1 to TNK-6 (Tonearm and Kerlo) and MUS-4 against the real
  Spindle owner are handed over. The companion repositories were read, not changed.

## Owner checklist

These steps need the owner. Each external write or irreversible action needs its own approval at
the time. Studio is tested on copies, and OBS Studio stays the fallback throughout.

1. **Review this candidate.** Read this document and the register. Then approve or decline
   pushing `develop` to GitHub. Nothing has been pushed.
2. **Current collection.** Back up Studio's configuration, then open a copy of the imported
   collection:
   - relink the star stinger from its original path;
   - check the transition point, type, audio and per-scene overrides;
   - check scene order, sources, filters, music and alert settings;
   - record the hash comparison.
3. **Real capture and audio.**
   - Start the game yourself. Check Game Capture, with no anti-cheat bypass.
   - Check the microphone and its filters, application audio and Apple Music.
   - Check the three tracks as you use them (live, VOD without music, local).
   - Record 60 s of 1440p60 AV1 CQP 18 Hybrid MP4 while a local H.264 stream runs, then check
     track separation, sync, feedback and black frames.
4. **Twitch.** Create a public Client ID and sign in with the device flow, read-only first. Check
   live EventSub notifications, reconnect, roles and sign-out. Sending messages, moderation and
   rewards are separate opt-ins, each approved when used.
5. **Spindle.** Review the companion items (A04) against Spindle's current main. Then approve one
   real song request, and check Apple Music Play Next, the uncertain re-check and the queue. Check
   that there is no duplicate bot and that Studio never writes to the queue database directly.
6. **Chat and alerts.**
   - Compare real read-only chat in the Liquid Glass overlay.
   - Audition the five Enchantments clips privately.
   - Confirm that only one alert system is active.
7. **Rewards.** Read the reward IDs, then dry-run a rule against a reward you choose. Creating,
   changing or deleting a reward needs approval each time.
8. **Broadcast.** Approve one short broadcast with the settings you choose, with a local recording
   running at the same time. Afterwards, check the stream and VOD audio separation, capture,
   alerts, chat, Tonearm, Spindle and the transition, and the clean stop.
9. **Memory growth (S4-31).** Decide whether to allow an administrator-level heap trace (UMDH
   with page-heap stack tracing, or a WPR heap trace) of a fresh soak. Without one, the growth
   that remains after the first hour stays unexplained and the soak's growth gates stay FAIL.
10. **Earlier closeouts.** `STAGE2_CLOSEOUT.md` and `STAGE3_CLOSEOUT.md`, already on
    `origin/develop`, name the game. Decide whether to reword them in a new commit (published
    history would still hold the old text) or leave them.
11. **Re-audit.** Send the prepared export to Gemini yourself, batch by batch, if you want the
    second audit. Its findings come back here for verification.
12. **Release decisions.** These are the owner's alone:
    - `dxil.dll` and the other licence terms;
    - a code-signing certificate;
    - an installer and a clean virtual machine;
    - merging to `main`, tagging and publishing.

Until steps 2 to 8 pass, Studio is not a validated daily driver. Until step 12 is done, there is
no public release.
