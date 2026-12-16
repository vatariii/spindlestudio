# Coverage: QAL (QA harness and tests audit)
Reviewer: QAL subagent, Repository and commit: <studio repo> 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

## Manifest
| Path | Lines in file | Lines read | Notes |
| --- | --- | --- | --- |
| app/src/qa/QaRunner.hpp | 212 | 1-212 | full |
| app/src/qa/QaRunner.cpp | 1338 | 1-1338 | full |
| app/src/qa/QaSoak.cpp | 855 | 1-855 | full |
| app/src/qa/QaSpindleE2E.cpp | 681 | 1-681 | full |
| app/src/qa/QaStage2.cpp | 1527 | 1-1527 | full |
| app/src/qa/QaStage3.cpp | 424 | 1-424 | full |
| scripts/run-qa.ps1 | 72 | 1-72 | full |
| scripts/run-qa-stage2.ps1 | 203 | 1-203 | full |
| scripts/run-qa-stage3.ps1 | 343 | 1-343 | full |
| scripts/build.ps1 | 97 | 1-97 | full |
| scripts/build-tonearm.ps1 | 107 | 1-107 | full |
| scripts/qa-chromium-switches.ps1 | 17 | 1-17 | full; compared with ChromiumSwitches.cpp |
| docs/STAGE3_CLOSEOUT.md (git show 47209a9) | 195 | 1-195 | committed version |
| docs/TEST_REPORT.md (git show 47209a9) | 333 | 1-333 | committed version |
| docs/SPINDLE_CONTROL_PROTOCOL.md (git show 47209a9) | 238 | 1-238 | committed version |
| docs/evidence/stage3/creator-soak-1200s.json | 2601 | all, parsed | parsed with python; top-level fields read, all samples used to recompute the pass/fail rule |
| docs/evidence/stage3/creator-soak-3600s.json | 7641 | all, parsed | as above |
| docs/evidence/stage3/creator-soak-7200s.json | 16653 | all, parsed | as above |
| docs/evidence/stage3/*.txt, file-checks.json; docs/evidence/stage2/s2-file-checks.json, s2-run1-results.* | various | read for cross-checks | numbers compared with closeout/TEST_REPORT |
| Product code, spot reads only | - | main.cpp 1-20, 118-312; ObsEngine.cpp 1127-1200, 3075-3078, ~419; ObsEngineStream.cpp 96-240; SecretStore.cpp 30-66; SettingsPage.cpp 1456-1462, 1667-1700; Studio.cpp updateProfile/saveSettings; AppSettings.cpp 232, 245, 285; Paths.cpp 12-56; MigrationDialog.cpp 40-60; app/CMakeLists.txt 27-45; ChromiumSwitches.cpp; AlertEngine.hpp/AutomationEngine/TwitchBroker caps | only to trace harness behaviour |

Note: to recompute the soak rule I wrote temporary copies of the three soak JSON files to <private scratch folder> (outside the repository) and removed them afterwards. Nothing in the repository was changed.

## Findings

### QAL-1 (P1, CONFIRMED): `--qa` without `--config-dir` runs against the owner's real configuration and saves QA changes into it
- Where: app/src/main.cpp:156-161, 253-257; app/src/qa/QaRunner.hpp:3; app/src/qa/QaRunner.cpp:227-228, 836-844; app/src/app/Studio.cpp `updateProfile` (calls `saveSettings()`)
- What: Nothing requires `--config-dir` when `--qa` is given. Without it the app uses the default folder (%APPDATA%\Vatari\Spindle Studio, Paths.cpp:30). Only the credential namespace is isolated (main.cpp:156-161). The documented invocation in QaRunner.hpp:3 is `spindle-studio.exe --qa script.json --qa-out dir`, with no `--config-dir`. The steps then change and save real settings and collections:
  - `record` saves the recording folder as `<qa-out>\recordings` and the format as hybrid_mp4 (QaRunner.cpp:838-843 -> `saveOutputFromForm` -> `Studio::updateProfile` -> `saveSettings()`). Nothing restores them.
  - The same save writes the in-memory `spindleDbPath`, which main.cpp:253-257 switches to `...\qa\spindle-qa\requests.db` for QA runs. The owner's Music queue then reads a QA path afterwards.
  - `persist-write` renames "Be right back" and moves Caption. `persist-verify` resets to hard-coded values (posX 64, transition 300 ms), not to the owner's values.
  - `creator-soak` creates and switches to a "QA Creator Soak" collection. `star-migration` writes "QA Star Copy" and sets the format to mkv.
- Failure scenario: The developer runs the command shown in the header comment while the normal app is closed. Their next real recordings go into a QA folder (under %TEMP% or the qa-out path) as hybrid MP4. The Music page stops showing Spindle requests, and their scenes, sources and active collection have changed. The PowerShell runners always pass `--config-dir`, so the recorded evidence does not hit this.
- Evidence: `if (!args.configDir.isEmpty() || !args.qaScript.isEmpty()) { ... secrets::setNamespace(...) }` (only secrets); `sp->recordingFolder()->setText(QDir::toNativeSeparators(dir)); ... saveOutputFromForm(&err)`; `settings.spindleDbPath = QDir(qaDir).filePath("spindle-qa/requests.db");`
- Suggested fix: In main.cpp, refuse `--qa` unless `--config-dir` is given and resolves to a folder other than the default (and not inside the OBS folder). Fix the header comment to match.

### QAL-2 (P2, CONFIRMED): The transitions and scene-switch checks pass even when no transition plays
- Where: app/src/qa/QaStage2.cpp:1022-1027, 1035-1043, 1006-1011; app/src/qa/QaRunner.cpp:608-647; app/src/qa/QaStage3.cpp:338-340, 413-417; app/src/engine/ObsEngine.cpp:1152-1191
- What: `ObsEngine::setCurrentScene` sets `m_currentScene` synchronously, before any transition starts. When the stinger has no media or `obs_transition_start` fails, it falls back to `obs_transition_set` (a cut). It records `m_lastSwitchTransition = used` either way. So these checks cannot fail:
  - `transitions` checks `e->currentSceneUuid() == b` 1.6 s later. That is true once `setCurrentScene(b)` returns, whether the transition animated, failed to start, or cut.
  - `scene-switch` waits on the same value, so its `switchObservedMs` only measures the synchronous call.
  - `star-persist` (`switchUsed == kStarName`) and the `overrideOk` check in `star-migration` compare `lastSwitchTransition`, which holds the stinger name even on the no-media cut path.
  - A missing stinger file is recorded as `skipped` and counted as ok (1006-1011, 1022-1027).
  TEST_REPORT.md:60 marks "each switched scenes" as VERIFIED. star-migration partly compensates with preview sampling (timingOk); star-persist does not, apart from `starOk`.
- Failure scenario: A regression makes `obs_transition_start` fail for fade/swipe/slide/luma. Every switch silently becomes a cut, but `transitions` still reports "7 transition type(s) switched scenes".
- Evidence: `m_currentScene = OBSGetWeakRef(target);` (before the transition); `log::warn("[transition] \"%s\" could not start; cutting instead"...); obs_transition_set(m_transition, target);` then `m_lastSwitchTransition = forceCut ? "Cut" : used;`; QA: `const bool ok = e->currentSceneUuid() == b;`
- Suggested fix: Assert on what was actually shown. Options: watch for the libobs `transition_start`/`transition_stop` signals, or sample preview luma mid-transition (as star-migration does). Have the engine report a fallback, e.g. set `lastSwitchTransition` to "Cut (fallback)" when it cuts. Count a skipped stinger as a skip, not a pass.

### QAL-3 (P2, CONFIRMED): The 60-minute soak fails the current rule too; the closeout implies only the old rule failed it
- Where: app/src/qa/QaSoak.cpp:436-445, 488-489, 846-852; docs/STAGE3_CLOSEOUT.md:23, 70-104
- What: I recomputed the committed soak samples with the code's own rule (medians of first and last thirds of the window after warm-up; least-squares slope):
  - 20 min: warm-up 480 s, growth 5.1 MB, slope 0.80. PASS under both rules.
  - 60 min, old rule: 30.9 MB, FAIL (as documented).
  - 60 min, current rule (warm-up 1800 s, limits 12 MB and 0.5 MB/min): 11.0 MB, 0.57 MB/min. Still FAIL on slope.
  - 2 h, old rule: 43.8 MB > 24, FAIL.
  - 2 h, current rule: 7.9 MB, 0.19. PASS.

  The long-run rule was added in da73cb3 after the 60-minute failure. The closeout says "60 minutes FAIL under the earlier rule" and "the 2-hour run passes them", which reads as if only the old rule rejected the data. In fact the 2-hour run passes only under the new rule, and the 60-minute run fails the new one as well.

  Other closeout statements the committed evidence does not support:
  - After minute 70 private memory is "between 425 and 441 MB"; the samples range 418.6-444.9.
  - The heap is "146 to 156 MB"; the samples range 145.1-158.5.
  - The leak-probe figures ("about 700 bytes per event", per-path attribution) have no committed evidence file.
  - `leak-probe` always reports pass (QaSoak.cpp:852).
  - "So it is not a leak in Spindle Studio's code" is a stronger conclusion than a 2-hour run with a residual 0.19 MB/min trend supports, as the closeout itself admits.
- Failure scenario: A reviewer approving Stage 3 reads that the soak failure was an artifact of an outdated rule. If the current harness were rerun for 60 minutes on the same build, it would fail again.
- Evidence: `const double warmup = longRun ? seconds * 0.5 : ...; const double growthLimit = longRun ? 12.0 : 24.0; const double slopeLimit = longRun ? 0.5 : 2.0;`; closeout row 23: "20 minutes and 2 hours PASS; 60 minutes FAIL under the earlier rule".
- Suggested fix: Correct the closeout: the 60-minute run fails the current rule (slope 0.57 > 0.5), and the 2-hour pass depends on the post-failure rule. Commit leak-probe output, or drop its numbers. Give `leak-probe` a pass/fail threshold or report it as informational (skip status).

### QAL-4 (P2, CONFIRMED): The soak's alert and automation checks see only the last 100 alerts and the last 300 automation runs; alerts can be silently skipped
- Where: app/src/qa/QaSoak.cpp:247-249, 541-568, 612-618; docs/STAGE3_CLOSEOUT.md:77-78
- What: The alert check walks `alertsEng->history()`, which holds at most `kMaxHistory` = 100 entries, and expects `min(queued, 100) - 1` played. The automation check walks `audit()`, which holds at most `kAuditCapacity` = 300 entries. The evidence shows queued 150/450/900 alerts against 100 in history, and 300 dry runs out of thousands traced (2 h: about 3,240 runs). Alerts that failed or never played before the last 100, and armed runs before the last 300, are invisible. Separately, if `syncPack` is missing or is not a folder, `withAlerts` is false. The alert part is then skipped without any problem being recorded, yet the pass message still says events went through "alerts".
- Failure scenario: Alert playback fails intermittently in the first 50 minutes of a 2-hour soak and recovers. The soak passes. The closeout's "In every run: alerts 0 failed; 0 armed automation runs" covers only the tails.
- Evidence: `const int expected = std::min(st->alertsQueued, alerts::AlertEngine::kMaxHistory); ... expect(played >= expected - 1, ...)`; `for (const automation::AuditEntry &a : autoEng->audit())`; `const bool withAlerts = !pack.isEmpty() && QFileInfo(pack).isDir() && parts.contains("alerts");`
- Suggested fix: Count outcomes as they happen: connect to the alert-finished and automation-run signals during the soak and keep totals. Fail (or at least record a problem) when the `alerts` part is requested but the pack is unusable. Reword the closeout sentence.

### QAL-5 (P2, CONFIRMED): Output steps never gate on dropped or lagged frames, and `stream-record` reports engine-lifetime counters as step data
- Where: app/src/qa/QaRunner.cpp:891-896, 1201-1204; app/src/qa/QaStage2.cpp:241-242, 276, 584-592, 717-726, 746-749; app/src/engine/ObsEngine.cpp:3075-3078; docs/STAGE3_CLOSEOUT.md:59
- What: `record`, `record-av1`, `stream-local` and `stream-record` store `droppedFrames` but pass on file existence and size, phase and encoder name only. `perf-sample` records `laggedFrames` without a limit. In `stream-record`, `renderLagged` and `encodeSkipped` come from `obs_get_lagged_frames()` and `video_output_get_skipped_frames()`. Both count since engine start, not for the step, yet they sit in the step's data. The overload-finding count is also printed but not gated. Closeout C13 presents "715 frames, 0 dropped ... 708 frames, 0 dropped" under a PASS, but a run with thousands of dropped frames would pass the same way.
- Failure scenario: An encoder regression makes NVENC drop 30 % of frames while streaming and recording together. `stream-record` still passes ("Streamed (... 2100 dropped of 7000) ... together"). The suite exits 0.
- Evidence: `const bool ok = e->streamingStatus().phase == StreamPhase::Idle && done.phase == OutputPhase::Inactive && fi.size() > 0 && rec.encoderName.contains("AV1") && st.encoderName.contains("264");`; `s.renderLagged = obs_get_lagged_frames();`
- Suggested fix: Add explicit limits (for example dropped <= 1 % of total, and lagged/skipped deltas measured from the step's start) and fail beyond them. Store per-step deltas, not absolute counters.

### QAL-6 (P2, CONFIRMED): The "owner files unchanged" guard cannot see files that were added, and covers few folders
- Where: scripts/run-qa-stage3.ps1:74-96, 199-201
- What: `$changed` iterates only the keys of `$before`, so a file created during the run is never compared. The hash set covers only OBS `basic\**\*.json|*.ini` and `global.ini`, Studio `collections\*.json` and `settings.json`, plus the Liquid Glass and alert-pack folders. Other Studio files and the Spindle database are not covered. Deleted or modified files are detected.
- Failure scenario: An isolation regression (for example QAL-1, or a path bug) makes `creator-soak` write `collections\QA Creator Soak.json` into the owner's real Studio folder. The guard reports `ownerFilesUnchanged: ok`, and the closeout's isolation claim stays green.
- Evidence: `$changed = @($before.Keys | Where-Object { $after[$_] -ne $before[$_] })`
- Suggested fix: Compare the union of keys (`$before.Keys + $after.Keys`), report added files, and include the whole Studio config folder (minus logs) in the hash set. Keep excluding service.json and twitch-auth.js.

### QAL-7 (P2, CONFIRMED): Results lack provenance, and Stage 3 evidence predates the final product commit despite the closeout's claim
- Where: app/src/qa/QaRunner.cpp:1304, 1320-1330; app/src/qa/QaSoak.cpp:597-601; app/CMakeLists.txt:27-36; docs/STAGE3_CLOSEOUT.md:16, 61
- What:
  - The `.txt` results (the only results committed for Stage 3) have no build, version or commit. The header is only `Spindle Studio QA — tag <tag> — <time>`.
  - `results.json` has `"app": "<name> <version> (<hash>)"`. The hash comes from `git rev-parse --short HEAD` at CMake configure time, so it goes stale after later commits until the build is reconfigured. It has no dirty-tree flag and no machine, OS, GPU or display-scale fields, so the "100 % and 150 %" runs are told apart only by name.
  - `creator-soak.json` has no build, commit or machine at all. The 1200 s and 3600 s files lack `parts`/`limits`, which shows they came from the older harness (391cc0b).
  - The closeout says "All on the committed code" and (C15) that commits were "tested only at the final commit". Yet the scripted Stage 3 evidence (star runs 2026-12-15T12:13, focus runs 12:17-12:22, Stage 2 regression 12:24, Stage 1 regression 18:51) predates product commit 8f4c0c7 (2026-12-16 01:11, ObsEngine.cpp: skip collection saves that change only the save time). That change affects the collection persistence that `star-persist` and `persist-*` exercise.
- Failure scenario: A reviewer cannot tell from the evidence which binary produced it. The collection-save change shipped in the final Stage 3 code without a scripted rerun, contrary to the closeout's statement.
- Evidence: `lines << QStringLiteral("Spindle Studio QA — tag %1 — %2").arg(m_tag, ...)`; `QLatin1String(build::kGitHash)`; `execute_process(COMMAND git rev-parse --short HEAD ...)`
- Suggested fix: Stamp every result file, including the `.txt` header and `creator-soak.json`, with the full commit, a dirty flag, the build time, the machine/OS/GPU and the display scale. Generate the hash at build time, not configure time. Fix the closeout wording, or rerun the scripted steps on the final commit.

### QAL-8 (P3, CONFIRMED): A step that times out can record its late result under the next step
- Where: app/src/qa/QaRunner.cpp:255-266, 347-366; app/src/qa/QaSpindleE2E.cpp:196
- What: `report()` is guarded only by `m_reported`, which `runNext()` resets for the next step. Pending `after()`/`waitFor()` timers of a step that hit the watchdog are not cancelled. When they fire, their `pass`/`fail` is recorded with `m_current` set to the following step's name, and they schedule an extra `runNext()`. The real next step's result is then dropped by the guard, or steps overlap; a late `spindle-e2e` callback can restore the pipe name while `spindle-control` runs. The exit code stays 1 because of the watchdog fail, but the per-step results are wrong. The waitFor timeouts in `spindle-e2e` add up to about 218 s, more than its 200 s watchdog (QaSpindleE2E.cpp:196).
- Failure scenario: `spindle-e2e` stalls and is failed by the watchdog. 18 s later its final callback reports "pass" under `spindle-control`, which is skipped or overlaps, and the results file shows a PASS that never ran.
- Evidence: `m_current = m_steps.at(m_index); m_reported = false;` and `if (m_reported) return; ... o["step"] = m_current; ... QTimer::singleShot(150, this, &QaRunner::runNext);`
- Suggested fix: Give each step a generation counter captured by its timers (or a per-step QObject context that is deleted on report), and ignore callbacks from an earlier generation.

### QAL-9 (P3, CONFIRMED): Several gates are much looser than the docs claim
- Where: scripts/run-qa-stage2.ps1:165-167; app/src/qa/QaRunner.cpp:480, 519-524, 782; app/src/qa/QaStage2.cpp:856-871; app/src/qa/QaSpindleE2E.cpp:265-272
- What:
  - VOD: the check passes with at least one audio stream (`$a.Count -ge 1`), so a missing VOD track is not detected. The C++ side relies on the engine's own `vodTrackActive`. TEST_REPORT.md:50 says "ffprobe sees two audio streams".
  - `audio`: passes when the peak is above -60 dBFS (QaRunner.cpp:782), while TEST_REPORT.md:92 cites "-20.0 dBFS" as the verification. A 30 dB metering error still passes.
  - `media`: checks only that the preview is not uniform 3.5 s after adding 4 s clips (QaStage2.cpp:869-870). Looping and alpha are never checked, but the step reports "Looping MP4 and alpha WebM playing" (TEST_REPORT.md:59).
  - `screens`: passes with migration and preview checks skipped when no fixture is given (QaRunner.cpp:519-524).
  - `baseline`: accepts `EngineHealth::Degraded`, i.e. some modules failed to load (QaRunner.cpp:480; ObsEngine.cpp ~419).
  - `spindle-e2e`: `productionPipeUntouched` is always true once the `startsWith("Vatari.Spindle.control-test.")` check has passed (QaSpindleE2E.cpp:265-272).
- Failure scenario: The VOD track stops being attached. ffprobe still sees the live mix, `vod` reports OK, and the docs keep stating two streams were seen.
- Evidence: `ok = ($v.codec_name -eq 'h264' -and $a.Count -ge 1)`; `const bool ok = livePeak > -60.0f && ...`; `stats.value("stddevLuma").toDouble() > 2.0`
- Suggested fix: Require 2 audio streams for VOD. Assert the tone level within ±1 dB. Check media frames at two times (and alpha over a known background). Report the fixture-less parts of `screens` as skip. Record `Degraded` and its module list as a fail or warning. Drop the tautological field.

### QAL-10 (P3, CONFIRMED): Stage 3 file checks can evaluate a recording from an earlier run
- Where: scripts/run-qa-stage3.ps1:182-185, 203-220 (compare 227, 298); app/src/qa/QaStage3.cpp:346-354
- What: `$out` is never cleaned (only `$cfg` is). The `starRecording` check reads `last-star-recording.txt` without the `LastWriteTime -gt $runStart` freshness test that the alert checks use. A `-Only` run that does not include `star-migration`, or one whose star-migration timed out before writing the file, re-evaluates the previous run's star recording and writes the result into this run's `s3-file-checks.json` and exit code.
- Failure scenario: `-Only star-migration` hangs and is failed by the watchdog before line 348. The C++ result is fail, but `s3-file-checks.json` shows `starRecording: OK` from yesterday's file. Conversely, a deleted old recording makes an unrelated `-Only overlay` run exit 2.
- Evidence: `$recList = Join-Path $out 'last-star-recording.txt'; if (Test-Path $recList) {` (no freshness test), versus `if ((Test-Path $alertJson) -and ((Get-Item $alertJson).LastWriteTime -gt $runStart))`
- Suggested fix: Apply the same `LastWriteTime -gt $runStart` test, or delete the marker files at the start of a run.

## Checked and fine
- Credential isolation: any `--qa` or `--config-dir` run uses a hashed, isolated Credential Manager namespace (main.cpp:156-161). The `secrets` step asserts the value never appears in settings or the log.
- With `--config-dir`, all three runners create a fresh config (run-qa.ps1; run-qa-stage2.ps1:47, 114; run-qa-stage3.ps1:184). The repo fixture is copied before use in run-qa.ps1:33-34. run-qa-stage3.ps1:154 passes the fixture path directly, but the migration step only reads it, and its hashTree check would catch changes.
- service.json is never opened by QA or by import (ObsImport.cpp:325-328 checks existence only). Stage 3 hashing skips service.json, twitch-auth.js and .git (run-qa-stage3.ps1:78-80, 89). The migration dialog does not scan the default OBS folder until clicked (MigrationDialog.cpp:40-60).
- `sanitizedCopy` removes capture sources and blanks browser and network media before importing the owner's collection copy (QaStage3.cpp:98-152). The copies are deleted after the run (run-qa-stage3.ps1:196).
- Network: stream steps target only 127.0.0.1 and refuse non-loopback (QaStage2.cpp:82-86, 146, 410). rtmp_common uses an explicit server (ObsEngineStream.cpp:205-224). No step starts a real broadcast. Chromium background traffic is known (S4-23).
- The production Spindle pipe is never served. QaRunner::start parks SpindleControl on an idle test pipe (QaRunner.cpp:246-247). spindle-e2e requires a `Vatari.Spindle.control-test.` pipe, runs Python with `-I`, and restores the pipe afterwards. The Spindle DB is redirected to a QA path in QA runs (main.cpp:253-257); the comment at QaStage2.cpp:1231-1234 is stale but harmless.
- Exit codes: exit 3 if `finishAll` never runs (QaRunner.hpp:204; main.cpp:300-301). The runners propagate them. qa-chromium-switches.ps1 matches ChromiumSwitches.cpp today (4 entries). If the lists drift, the app relaunches and the parent exits 0, which would hide results; the Stage 4 runner checks for drift.
- build.ps1 network flags and build-tonearm.ps1 checkout-unchanged check (48-77) are sound.
- Closeout and report numbers that match the evidence:
  - Soak: 20 min 397.8 -> 403.0, 0.80; 60 min 398.4 -> 429.3, 0.88, +30.9; 2 h 429.4 -> 437.2, 0.19, heap 152.1 -> 152.6.
  - Frames 72,004/1, 216,027/0, 432,019/8. 60 fps at all samples. Tick p99 101.5-103.4. Chat max 1045/1050.
  - Stage 2 regression 27 PASS 1 SKIP; Stage 1 14/14.
  - Stage 2 hashes 26dfb1b/50583b1.
  - file-checks.json alertRecording 536 ms / 0 ms / 0.993 (C07); star recording h264 1920x1080 7.701 s (C12).
- SPINDLE_CONTROL_PROTOCOL.md matches the test-pipe naming and handshake that the e2e harness exercises; nothing found that the harness contradicts.

## Not reviewed
- scripts/run-qa-stage4.ps1, run-qa-bench4.ps1 and run-qa-soak4.ps1: assigned to another reviewer.
- scripts/make-icon.py: not a .ps1, so outside this bundle.
- Product code was read only where needed to trace harness behaviour (see Manifest), not reviewed.
