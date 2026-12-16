# Coverage: QA4 (Stage 4 QA steps and measurement tools)

Reviewer: QA4 subagent, Repository and commit: <studio repo> 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

## Manifest

| Path | Lines in file | Lines read | Notes |
|---|---:|---|---|
| app/src/qa/QaStage4.cpp | 1083 | 1-1083 | s4layout, s4quit, s4nowplaying, s4insights, s4audioprops |
| app/src/qa/QaFindings.cpp | 1665 | 1-1665 | every F-xx check |
| app/src/qa/QaOverlaySync.cpp | 840 | 1-840 | F-06, F-07 |
| app/src/qa/QaBench4.cpp | 478 | 1-478 | Spindle half of W1-W3 |
| app/src/qa/QaSoak4.cpp | 1078 | 1-1078 | active soak step |
| app/src/qa/QaChatStall.cpp | 341 | 1-341 | |
| app/src/qa/QaNetwork.cpp / .hpp | 77 / 18 | 1-77 / 1-18 | |
| app/src/qa/QaSwitches4.cpp | 329 | 1-329 | s4switches, s4quiet |
| app/src/qa/QaGraphicsSampler.cpp / .hpp | 318 / 57 | 1-318 / 1-57 | |
| app/src/qa/QaChain.hpp | 40 | 1-40 | |
| scripts/run-qa-stage4.ps1 | 523 | 1-523 | |
| scripts/run-qa-bench4.ps1 | 483 | 1-483 | |
| scripts/run-qa-soak4.ps1 | 315 | 1-315 | |
| tests/tools/bench/obs_bench.py | 717 | 1-717 | |
| tests/tools/bench/obs_bench.lua | 251 | 1-251 | |
| tests/tools/bench/procmon.py | 228 | 1-228 | |
| tests/tools/soak/analyze_soak.py | 216 | 1-216 | |
| tests/tools/inventory/license_inventory.py | 159 | 1-159 | |
| tests/tools/gpuload/gpuload.cpp | 591 | 1-591 | |
| tests/tools/gpuload/CMakeLists.txt | 16 | 1-16 | |
| stage4-pkg/05_QUALIFICATION_PROTOCOL.md, 03_FINDINGS_REGISTER.md | 32 / 40 | 1-32 / 1-40 | reference |
| Consulted to trace paths (partial) | | | Log.cpp 340-365, 530-545; ObsEngine.cpp 60-90; LiquidGlassOverlay.cpp 1510-1520, 1790-1800; Studio.cpp 200-265; core/ProcessStats.hpp 1-76; scripts/qa-chromium-switches.ps1 1-17; build/x64-dev/spindle-studio/spindle-studio.vcxproj (compiler options); rundir file listing |

## Findings

### QA4-1 (P2, CONFIRMED): The benchmark exits 0 and prints "comparison: complete" when gates FAIL
- Where: tests/tools/bench/obs_bench.py:713-714; scripts/run-qa-bench4.ps1:477-483
- What: `compare` returns 2 only when a run was left out as invalid. FAIL and n/a gates do not change the exit code. The script treats exit 0 as "complete" and exits 0.
- Failure scenario: Spindle's median render time is 1.2 ms above OBS (render gate FAIL), with every run valid. compare exits 0, the console shows "comparison: complete", and the script exits 0. Automation or a quick read takes this as a pass.
- Evidence: `return 2 if a.cmd == "compare" and res["invalid"] else 0`; `else { Write-Host 'comparison: complete' }`; `if ($changed.Count -or $compareCode -ne 0) { exit 1 }`
- Suggested fix: Return a separate non-zero code when any gate is FAIL or n/a, and print the gate verdicts in the final line.

