# Coverage: COR (core, app controller, health, logging, events, build glue)
Reviewer: COR subagent, Repository and commit: spindle-studio 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

All files were read with `git show 47209a9:<path>`. Stage 4 changes were read with `git diff 803e44e 47209a9 -- <path>`. Nothing was built or run.

## Manifest
| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| app/CMakeLists.txt | 148 | 1-148 | Stage 4 diff read (version 0.4, generated manifest) |
| app/cmake/spindle-studio.manifest.in | 24 | 1-24 | renamed from .manifest at 803e44e |
| app/cmake/spindle-studio.rc.in | 34 | 1-34 | |
| app/resources/spindle.qrc | 11 | 1-11 | |
| app/src/BuildInfo.hpp.in | 12 | 1-12 | |
| app/src/app/Diagnostics.cpp | 155 | 1-155 | Stage 4 diff read (F-04 fix) |
| app/src/app/Diagnostics.hpp | 23 | 1-23 | |
| app/src/app/HealthMonitor.cpp | 708 | 1-708 | Stage 4 diff read (F-02, F-17 fixes) |
| app/src/app/HealthMonitor.hpp | 294 | 1-294 | Stage 4 diff read |
| app/src/app/Onboarding.cpp | 59 | 1-59 | Stage 4 diff read; main.cpp:257-283 read for context |
| app/src/app/Onboarding.hpp | 24 | 1-24 | |
| app/src/app/OverloadAnalyzer.cpp | 369 | 1-369 | |
| app/src/app/OverloadAnalyzer.hpp | 134 | 1-134 | |
| app/src/app/Studio.cpp | 597 | 1-597 | Stage 4 diff read; ObsEngine.cpp:1865-1935 read for loadCollection failure semantics |
| app/src/app/Studio.hpp | 117 | 1-117 | Stage 4 diff read |
| app/src/core/AppSettings.cpp | 316 | 1-316 | Stage 4 diff read |
| app/src/core/AppSettings.hpp | 82 | 1-82 | Stage 4 diff read |
| app/src/core/AsyncFileAppender.cpp | 148 | 1-148 | new in Stage 4 |
| app/src/core/AsyncFileAppender.hpp | 74 | 1-74 | new in Stage 4 |
| app/src/core/HostStats.cpp | 347 | 1-347 | Stage 4 diff read (on-demand GPU counters) |
| app/src/core/HostStats.hpp | 132 | 1-132 | Stage 4 diff read |
| app/src/core/JsonStore.cpp | 141 | 1-141 | |
| app/src/core/JsonStore.hpp | 33 | 1-33 | |
| app/src/core/Log.cpp | 561 | 1-561 | Stage 4 diff read (lock-free ring, F-01 fix) |
| app/src/core/Log.hpp | 53 | 1-53 | Stage 4 diff read |
| app/src/core/Paths.cpp | 136 | 1-136 | |
| app/src/core/Paths.hpp | 30 | 1-30 | |
| app/src/core/ProcessStats.cpp | 153 | 1-153 | Stage 4 diff read |
| app/src/core/ProcessStats.hpp | 76 | 1-76 | |
| app/src/core/SecretStore.cpp | 140 | 1-140 | Stage 4 diff read |
| app/src/core/SecretStore.hpp | 37 | 1-37 | Stage 4 diff read |
| app/src/core/TestMedia.cpp | 203 | 1-203 | |
| app/src/core/TestMedia.hpp | 19 | 1-19 | |
| app/src/events/EngineEvents.cpp | 57 | 1-57 | |
| app/src/events/EngineEvents.hpp | 17 | 1-17 | |
| app/src/events/EventBus.cpp | 201 | 1-201 | |
| app/src/events/EventBus.hpp | 120 | 1-120 | |
| app/src/events/TestEvents.cpp | 113 | 1-113 | |
| app/src/events/TestEvents.hpp | 21 | 1-21 | |
| cmake/hook/helpers.cmake | 36 | 1-36 | Stage 4 diff read |
| cmake/spindle-inject.cmake | 38 | 1-38 | |

## Findings

### COR-1 (P2, CONFIRMED): "Recovered" is announced when an output stops, not when the problem clears
- Where: app/src/app/OverloadAnalyzer.cpp:168-169, 184-191, 193-194, 214-222, 287-290; app/src/app/HealthMonitor.cpp:320-329
- What: The output-bound causes (Network, Reconnect, Disk, DiskSpace) return `level=None, aboveOff=false` as soon as their output is no longer live or recording. `apply()` reads that as the condition going away. After `clearAfter` (5) evaluations it adds a `Recovered` event with `announce = st.episodeAnnounced`. HealthMonitor turns that into `notify("info", "Recovered: <title>.")`. Nothing tells "the output ended" apart from "the condition cleared", and `reset()` is never called.
- Failure scenarios:
  1. The user records to a drive with 8 GB free. DiskSpace is raised and announced ("Recording drive almost full. 8.0 GB free..."). The user stops recording. About 5 to 8 s later, the app shows "Recovered: Recording drive almost full." The drive is just as full, and the next recording will hit the same limit.
  2. The stream drops and is reconnecting. Reconnect is raised as Critical and announced. Reconnecting fails, and Studio shows the error (`Studio.cpp:75-76`). About 5 s later, "Recovered: Stream reconnecting." replaces the error. Studio's own comment (Studio.cpp:63) says a later notice replaces an earlier one on screen. The streamer is told the stream recovered when it actually failed.
  3. Network: a stream with a raised "connection can't keep up" warning is stopped by the user, and "Recovered: The connection can't keep up." follows.
- Evidence:
  - OverloadAnalyzer.cpp:193: `if (!b.recording || m_recordStart < 0 || ...) return r;`, which returns the default Reading (None / aboveOff=false).
  - OverloadAnalyzer.cpp:215: `if (b.recording && b.diskKnown) {`, so there is no reading when not recording.
  - OverloadAnalyzer.cpp:287-290: `if (++st.below < m_tuning.clearAfter) return; ... m_events.append({OverloadEvent::Kind::Recovered, recovered, st.episodeAnnounced});`
  - HealthMonitor.cpp:323-324: `emit m_studio->notify(QStringLiteral("info"), QStringLiteral("Recovered: %1.").arg(ev.issue.title));`
- Suggested fix: when the output a cause depends on ends (stream no longer live or reconnecting, recording inactive), clear that cause silently, or end it with a separate "ended" kind that is not announced as a recovery. Announce `Recovered` only while the output is still running.

### COR-2 (P2, CONFIRMED): Process family is found by parent PID alone, so a reused PID pulls unrelated process trees into "Spindle Studio"
- Where: app/src/core/ProcessStats.cpp:42-52 (scan), used by 91-143 (sample)
- What: `scan()` adds every process whose `th32ParentProcessID` is a family PID, repeating until nothing changes. Windows keeps the parent PID after the parent exits, and PIDs are reused. The scan never checks that a child started after the family member whose PID it names. The creation-time check in `sample()` (lines 111-119) only guards against the member's own PID being reused later. It does not catch a wrong parent link.
- Failure scenario: explorer.exe's parent (userinit.exe) exits at logon, and its PID is later reused by spindle-studio.exe or one of its Chromium helper processes. Any orphaned process works the same way. On the next scan, explorer.exe and its whole subtree (every app started from the Start menu or taskbar) join the "family". From then on:
  - the status strip and Insights show their CPU, private bytes, working set and process count as Spindle Studio's;
  - per-app GPU 3D (HostStats.cpp:291-341) includes them;
  - session records save the inflated `peak_app_cpu` and `avg_app_cpu` (HealthMonitor.cpp:385-396).
  The wrong family is rebuilt on every rescan for as long as the PID clash lasts. With short-lived browser helpers spawning often, the chance of a clash is not negligible.
- Evidence:
  - ProcessStats.cpp:47: `if (!family.contains(e.pid) && family.contains(e.parent) && e.pid != e.parent) {`
- Suggested fix: during the scan, read each candidate's creation time (OpenProcess with PROCESS_QUERY_LIMITED_INFORMATION, then GetProcessTimes). Accept a child only if it was created at or after its parent family member. Store that creation time as `Member::created` so `sample()` does not need to learn it again.

## Checked and fine
- Lock-free log ring, F-01 fix confirmed (app/src/core/Log.cpp:45-302):
  - The producer claims k consecutive tickets by checking only the last slot (201-215). This is sound because the consumer releases slots strictly in ticket order (286-287).
  - Ordering: the consumer's release store and the producer's acquire load give a happens-before relation from the consumer's data read to the producer's overwrite.
  - A stale `pos` cannot produce a false "full" result (diff<0 only when the slot really is unconsumed).
  - A full ring drops and counts the message, never waits (207-211).
  - Messages split across slots are joined before `scrub()`, so a secret that spans a slot boundary is still matched (279-283).
  - Sleep and wake handshake (326-331) has a 100 ms timeout backstop.
  - `uninstall()` (451-473) joins the writer before turning off `accepting`. A late producer cannot SetEvent a closed handle, because the writer clears `g_writerSleeping` before exiting. main.cpp calls `uninstall()` after `engine->shutdown()`.
  - The crash filter uses try_lock and skips the writer thread (394-406).