### QA4-2 (P2, CONFIRMED): The benchmark runs one pass by default and nothing enforces N=5
- Where: scripts/run-qa-bench4.ps1:52; tests/tools/bench/obs_bench.py:523-566 (gates), compare
- What: The protocol requires 5 paired trials per app per workload. The default is `-Passes 1`, and gates() works on any number of runs, including one.
- Failure scenario: Running the script with defaults gives one run per app and workload. Every gate prints PASS or FAIL from a single sample (the "median" is one value, the paired interval is degenerate), and nothing marks the run as short of the protocol.
- Evidence: `[int]$Passes = 1,`; gates() takes `quantile(v, 0.5)` of whatever runs exist.
- Suggested fix: Default to 5. In compare, report each gate as "not qualifying" (or n/a) when fewer than 5 valid pairs exist.

### QA4-3 (P2, CONFIRMED): Benchmark lag, skip and drop percentages include the warm-up
- Where: tests/tools/bench/obs_bench.py:354-369, 436-449; app/src/qa/QaBench4.cpp:318-327; tests/tools/bench/obs_bench.lua:84-85, 185-186
- What: Only fps, renderMs and kbps are filtered to `t >= warm`. renderLagPct uses the last sample's cumulative counters, which count from output start and so include the 120 s warm-up. streamDropped/streamTotal are the output's whole-life totals, and skipPct comes from the end-of-output log line. The protocol measures after a 2-minute warm-up.
- Failure scenario: Encoder start-up costs one app 40 lagged frames in the first seconds. Over 12 min at 60 fps (43,200 frames) that is 0.093%, against ~0.0% for the measured 10 minutes, and it decides the "every run ≤0.1%" and "≤ OBS+0.05 pp" gates. The bias also differs by app, because OBS starts its outputs on its own timer (obs_bench.lua:215, 246).
- Evidence: `steady = [r for r in app if r.get("t", 0) >= warm]` versus `out["renderLagPct"] = round(100.0 * (last.get("renderLagged") or 0) / rt, 4)`
- Suggested fix: Take the counters from the first sample at or after `warm` and compute the deltas to the last sample. Use the same window for drops. For skips, use the in-app encodeSkipped/encodeTotal deltas instead of the log line.

### QA4-4 (P2, CONFIRMED): The W3 GPU load is not fixed per frame; the guard can shrink it in one app's run, unnoticed
- Where: tests/tools/gpuload/gpuload.cpp:390-391, 503-511, 157; scripts/run-qa-bench4.ps1:243; tests/tools/bench/obs_bench.py (no reference to gpuload)
- What:
  - With `--loops N`, `calibrated` is true, so the over-cap guard is active from the first second.
  - `--cap 99` is passed, and `util` is clamped to 100. While the summed 3D use reads 100%, the guard multiplies the loop count by 0.9 every 5 s.
  - The run keeps the gpuload report (run-qa-bench4.ps1:412), but summarize, gates and compare never read it.
- Failure scenario: gpuload is calibrated to 85% with no app running. In a W3 run, the app's own 3D work pushes the total to 100%. The guard then cuts the load by 10% every 5 s until the total drops below 99%, so the app that uses more GPU gets a lighter contention load. Render, lag and memory are then compared across unequal workloads, and the gates still report PASS or FAIL.
- Evidence: `bool calibrated = o.loops > 0;` … `overCap = util > o.cap ? overCap + 1 : 0; if (overCap >= 5) { loops = std::max<UINT>(4, UINT(loops * 0.9));`
- Suggested fix: Disable the guard when `--loops` is given, or make the bench reject a run whose gpuload report has events or a `finalLoops` different from the fixed value.

### QA4-5 (P2, SUSPECTED): The OBS driver script runs on libobs's graphics thread, so it adds to OBS's measured frame time and lag
- Where: tests/tools/bench/obs_bench.lua:190 (`timer_add(tick, 100)`), 62-101 (sample, file write, `st.file:flush()`), 103-121 (javascript_event)
- What:
  - obs-scripting-lua runs `timer_add` callbacks from a tick callback registered with obs_add_tick_callback. That callback runs inside tick_sources on the graphics thread, inside the interval measured by obs_get_average_frame_time_ns and lagged-frame accounting.
  - On the OBS side, the JSON building, the 10 s file write and flush, the 100 ms javascript_event and the media restarts are therefore charged to OBS's render loop.
  - Spindle's equivalent work runs on its UI thread (QaBench4.cpp tick timer), outside its graphics thread.
- Failure scenario: Two recordings write to the same disk. A flush on OBS's graphics thread blocks for tens of ms, so OBS lags a frame and its average render time rises. This loosens "render ≤ OBS+0.5 ms" and "lag ≤ OBS+0.05 pp" in Spindle's favour. The direction is certain; the size is not measured.
- Evidence: `obs.timer_add(tick, 100)`; `st.file:flush()`; `obs.proc_handler_call(ph, "javascript_event", cd)`
- Suggested fix: Move sampling and file I/O off the graphics thread, for example with an external sampler (both apps already run procmon) or a frontend/Qt timer. At minimum, drop the per-sample flush and disclose the asymmetry.

### QA4-6 (P2, CONFIRMED): The soak analysis passes runs shorter than 240 min, with a warm-up shorter than 30 min
- Where: tests/tools/soak/analyze_soak.py:136, 192-194; app/src/qa/QaSoak4.cpp:598; scripts/run-qa-soak4.ps1:29
- What:
  - `ranFullLength` checks only `endReason == "time"`; `planned` and `ranMinutes` are reported but not gated.
  - The warm-up comes from the summary, `min(30, max(1, minutes/4))`, and can be overridden with `--warmup-min`.
  - The protocol requires 240 min with exactly the first 30 min excluded, and says a shorter run must not be classified as PASS.
- Failure scenario: `-Minutes 60` (or the documented `-Minutes 10` trial) runs to time. The analysis uses a 15-min (or 2-min) warm-up, every gate passes, `ok` is true and the script exits 0.
- Evidence: `"ok": summary.get("endReason") == "time"`; `const int warmupMin = std::min(30, std::max(1, minutes / 4));`
- Suggested fix: Gate `planned >= 240`, `ranMinutes >= 240` and `warm == 30` in analyze_soak.py, or label shorter runs "TRIAL (not qualifying)" with a non-zero exit code.

### QA4-7 (P2, CONFIRMED): The soak memory gate covers only the main process, not the process family
- Where: tests/tools/soak/analyze_soak.py:29-37; app/src/qa/QaSoak4.cpp:608-616
- What:
  - The slope gate uses `privateMB`, which is GetProcessMemoryInfo of the main process only.
  - `familyPrivateMB` covers the child processes, including the obs-browser-page.exe helpers that render browser sources such as the Liquid Glass overlay. It is only reported.
  - Protocol section 1 requires process-family private bytes, and the bench memory gate does use the process tree.
- Failure scenario: The overlay page leaks 0.2 MB/min in its CEF renderer during 4 h of 10 msg/s and overlay reloads. The main process stays flat, the private-slope gate passes, and the family growth shows only in a reported series.
- Evidence: `GATES = {"privateMB": (0.05, 0.08), ...}`; `REPORTED = [..., "familyPrivateMB", "family", ...]`
- Suggested fix: Gate a family series as well, excluding the QA ffmpeg listener (sum the family less any `ffmpeg.exe`), or gate each long-lived helper.

### QA4-8 (P2, CONFIRMED): The default soak runs without the overlay workload and still reports ok
- Where: scripts/run-qa-soak4.ps1:11, 38, 174; app/src/qa/QaSoak4.cpp:312, 901-902; tests/tools/soak/analyze_soak.py (no overlay gate)
- What:
  - The overlay (and its reloads) runs only when `-LiquidGlassSource` is given; the default is ''.
  - The protocol's soak workload includes overlay reload and moderation.
  - `load.overlay` is recorded, but neither the step nor analyze_soak treats its absence as NOT RUN.