- Scrubbing (Log.cpp:99-163):
  - URL userinfo is removed (greedy match up to the last '@'), and the path, query and fragment are stripped.
  - `file:///` paths are collapsed; drive paths (`C:/`) are not touched, because the scheme needs at least 2 characters.
  - JSON `"*password|token|key..."` values and `name=value` secrets are redacted.
  - F-04 confirmed: Diagnostics now runs the encoder JSON and server through `sanitize()` (Diagnostics.cpp:94-104) and flushes the async log before reading its tail (44).
- HealthMonitor shutdown, F-02 confirmed (HealthMonitor.cpp:210-235):
  - `cancel()` is checked between sample parts (HostStats.cpp:138-149), and the worker is disconnected before `quit()`.
  - If the thread does not stop in 5 s, the heap QThread is leaked instead of destroyed, so there is no abort. The worker is deleted by `finished`→`deleteLater` on its own thread.
  - Queued `rescanFamily`/`setGpuWanted` posted during teardown are discarded with the worker.
  - Only the first monitor sets `g_instance` (188-189).
- On-demand GPU counters, F-17 confirmed:
  - `updateDetail()` (251-259) turns them on for Insights viewers, a connecting or live stream, or an active recording.
  - `HostWorker::setGpuWanted` keeps the choice made before `begin()` (150-160, 128-129).
  - `HostSampler::setGpuWanted` resets priming, and `primeGpu()` takes the first collection at once (HostStats.cpp:88-104).
  - The skip path is at HostStats.cpp:247-251.
  - InsightsPage toggles demand in show/hide events and guards against a torn-down monitor.
- AsyncFileAppender (app/src/core/AsyncFileAppender.cpp):
  - Queue bounded with one warning per overflow episode (30-59).
  - FIFO order including removes and markers (61-87, 98-124).
  - The destructor drains even while paused (106-108).
  - Rotation to `.old` (135-139).
  - The return value (S4-21) is already known.
- Onboarding (app/src/app/Onboarding.cpp:15-57):
  - The new collection name never overwrites an existing file (35-37).
  - The "Default" profile insert can only replace a profile when `onboardingComplete` is false. Per main.cpp:261-283, that only happens on a first run or with damaged settings, where the in-memory "Default" is the freshly made one.
- Studio (app/src/app/Studio.cpp):
  - Collection switch and create refuse while outputs are active and save first (198-263).
  - A failed engine load after `clearCollection()` cannot overwrite the old file, because `ObsEngine::saveCollection` refuses after `m_unloadFailed`.
  - The stream key is read, used and blanked (512-529), and registered for log redaction through SecretStore (SecretStore.cpp:86, 109).
- AppSettings: new keys (studio_mode, scene_view, automation_view, hotkeys, buffer_floor_ms) round-trip, with clamping and whitelisting on load (AppSettings.cpp:101, 213-217, 234-240, 253-287).
- JsonStore:
  - Refuses to write over a newer schema (106-112).
  - Keeps a damaged main file and uses the backup (84-98).
  - Saves atomically through QSaveFile (126-137).
- ProcessStats: the CPU share now uses `GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)` (85), which matches `GetProcessTimes` across processor groups.
- EventBus and EngineEvents:
  - Duplicate-id memory is bounded at 1024 (EventBus.cpp:162-176).
  - Studio events are published only on real state changes, and QPointer guards are used (EngineEvents.cpp:13-55).
  - Test events are always `fake` (TestEvents.cpp:38).
- Build glue:
  - Version and stage come from one place for BuildInfo, the .rc and the manifest (CMakeLists.txt:9-17, 46-50).
  - The win-capture helper ordering only adds dependencies when all three targets exist (helpers.cmake:27-30).
  - The inject hook runs once and only for the top-level obs-studio project (spindle-inject.cmake:22-31).

## Not reviewed
- None. Every file in the bundle was read in full at 47209a9. ChromiumSwitches.* and GlobalHotkeys.* also changed under app/src/core in Stage 4. They are not in this bundle's file list and were not reviewed here.