- Failure scenario: The documented command `run-qa-soak4.ps1 -Minutes 240` runs 4 h with no overlay and no overlay reloads. The analysis prints every gate ok and exits 0, so the qualification gate reads PASS without part of the required workload.
- Evidence: `[string]$LiquidGlassSource = '',`; `if ($LiquidGlassSource) { $script['lgmSource'] = $LiquidGlassSource }`
- Suggested fix: Add an analysis gate `workloadComplete` (overlay on, overlayReloads > 0) that reports NOT RUN or FAIL when the overlay is missing, or require the parameter.

### QA4-9 (P2, CONFIRMED): The "no external connections" check sees only TCP sockets alive at the sample instant
- Where: app/src/qa/QaNetwork.cpp:24-75; used by app/src/qa/QaSoak4.cpp:688 (every ~10 s) and app/src/qa/QaSwitches4.cpp:259 (every 500 ms)
- What:
  - Only GetExtendedTcpTable (IPv4 and IPv6) is read. There is no UDP table, so QUIC/HTTP3 to port 443 and DNS are invisible.
  - Each call is a point sample. A TCP connection that opens and closes between samples is missed. Rows that have gone to TIME_WAIT carry pid 0 and are skipped.
- Failure scenario: The CEF helper fetches a component over QUIC (UDP 443), or makes a 200 ms HTTPS request between two 10 s soak samples. The soak gate `externalConnections` stays empty and passes "no unintended external calls". This is the class of traffic S4-23 is about; this finding is about the blind spot in the check, not S4-23 itself.
- Evidence: `if (GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0) ...`; no GetExtendedUdpTable anywhere in app/src or tests/tools.
- Suggested fix: Add GetExtendedUdpTable (non-loopback binds). For the gate itself, use an event-based source (ETW Microsoft-Windows-TCPIP/Kernel-Network, or a per-process Windows Firewall block-and-audit rule) rather than polling.

### QA4-10 (P2, CONFIRMED): The owner-file check in the Stage 4 and soak scripts misses files created during the run
- Where: scripts/run-qa-stage4.ps1:497-499; scripts/run-qa-soak4.ps1:295-298 (compare scripts/run-qa-bench4.ps1:476, which does check new files)
- What:
  - `$changed` iterates only `$before.Keys`. A file that appears under %APPDATA%\obs-studio\basic, Spindle's collections, or ProgramData\obs-studio-hook during the run is not reported.
  - Get-Hashes covers only *.json and *.ini under basic, plus global.ini.
- Failure scenario: A regression makes the app write `%APPDATA%\obs-studio\basic\scenes\QA Bench W1.json`, or drop a new hook DLL in the shared hook folder. `ownerFilesUnchanged` is still ok.
- Evidence: `$changed = @($before.Keys | Where-Object { $after[$_] -ne $before[$_] })` (bench adds `+ @($after.Keys | Where-Object { -not $before.Contains($_) })`)
- Suggested fix: Use the bench script's two-sided comparison in both scripts, and widen Get-Hashes to every file under basic (still skipping service.json by name, never reading it).

### QA4-11 (P2, CONFIRMED): The steady-tone dropout gate passes dropouts of about 5-12 ms, and passes when the tone is absent
- Where: scripts/run-qa-stage4.ps1:277-287, 332-334
- What:
  - RMS is taken in 5 ms windows, and a gap is a run of windows more than 6 dB below the median.
  - The gate fails only `ms -gt 5`, that is, two or more windows. A dropout that fully silences one window and less than ~75% of each neighbour counts as one window (5 ms), which is not over 5 ms. That covers dropouts up to roughly 12.5 ms.
  - With fewer than 1000 windows, or with no steady tone at all, `$steadyGaps` is empty and the gate passes. `steadyToneMedianDb` is not gated.
- Failure scenario: An 8 ms dropout in the steady tone during alert stress is recorded as `{ms = 5}` and the run passes the "no gap over 5 ms" rule. In another run the tone source fails to load, and the gate also passes.
- Evidence: `if ($steady[$i] -lt $med - 6) { $run++ }` … `ms = $run * 5`; `@($steadyGaps | Where-Object { $_.ms -gt 5 }).Count -eq 0`
- Suggested fix: Detect at sample resolution (envelope or 1 ms windows) and gate a duration ≥5 ms. Require `$steadyMedian` to be within a few dB of the expected tone level, and fail when the steady section is missing.

### QA4-12 (P3, CONFIRMED): The bench procmon window is on a different clock from the app's warm-up and includes the shutdown tail
- Where: tests/tools/bench/obs_bench.py:372; tests/tools/bench/procmon.py:180, 192; scripts/run-qa-bench4.ps1:330-337, 378-398; obs_bench.lua:246
- What:
  - procmon's `t` starts when procmon is launched, right after the app process. summarize filters `t >= warmupSec` as though `t` were the app's output clock.
  - Telemetry is stopped only after the app has exited, so samples taken during shutdown (and OBS's CloseMainWindow wait) are included.
- Failure scenario: OBS starts its outputs ≥15 s after launch (`timer_add(start_late, 15000)`), so its CPU and private-memory window starts ~15 s inside its warm-up. Spindle's offset differs. Both windows end with process teardown. The CPU and memory means behind the "private memory ≤ OBS+15%" gate cover unequal phases.
- Evidence: `row = {"t": round(now - t0, 2), ...}`; `ms = [r for r in mon if r.get("t", 0) >= warm]`
- Suggested fix: Have each app write its output-start time (wall clock) and filter procmon rows to [start+warm, start+warm+measure].

### QA4-13 (P3, CONFIRMED): s4findings passes with no checks run when SPINDLE_QA_FINDINGS matches nothing
- Where: app/src/qa/QaFindings.cpp:697-698, 1645-1654
- What: An unknown or mistyped ID filters out every check. `report` is empty, `failing` is empty, and the step passes.
- Failure scenario: `SPINDLE_QA_FINDINGS=F-3` (meant F-03), or an ID with no check, produces "0 findings reproduced and checked; all hold" and exit 0.
- Evidence: `if (failing.isEmpty()) pass(QStringLiteral("%1 findings reproduced and checked; all hold").arg(report->size()), data);`
- Suggested fix: Fail when `report->isEmpty()`, or when any requested ID was not recorded.

### QA4-14 (P3, CONFIRMED): The F-13 back-off check passes without demonstrating back-off
- Where: app/src/qa/QaFindings.cpp:1145-1167
- What: `grows` can turn false only from the third call on. Zero, one or two backlog reads in 16 s all pass `size() <= 5 && grows`. Recovery after the failures, and the absence of auto-fulfil, are not asserted.
- Failure scenario: A regression stops retrying after the first failure. The backlog is then never read again and the inbox never recovers. Step 3 records one call and passes.
- Evidence: `if (i >= 2 && gap < qint64(1.6 * double(gaps.last().toInteger()))) grows = false;` … `f->expect(fx->backlogCalls.size() <= 5 && grows, ...)`
- Suggested fix: Require at least 3 calls with growing gaps. Then clear `backlogFails` and assert that a read succeeds within the back-off ceiling.

### QA4-15 (P3, SUSPECTED): The soak's autocorrelation allowance spans about 1-2 minutes, while the workload cycles every 5 and 30 minutes
- Where: tests/tools/soak/analyze_soak.py:90-92
- What: For n ≈ 1260 samples (minutes 30-240 at 10 s), the Newey-West lag is 7 samples (70 s) and the bootstrap block is 11 samples (110 s). The soak clears users every 5 min and clears all chat every 30 min (QaSoak4), so residual autocorrelation persists far beyond either window. Both 95% upper bounds are then likely too narrow, which loosens the "upper CI ≤0.08" gate.
- Failure scenario: The private series steps up and down with the 30-min clear-all cycle and has a 0.045 MB/min slope. The true upper bound is above 0.08, but the reported max(HAC, bootstrap) is about 0.06, so the gate passes.
- Evidence: `lag = max(1, int(math.floor(4 * (n / 100.0) ** (2.0 / 9.0))))`; `block = max(2, int(round(n ** (1.0 / 3.0))))`
- Suggested fix: Set the block length and HAC lag to at least the longest workload period (30 min = 180 samples). Alternatively, regress per-cycle means (one point per 30-min cycle) and document the assumption.

### QA4-16 (P3, SUSPECTED): The bench skip rate uses only one of several "skipped frames" log lines
- Where: tests/tools/bench/obs_bench.py:444-447
- What: libobs logs one "Video stopped, number of skipped frames" line per video output, and a GPU-rescaled stream encoder (RescaleRes with a filter, as prepare configures) gets its own mix. derived() keeps only the line with the largest `total`.
- Failure scenario: The 1080p stream mix skips 120/36,000 frames and the 1440p main mix skips 0/36,010. The main line is chosen, so skipPct is 0 and the skip gate passes. This affects both apps alike, but hides skips from the parity and ≤0.1% gates.
- Evidence: `main = max(skipped, key=lambda e: e.get("total") or 0, default=None)`
- Suggested fix: Report and gate the worst ratio across all lines, or the sum of skipped over the sum of totals.

### QA4-17 (P3, CONFIRMED): s4chatstall is not in the 'stage4' group
- Where: scripts/run-qa-stage4.ps1:445
- What: The default Stage 4 run expands 'stage4' to 16 steps that do not include s4chatstall, although the step exists and is documented.
- Failure scenario: A chat delete or clear regression that stalls the UI thread for 50 ms goes unseen in the default Stage 4 run.
- Evidence: `if ($_ -eq 'stage4') { 's4switches', 's4quiet', ..., 's4quit', 's4layout' }`
- Suggested fix: Add 's4chatstall' to the group.

### QA4-18 (P3, SUSPECTED): The graphics-thread sampler unwinds while the thread is suspended, which can deadlock
- Where: app/src/qa/QaGraphicsSampler.cpp:151-161; app/src/qa/QaGraphicsSampler.hpp:17-19
- What: `unwind()` (RtlLookupFunctionEntry/RtlVirtualUnwind) runs between SuspendThread and ResumeThread. RtlLookupFunctionEntry takes the inverted or dynamic function-table lock. If the graphics thread is suspended while holding that lock (a DLL load or unload on that thread, for example a lazily loaded driver or shader-compiler module), the sampler blocks forever and the graphics thread is never resumed. The header's claim "never waits on a lock" does not hold for these calls.
- Failure scenario: A diagnostics run with SPINDLE_QA_GFX_SAMPLER set. The graphics thread loads a module at the moment it is sampled, and the app freezes with rendering stopped. This is opt-in diagnostics only.
- Evidence: `if (GetThreadContext(target, &ctx)) depth = unwind(ctx, m_samples[i].pc, kDepth); ResumeThread(target);`
- Suggested fix: Copy RSP/RIP and the top of the stack while suspended, resume, then unwind from the copy (Chromium/Firefox pattern). Or record PC only while suspended.

### QA4-19 (P3, SUSPECTED): The F-21 strip/tile agreement treats two texts without a decimal number as equal
- Where: app/src/qa/QaStage4.cpp:877-893
- What: Both sides are reduced to the first `[0-9]+\.[0-9]+`. When neither text has one (for example "—", "n/a", or an integer such as "12 %"), `a == b == ""` and the sample counts as agreeing.
- Failure scenario: The strip shows "—" while the tile shows "4 %". Both reduce to "", so a real disagreement is counted as a match.
- Evidence: `const QString a = number.match(strip->renderText()).captured(1); const QString b = number.match(tile->valueText()).captured(1); ... if (a != b) {`
- Suggested fix: Count a sample only when both sides parse. Report the samples that could not be parsed, and fail when most samples cannot be parsed.

### QA4-20 (P3, SUSPECTED): The F-27 "head in comment" case measures the position from the first `<head>`
- Where: app/src/qa/QaFindings.cpp:639-645
- What: `rightAfterHead` is computed from `out.indexOf("<head>")`. In this case the first `<head>` is the one inside the comment.
- Failure scenario: A regressed transform inserts the CSP right after the commented `<!-- <head> -->`, so the policy is inside a comment and has no effect. `policies == 1` and `rightAfterHead` both still hold. The "commented-script" case would probably catch a fully comment-unaware transform, but this case alone cannot.
- Evidence: `out.indexOf("<head>")` used as the anchor for the head-in-comment input.
- Suggested fix: Anchor on the real `<head>` (the last one, or the first outside `<!-- -->`), and assert that the policy is not inside a comment.

### QA4-21 (P3, CONFIRMED): The soak's thermal guard is silently off when nvidia-smi is not found
- Where: scripts/run-qa-soak4.ps1:66, 187-199, 271
- What: Without nvidia-smi.exe on PATH, `$smi` is null. The temperature loop never runs, `maxTempC` stays null, and the `gpu` check is `ok` because `stoppedBecause` is null. Protocol section 1 requires a graceful abort on thermal limits.
- Failure scenario: A machine without nvidia-smi on PATH runs 4 h at an 85% GPU load with no temperature guard and no telemetry. The gpu gate still reads ok.
- Evidence: `$smi = (Get-Command nvidia-smi.exe -ErrorAction SilentlyContinue).Source` … `if ($smi) { ... }` … `$gpu = [ordered]@{ guard = $guard; ok = ($null -eq $guard.stoppedBecause) }`
- Suggested fix: Refuse to start, or mark the gpu check not ok or BLOCKED, when no temperature source is available.

### QA4-22 (P3, SUSPECTED): Audio workload is asymmetric between Spindle and OBS
- Where: app/src/qa/QaBench4.cpp:192-195; tests/tools/bench/obs_bench.py:10-15
- What: Spindle mutes its global audio devices but keeps them, so they still capture and run their filters. OBS is configured with no global audio devices.
- Failure scenario: Spindle pays for WASAPI capture of the desktop and mic sources that OBS does not have. This biases CPU and render numbers against Spindle (conservative for parity, but the workloads are not equal as the protocol requires).
- Evidence: `if (c.global && !c.muted && e->setMuted(c.sourceUuid, true))`; "no global audio devices" in prepare's docstring.
- Suggested fix: Remove (disable) the global devices for the bench collection, or give OBS the same muted devices.

### QA4-23 (P3, CONFIRMED): s4nowplaying's skip counts as success in the exit code
- Where: app/src/qa/QaStage4.cpp:697-699 (QaRunner finishAll counts failures only)
- What: In a build without the now-playing service the step calls `skip()`. Skips do not set exit code 1, and the stage4 script treats exit 0 as passed.
- Failure scenario: A build where the service fails to construct (np null) runs the Stage 4 group and exits 0. The skip is visible only in the step text.
- Evidence: `if (!np) { skip(QStringLiteral("No now-playing service in this build.")); return; }`
- Suggested fix: Treat an unexpected skip of a requested step as a failure, or give skips a distinct exit code that the script reports.

## Checked and fine
- F-15 overrides free space at the lowest level, `freeBytesFor` (ObsEngine.cpp:65-87), so the real stop/refuse decision runs (QaFindings.cpp:1178-1226).
- F-01 `log::testing::enqueueRaw` reaches the same `enqueue()` as obsLogHandler (Log.cpp:346-363, 537-540); only vsnprintf is skipped.
- F-06/F-07 deliver through `qaDeliver` = `onBus` (LiquidGlassOverlay.cpp:1516-1519). F-06 has a negative control (snapshots held back) and judges never-shown, stale and uncertain (QaOverlaySync.cpp). F-07 timing is synchronous from call to dispatch.
- F-27 `transformIndexForTesting` calls the production `transformIndex` (LiquidGlassOverlay.cpp:1795).
- F-11 `createCollection` switches collections (Studio.cpp:227-263); `openCollection` refuses while outputs are active (Studio.cpp:205-209).
- F-22's narrow `\u00e4`/`\u3000` literals are safe: the app compiles with `/utf-8` (spindle-studio.vcxproj AdditionalOptions).
- F-04 canaries pass through sanitize, redact, the log file and an exported report (QaFindings.cpp:729-799).
- Statistics in obs_bench.py:464-484, 649-653 are correct:
  - Sign-test interval from order statistics (93.75% at n=5).
  - Hodges-Lehmann over Walsh averages with i≤j.
  - d_z = mean/sd of paired differences.
- analyze_soak.py:40-84 formulas are correct (the window lengths are QA4-15's concern):
  - OLS.
  - HAC with the Bartlett kernel and the n/(n-2) correction.
  - Pairs moving-block bootstrap with its percentile indices.
- analyze_soak.py:156-165 gates both the slope and max(HAC, bootstrap) upper. The handle, GDI and USER gates are stricter than the protocol (upper ≤0.1).
- Bench order is a seeded shuffle of workloads with a coin flip for which app goes first (run-qa-bench4.ps1:431-452). The same `--loops` is used for both apps (216-219, 243); QA4-4 covers the guard.
- Stock OBS isolation (run-qa-bench4.ps1:191-203; obs_bench.py prepare):
  - Portable copy with `--portable`; win-capture and obs-websocket are replaced by placeholders, and the absence of hook helpers is checked.
  - prepare writes only the portable config with a throwaway key and never reads %APPDATA%\obs-studio service.json.
- Spindle runs with `--config-dir` (run-qa-soak4.ps1:178; run-qa-stage4.ps1).
- Get-Hashes skips service.json by name, so it is never read (run-qa-soak4.ps1:92-93; run-qa-stage4.ps1:65-81).
- RTMP listeners are on 127.0.0.1 only.
- gpuload (gpuload.cpp:415-428, 534-557; CMakeLists.txt 1-16):
  - Makes no network calls and writes only its report.
  - Ends on the stop file, parent exit, window close or time.
  - Never takes focus.
- The soak recording check (run-qa-soak4.ps1:229-264) covers:
  - Codec, size and three audio tracks.
  - Duration against ranMinutes.
  - A full demux.
  - Six NVDEC samples and one libaom decode.
- Early stop on temperature or disk fails `ranFullLength` (analyze_soak.py:192-194; QaSoak4.cpp:911).
- The soak script always requests the GPU-load window capture, and failing to add it fails the step (run-qa-soak4.ps1:172; QaSoak4.cpp:369-386).
- license_inventory.py walks every shipped binary under bin, core and spindle-plugins (64-73, 109-115). The end-of-run module snapshot in s4quiet therefore cannot hide a shipped file. Every binary in the current rundir maps to a listed component.
- s4quit (QaStage4.cpp:596-691), s4audioprops (932-1081), s4switches (QaSwitches4.cpp) and QaChain.hpp were reviewed with no defects found.
- The soak keeps frame-time memory constant (LateHistogram) and summarizes the profiler histograms (QaSoak4.cpp).

## Not reviewed
- None of the bundle files were left unread.
- Not checked at runtime (per brief): whether each W3 run actually saturates the GPU (QA4-4); the size of the Lua graphics-thread cost (QA4-5); and whether libobs emits more than one skipped-frames line in this build (QA4-16).
- Files outside the bundle were read only at the line ranges listed in the manifest.
