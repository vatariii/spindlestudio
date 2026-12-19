# Stage 4 findings register

This register covers every finding from the independent audit (F-01 to F-28), the findings Studio's own Stage 4 work turned up (S4-01 to S4-31, O-items), the findings from the full source coverage review (A05: ENG, UIA, UIB, UIC, QAL, QA4, SPD, TNK in the first round; COR, MUS, TWI, AUT, AST, QAX in the second), and the reviews of those fixes (RV).

Field conventions:

- **HEAD** is where the defect sits in the audited commit `803e44e` (path:line).
- **Reproduction** says how the defect was shown before the fix. "Code reading" means it was traced in the source, not run.
- **Commit** is the local `develop` commit that carries the fix. Commits after `803e44e` are listed at the end.
- **Regression** is the command that checks the fix and the artifact it writes. The Stage 4 runner is `scripts/run-qa-stage4.ps1 -BuildDir build/x64-dev -OutRoot C:\SpindleQA\<dir> -Only <steps>`. For `s4findings`, the variable `SPINDLE_QA_FINDINGS` limits the run to some IDs (for example `F-04,F-11`).
- **Status** is one of: fixed and verified, fixed (fixture only), fixed (code review only), not fixed (documented), blocked, failed, deferred.

Unless a line says otherwise, the numbers quoted under "Evidence" come from the final regression on `47209a9`, log 405, output `C:\SpindleQA\s4-fin-stage4`. Results from builds before the build-time stamp (QAL-7) say `803e44e` in their `app` field. That stamp was stale: it was taken when CMake was configured. The commit each run tested is the one named in this register and in the log index.

Reference hardware for timings: Intel Core i9-14900F (32 logical processors), NVIDIA GeForce RTX 4070 Ti SUPER, Windows 11 26H2.

## Audit findings F-01 to F-28

### F-01 (P0) Logging blocked libobs threads

- **HEAD:** `app/src/core/Log.cpp:119`. `writeLine` was called from `obsLogHandler` (:107) and took `g_mutex` (:87). It also ran the redaction regex and allocated (:98), and called `fflush` (:104), all on the thread that logged.
- **Verdict:** confirmed.
- **Reproduction:** code reading. No stall was observed before the fix.
- **Decision:** replace the handler with a fixed ring of slots that never blocks. A writer thread drains, redacts and writes the lines. When the ring is full, lines are dropped and counted, never waited for. A crash handler flushes what is queued.
- **Fix:** `Log.cpp` (`enqueue` claims a slot by CAS; `writerLoop` runs below normal priority; `crashFilter`, `flush`); 4096 slots of 488 bytes.
- **Commit:** `6fd6111`.
- **Regression:** `s4findings` with `F-01`. The QA pauses the writer and sends 10,000 messages from 4 threads.
- **Evidence:** 3,973 lines accepted and 6,027 rejected. The dropped counter and the drop notices agree (6,027 each). Enqueue p50 0.2 µs, p99 2.4 µs, p99.9 4 µs, max 21.3 µs: below the 50 µs gate. No canary secret reached the log.
- **Residual risk:** when the writer stalls past 4,096 lines, lines are dropped (counted and reported). Lines longer than a slot are cut.
- **Status:** fixed and verified.

### F-02 (P0) HealthMonitor destroyed a running thread

- **HEAD:** `app/src/app/HealthMonitor.cpp:197`. After `m_thread.wait(5000)` timed out, the member `QThread` was destroyed while it was still running.
- **Verdict:** confirmed.
- **Reproduction:** code reading, then QA. A sampler stalled for 9 s keeps the thread past the wait.
- **Decision:** cancel and disconnect the sampler, wait 5 s, then leave a thread that is still running to finish on its own. It is never destroyed or terminated. A warning is logged.
- **Fix:** `HealthMonitor::~HealthMonitor` and `cancel()`; the thread is a heap object that is leaked on purpose.
- **Commit:** `6fd6111`.
- **Regression:** `s4findings` with `F-02`.
- **Evidence:** the destructor returned after 4,999 ms with a 9 s stall. The thread finished 4,005 ms later. The warning was logged and the app's own monitor was untouched. With no stall the destructor takes 1 ms.
- **Residual risk:** a stuck sampler keeps one thread alive until the process exits. Because the sampler is cancelled and disconnected, it cannot reach freed objects.
- **Status:** fixed and verified.

### F-03 (P0) Callbacks, blocking connections and shutdown waits

- **HEAD:** `app/src/engine/ObsEngine.cpp:713` (`BlockingQueuedConnection` to `addSceneRef`), `:586-587` (recording stop loop with `os_sleep_ms(50)` for up to 10 s), `ObsEngineStream.cpp:473` (stream stop wait for up to 5 s).
- **Verdict:** partly confirmed.
  - Confirmed: the blocking connection could deadlock; the browser control clamp was applied one frame late; the UI froze for up to 10 s on quit.
  - Disproven: capturing raw `this` in queued lambdas is safe, because Qt drops events posted to a context object that is destroyed. Browser update re-entry is not recursive, because libobs defers the update to the next video tick.
- **Reproduction:** thread tracing in code. The quit freeze was reproduced by the quit QA before the fix.
- **Decision:** queued connection with guards; clamp applied before the update; quit made asynchronous, so the window stays responsive and disabled while outputs stop.
- **Fix:** `ObsEngine.cpp` (`onSourceCreate` queued with `m_started && !m_shuttingDown && !obs_source_removed`; thread-local re-entry guard); `ObsBrowserEvents.cpp` `clampBeforeUpdate`; `MainWindow::closeEvent`, `setQuitting`, `quitTick`.
- **Commits:** `240a7e2` (engine), `1965291` (quit).
- **Regression:** `s4quit` (quit while recording, then ffprobe of the file).
- **Evidence:** quit while recording was confirmed; the window was held and disabled; the recording finished 763 ms after the confirmation; the file is complete (3.48 s, 208 video packets).
- **Residual risk:** deferred source updates still cost time on the graphics thread (O-5). A close while streaming to a live server was not run, because public broadcast is owner-gated (A01).
- **Status:** fixed and verified (the stream case is fixture only).

### F-04 (P0) Diagnostics leaked URL credentials and encoder secrets

- **HEAD:** `app/src/app/Diagnostics.cpp:27-28`. The URL regex kept `user:pass@host` (`\2`). The encoder settings JSON at :96 (and the stream settings at :99-101) was not sanitized.
- **Verdict:** confirmed.
- **Reproduction:** QA on the build before the fix (log 316, `C:\SpindleQA\s4-find1`). Redaction leaked canaries c1-c8 and c13, and they also reached the log file. The report leaked c3, c6, c7, c8 and c13.
- **Decision:** one scrubber for logs and reports. URLs are reduced to `scheme://host/...` (userinfo up to the last `@`, IPv6 hosts, 1-3 slashes). JSON values and `name=value` / `name: value` pairs for secret-like names are redacted. Reports also remove the home folder and the account name.
- **Fix:** `Log.cpp` scrub; `Diagnostics.cpp` sanitize (the duplicate URL regex was removed).
- **Commit:** `6fd6111`.
- **Regression:** `s4findings` with `F-04` (13 canaries).
- **Evidence:** 0 leaks through log redaction, sanitize, the log file or the exported report; ordinary text unchanged.
- **Residual risk:** a secret under a name the scrubber does not know, in free text, is not recognized. Reports are still meant for the owner to read before sharing.
- **Status:** fixed and verified.

### F-05 (P0) Spindle control pipe: impersonation and endless retries

- **HEAD:** `app/src/music/SpindleControl.cpp:346`. `connectToServer` opened the pipe with default impersonation. A refused connection was retried forever (:397-398).
- **Verdict:** confirmed. Partly mitigated before the fix, because Studio already checked the server before sending data. The Spindle server does not impersonate clients.
- **Reproduction:** code reading.
- **Decision:** open with `SECURITY_IDENTIFICATION`; check that the server runs as the same user in the same session before the socket is used; retry only on `PIPE_BUSY`. Access denied stops retries until the user clicks "Try again".
- **Fix:** `SpindleControl.cpp` (`CreateFileW` with SQOS, `serverIsSameUserAndSession`); `MusicPage` "Try again".
- **Commit:** `3388cf9`.
- **Regression:** `s4findings` with `F-05` (a fake pipe owner that denies access).
- **Evidence:** state "refused" after 4 s with 1 attempt; 2 attempts after "Try again"; the pipe never connected.
- **Residual risk:** a pipe served by another Windows account or session needs a second account or an elevated helper. Those identity checks are covered by code review and the same-account positive path only.
- **Status:** fixed and verified (the cross-account case is code review only).

### F-06 (P1) Overlay messages lost while the page loads

- **HEAD:** `app/src/overlay/LiquidGlassOverlay.cpp:1178-1179` (`++m_delivered` on `proc_handler` success; preview :1170-1171) and `app/src/engine/ObsBrowserEvents.cpp:58` (`javascript_event` reported "delivered").
- **Verdict:** confirmed, with a correction. `proc_handler_call` returns true even when the page has not loaded, so the delivered counts were too high. Messages sent during a load were lost. There was no channel from the page back to Studio.
- **Reproduction:** negative control in QA. With snapshots held back, a reload followed by 10 messages and a delete at t=0 leaves the page empty: all 12 dispatched messages are lost.
- **Decision:** the page keeps a generation and sequence. Studio sends a snapshot resync after a reload, on preview attach, and for new or newly visible sources, at fixed delays, plus a heartbeat.
- **Fix:** `LiquidGlassOverlay.cpp` (`requestSync`, `syncFrame`, `kSyncDelaysMs`); bridge `app/resources/res/overlay/lgm-studio-bridge.js` version 2.
- **Commit:** `56da29c`.
- **Regression:** `s4overlaysync` (cases A-C plus control D); `node tests/overlay/bridge.test.mjs`.
- **Evidence:** logs 359 and 361, 3 runs each. With resync the page converges in 556-628 ms; no removed message is shown; nothing stale comes back. Control D: the page stays empty. Bridge tests 16/16. Final regression: PASS.
- **Residual risk:** recovery depends on a snapshot reaching the page after it has loaded. A page that loads in more than the last resend delay waits for the next heartbeat.
- **Status:** fixed and verified.

### F-07 (P1) Overlay queue blocked behind avatar downloads

- **HEAD:** `LiquidGlassOverlay.cpp:1155`. The pump waited up to `kAvatarWaitMs` 1500 (:38) for the avatar of the message at the head of the queue. A delete or clear waited behind it.
- **Verdict:** confirmed.
- **Reproduction:** QA with a slow avatar fixture (test hook `ChatAssets::addTestAvatar`, no network).
- **Decision:** moderation never waits. A message waits at most 1.5 s for its picture and is then sent without it; the picture is patched in when it arrives. Deleted or cleared messages are purged from the queue.
- **Fix:** `enqueue`, `onAvatarReady`, `purgePending`; bridge `patchAvatar`.
- **Commit:** `56da29c`.
- **Regression:** `s4overlaysync`.
- **Evidence:** delete, clear-user and clear were dispatched in 0.023-0.080 ms (gate < 10 ms). The held queue went 3 → 2 → 1 → 0. The held message was sent at 1,500-1,516 ms without its picture. The patch took 0.12-0.13 ms and appeared on the page 26-65 ms later. Removed messages were never sent or shown.
- **Residual risk:** a message whose picture is slow appears without it for up to 1.5 s.
- **Status:** fixed and verified.

### F-08 (P1) Alert first-play dropout and audio skew; fader overwrite

- **HEAD:** `app/src/alerts/AlertEngine.cpp:1270` (blind `kPreloadMs` 300, :31); `app/src/engine/ObsAlertStage.cpp:343-344` (fallback overwrote the fader volume); :389/:391/:393 (visibility changed item by item).
- **Verdict:** confirmed. Root cause of the skew: `ffmpeg_source` anchors audio when the file opens, and a sound-only source keeps a stale `timing_adjust` across alerts less than 2 s apart (up to ±100 ms). The audit's "MediaState Opening" explanation does not apply to local files.
- **Reproduction:** alert stress QA (20 alerts: 8 spaced, 12 back to back) against a plain-file baseline, with and without a steady tone, measured in the recording.
- **Decision:** start an alert only when its first frames are decoded; start on the graphics thread; change visibility atomically; refuse the gain-filter and fader fallbacks instead of overwriting the user's volume.
- **Fix:** `ObsAlertStage.cpp` (`ready()`, `runProgramStart` through `obs_queue_task`, `setItemsVisible` with `atomic_update`); `AlertEngine.cpp` readiness poll.
- **Commits:** `240a7e2`, `d7bc215`.
- **Regression:** `scripts/run-qa-stage4.ps1 ... -Only baseline,alertstress,alertstress-tone -Load 28 -Repeat 2`.
- **Evidence:** log 398 (build 393): 80/80 alerts found; 0 burst gaps, 0 slips, 0 tone gaps; faders unchanged. Median alert-minus-baseline 11.4-20.2 ms (gate |median| ≤ 25 ms); p95 12.2-20.6 ms (gate ≤ 40 ms).
- **Failed evidence (kept):** log 415 (final regression on `47209a9`). 80/80 alerts found; medians 6.6-17.8 ms and p95 13.8-20.8 ms, all within the gates; faders unchanged. Run 1 with the steady tone FAILED: libobs added 106 ms of buffering because the steady-tone source was late, which left one 105 ms gap in the tone and one alert with a 43 ms spacing slip (S4-27). Run 2 passed every check.
- **Residual risk:** alerts start about 11-21 ms later than a plain file. One earlier run missed the median gate (S4-06). Under load, libobs can still raise its own buffering (S4-05).
- **Status:** fixed and verified.

### F-09 (P1) Twitch 429 handling and EventSub subscription bursts

- **HEAD:** `app/src/twitch/TwitchApi.cpp:175` (429 treated as a permanent error, `Retry-After` ignored); `app/src/twitch/EventSubClient.cpp:741` (every subscription type sent at once).
- **Verdict:** confirmed.
- **Reproduction:** code reading; mock server in the self-test.
- **Decision:** tell a subscription limit apart from rate limiting; report "Try again in N s"; read rate-limit headers; at most 4 subscriptions in flight; requeue rate-limited requests.
- **Fix:** `TwitchApi.cpp`, `TwitchHttp.cpp` (`rateLimitRemaining`, `rateLimitResetMs`), `EventSubClient.cpp` (`kMaxSubsInFlight`, `sendNextSubscriptions`).
- **Commit:** `4d9e65a`.
- **Regression:** stage 2 runner, step `twitch` (self-tests).
- **Evidence:** log 399 and log 416 (final). PASS, including the 429 and in-flight checks.
- **Residual risk:** pacing against the real Twitch servers has not been observed. That needs the owner's account (A01).
- **Status:** fixed (fixture only).

### F-10 (P1) Spindle control lease, handshake timeout and oversized frames

- **HEAD:** `SpindleControl.cpp:408` (`session.open` had no timer; `checkTimeouts` :586 covered only `m_pending`); :519 (renew conflict ignored); :450 (oversized inbound frame silently skipped); :532-533 (oversized outbound frame queued and never sent).
- **Verdict:** confirmed. The Spindle server answers a renew with a conflict after it restarts.
- **Reproduction:** code reading; QA with a fake owner.
- **Decision:** open timeout; a renew conflict raises "lease lost"; an inbound frame over 64 KiB is a protocol violation and closes the connection; an outbound frame over 64 KiB is refused before it is queued.
- **Fix:** `SpindleControl.cpp` (`kOpenTimeoutMs`, renew, `checkTimeouts`).
- **Commit:** `3388cf9`.
- **Regression:** `s4findings` with `F-10`.
- **Evidence:** handshake timeout 7,030 ms after the drop; lease expiry noticed after 2,425 ms; 2 lease losses; 1 renew conflict answered; 1 protocol violation; 1 restart seen; outbound frames over the limit rejected and under the limit accepted.
- **Residual risk:** none known on the Studio side. Server items are in A04 (SPD).
- **Status:** fixed and verified.

### F-11 (P1) Overlapping temporary visibility in automation

- **HEAD:** `app/src/automation/AutomationEngine.cpp:870-872`. Every run started its own single-shot timer that restored the `before` state, so overlapping runs restored each other's state.
- **Verdict:** confirmed.
- **Reproduction:** QA on the build before the fix (log 316): saving while a source was temporarily hidden wrote `visible=0` (this is O-7).
- **Decision:** one record per source; a manual change wins over the timer; revert on collection change and before the final save; the saved file keeps the original state while an override is active (engine contract 1.15 `holdSavedVisibility`).
- **Fix:** `AutomationEngine` (`TempVisibility`, `restoreOne`, `restoreDueVisibility`, `revertTemporaryVisibility`); `ObsEngine::holdSavedVisibility`.
- **Commits:** `0457619`, `240a7e2`.
- **Regression:** `s4findings` with `F-11`.
- **Evidence:** overlap: hidden past the first end, shown after the second end. Manual change kept and logged. Collection switch and final save left nothing temporary. Save while hidden: live 0, saved 1.
- **Residual risk:** `restoreOne` compares the current state with the remembered one. If a user changes a source and changes it back within the same window, Studio cannot tell, and the timer restores it (an ABA case; low impact).
- **Status:** fixed and verified.

### F-12 (P1) Cooldown spent before acceptance; full clear at 5,000 users

- **HEAD:** `AutomationEngine.cpp:596` (`m_lastRun` set before the run was queued; dropped at :715); :599-600 (`m_lastUser.clear()` at 5,000 entries).
- **Verdict:** confirmed.
- **Reproduction:** code reading.
- **Decision:** charge the cooldown only when a run is accepted; refund it when a run is dropped or blocked; prune expired entries first, then the oldest, down to 4,500.
- **Fix:** `consider`, `refundCooldown`, `pruneUserCooldowns`.
- **Commit:** `0457619`.
- **Regression:** `s4findings` with `F-12`.
- **Evidence:** 2 dropped runs left their cooldown free; queued runs were charged; a run blocked by preflight was recorded as "not run". Prune: 5,000 → 4,001 after expired entries, 4,500 after a full prune, oldest 501 removed, live entries kept.
- **Residual risk:** none known.
- **Status:** fixed and verified.

### F-13 (P1) Reward refresh failures and missed earlier redemptions

- **HEAD:** `app/src/automation/Rewards.cpp:208` (a failed refresh lost the queued refresh with no retry; :220-225 for the second call); :463/:477 (the inbox was filled only from live events).
- **Verdict:** confirmed.
- **Reproduction:** QA on the build before the fix (log 316). A failing backlog was read 8 times in 16 s at about 2.1 s gaps, because any refresh success reset the backoff (S4-16).
- **Decision:** retry with backoff; load the unfulfilled backlog page by page and merge it with live events; reset the backoff only on a complete backlog or an empty inbox.
- **Fix:** `Rewards.cpp` (`refreshFailed`, `scheduleRetry`, `hydrateInbox`, `fetchBacklog`, `finishBacklog`).
- **Commit:** `0457619`.
- **Regression:** `s4findings` with `F-13`.
- **Evidence:** failing backlog gaps 2,050 / 4,072 / 8,061 ms (4 reads in 16 s); list retry gaps 2,020 / 4,027 ms; 120 redemptions loaded through cursors "", c1, c2; race between live event and backlog: 119 in the inbox, the live copy kept.
- **Residual risk:** pacing against the real API has not been observed (A01).
- **Status:** fixed (fixture only).

### F-14 (P1) Token refresh used the wrong client ID; token clearing

- **HEAD:** `app/src/twitch/TwitchAuth.cpp:573` (refresh used `m_clientId`; revoke at :781) although `m_tokenClientId` existed (:142/:394); :714-715 (tokens cleared with `QString::clear`).
- **Verdict:** confirmed.
- **Reproduction:** code reading; mock in the self-test.
- **Decision:** refresh and revoke with the client ID that issued the token; wipe owned buffers on a best-effort basis.
- **Fix:** `TwitchAuth.cpp` (`apiClientId`, refresh, revoke, mismatch log); `SecretStore.cpp`.
- **Commit:** `4d9e65a`.
- **Regression:** stage 2 runner, step `twitch-auth` (13 mock checks).
- **Evidence:** log 399 and log 416 (final): PASS.
- **Residual risk:** wiping cannot reach copies inside Qt or Windows; it is best effort, not guaranteed erasure. The coverage review (TWI-3) found that the live access and refresh tokens are not zeroed at all: the log scrubber keeps a reference to every token for the whole run, so that a late log line can still be redacted, and `wipe()` then only drops Studio's own reference. The code comments now say so. Only the stored credential blobs are zeroed. A retired token stays in process memory until Studio exits.
- **Status:** fixed (fixture only) for the client ID; token wiping is limited as described.

### F-15 (P1) Recording with no free space; wrong message on collection switch

- **HEAD:** `app/src/engine/ObsEngine.cpp:2439-2440` (0 free bytes passed the check); :1619 ("Stop recording..." shown also while streaming; `Studio.cpp:206`, `:236`).
- **Verdict:** confirmed.
- **Reproduction:** code reading; QA with a free-space override.
- **Decision:** refuse to record when the drive is full or has less than 512 MB; warn when free space is unknown; name the outputs that must stop.
- **Fix:** `ObsEngine.cpp` (`kMinRecordFreeBytes`, `freeBytesFor`, `stopOutputsFirstText`).
- **Commit:** `240a7e2`.
- **Regression:** `s4findings` with `F-15`.
- **Evidence:** full drive: "The recording drive is full." Low drive: "Less than 512 MB is free on the recording drive (100 MB)." Unknown space: started with a warning. Switch while recording: "Stop recording before switching scene collections."
- **Residual risk:** none known.
- **Status:** fixed and verified.

### F-16 (P1) Stale stage, version and CEF licensing

- **HEAD:** `app/CMakeLists.txt:15` (stage "Stage 2 preview"; version 0.3.0 at :9-11); `app/cmake/spindle-studio.manifest:3` (0.1.0.0); `LICENSES/THIRD_PARTY.md:68-70` (out-of-date obs-browser/CEF entry).
- **Verdict:** confirmed.
- **Reproduction:** reading the built executable's resources.
- **Decision:** one version source in CMake; the manifest is generated from a template; CEF licence row added; `dxil.dll` listed (found by the module inventory).
- **Fix:** `app/CMakeLists.txt`, `app/cmake/spindle-studio.manifest.in`, `LICENSES/THIRD_PARTY.md`, `docs/DEPENDENCIES.md`.
- **Commit:** `684f884`.
- **Regression:** clean build plus `python -I tests/tools/inventory/license_inventory.py` (see the closeout for the clean-build record).
- **Evidence:** FileVersion and ProductVersion 0.4.0; manifest 0.4.0.0 (after build 246). Clean build: an offline clone of `046b218` (every submodule level from the local pinned checkout, the hash-pinned dependency packages copied, nothing downloaded) configured and built with no errors and no C4 warnings (log 474); its exe says FileVersion and ProductVersion 0.4.0 and stamp `046b218`, not dirty. On that build `s4switches` and `s4quiet` passed (log 475), and the licence inventory mapped every loaded module and every shipped binary to a component listed in `LICENSES/THIRD_PARTY.md` (exit 0).
- **Residual risk:** `dxil.dll` redistribution terms need the owner's review before a public package (A04).
- **Status:** fixed and verified; packaging terms deferred to A04.

### F-17 (P2) GPU counters queried all the time

- **HEAD:** `app/src/core/HostStats.cpp:233` (`PdhCollectQueryData` on every sample through `readCounters` :126); :48 (`GPU Engine(*)` wildcard).
- **Verdict:** confirmed. Only the Insights page uses the GPU figures.
- **Reproduction:** QA counts the GPU queries per phase.
- **Decision:** query the GPU counters only while Insights is shown.
- **Fix:** `HostStats` (`setGpuWanted`, `primeGpu`); `HealthMonitor::setDetailWanted`; `InsightsPage` show/hide.
- **Commit:** `6fd6111`.
- **Regression:** `s4insights`.
- **Evidence:** logs 401 and 403, and the final regression: 0 queries while hidden (twice), 30.1 a minute while shown. Each GPU read takes about 1.6 ms of wall time. At HEAD this cost was paid every 2 s regardless.
- **Residual risk:** none known.
- **Status:** fixed and verified.

### F-18 (P2) Slow work on the UI thread

- **HEAD:** `LiquidGlassOverlay.cpp:515` (`checkFolder` in `state()`, SHA-256 at :144); `AlertEngine.cpp:502` (`probeMedia`); `AutomationEngine.cpp:1062` (`appendAuditFile` :1080-1093); `app/src/music/GsmtcReader.cpp:905` (`thread.join` on the UI thread, :897-899).
- **Verdict:** confirmed.
- **Reproduction:** code reading; QA timings.
- **Decision:** move each item off the UI thread: overlay setup and folder checks on a worker; media probes in the background; audit lines through a bounded asynchronous appender; the media-session reader stops without a join on the UI thread.
- **Fix:** overlay `setUp` and `startSourceCheck`; `AlertEngine::checkInBackground`; `AsyncFileAppender`; `GsmtcReader::requestStop`.
- **Commits:** `56da29c`, `d7bc215`, `6fd6111`, `3388cf9`.
- **Regression:** `s4nowplaying`; `s4chatstall`; `qa-alerts`.
- **Evidence:** media-session stop at most 0.01 ms on the UI thread, restart at most 1.92 ms, 12/12 restarts running. Chat stall test PASS (1,000 lines, Chat page and dock).
- **Residual risk:** `scan()` still reads `script.js` on the UI thread once per change (O-6). `AssetLibrary::relinkFolder` still checks files on the UI thread after the user accepts a relink.
- **Status:** fixed and verified (two residuals documented).

### F-19 (P2) Settings side cards clipped

- **HEAD:** `app/src/ui/SettingsPage.cpp:376` (side column fixed at 300 px); :186 (navigation fixed at 232 px).
- **Verdict:** confirmed from the audit's screenshots.
- **Reproduction:** audit screenshots.
- **Decision:** side cards beside the form when there is room; a banner above it when there is not.
- **Fix:** `SettingsPage::placeSides`.
- **Commit:** `1965291`.
- **Regression:** `s4layout` at scales 1.00, 1.25 and 1.50.
- **Evidence:** logs 394-396 and the final regression: 23 views at 4 sizes; 0 clipped, 0 truncated, 0 squeezed, 0 covered.
- **Residual risk:** none known.
- **Status:** fixed and verified.

### F-20 (P2) Broadcast duplicate scene name and clipped canvas readout

- **HEAD:** `app/src/ui/BroadcastPage.cpp:335` (scene title beside "Program", :108); :339 (canvas label repeated from `PerformanceStrip.cpp:102`).
- **Verdict:** confirmed from the audit's screenshots.
- **Reproduction:** audit screenshots.
- **Decision:** one program label with the full name in its tooltip and accessible name; the toolbar fits its width.
- **Fix:** `BroadcastPage` (`m_programLabel`, `fitToolbar`).
- **Commit:** `dbb9498`.
- **Regression:** `s4layout`.
- **Evidence:** as F-19.
- **Residual risk:** none known.
- **Status:** fixed and verified.

### F-21 (P2) Insights render time disagreed with the status strip

- **HEAD:** `app/src/ui/insights/InsightsPage.cpp:855` (render tile updated from the 2 s host signal, :601).
- **Verdict:** confirmed.
- **Reproduction:** code reading.
- **Decision:** read the same engine snapshot as the status strip.
- **Fix:** `InsightsPage::refreshEngineReadings`.
- **Commit:** `1965291`.
- **Regression:** `s4insights`.
- **Evidence:** 160/160 samples matched over 10 s.
- **Residual risk:** none known.
- **Status:** fixed and verified.

### F-22 (P2) Chat clear signalled per row; mentions matched substrings

- **HEAD:** `app/src/chat/ChatModel.cpp:264` (`dataChanged` per row; clear at :193); :152 (substring mention match).
- **Verdict:** confirmed.
- **Reproduction:** code reading.
- **Decision:** whole-word mention matching; `dataChanged` for contiguous runs.
- **Fix:** `ChatModel` (`mentionsLogin`, `markDeleted`).
- **Commit:** `fdbeb34`.
- **Regression:** `s4findings` with `F-22`.
- **Evidence:** 5,000 rows with an active filter (500 shown): clear all 0.127 ms, clear one viewer 0.122 ms, delete one 0.125 ms (gate < 5 ms); 16 mention cases, 0 wrong.
- **Residual risk:** none known.
- **Status:** fixed and verified.

### F-23 (P2) Alerts and Music pages overflowed vertically

- **HEAD:** `app/src/ui/alerts/AlertsPage.cpp:160-162` (left column not scrollable); `app/src/ui/music/MusicPage.cpp:752` (up to 50 queue rows inline; :51, :560).
- **Verdict:** confirmed from the audit's screenshots.
- **Reproduction:** audit screenshots; first layout run (log 291: 13 clipped controls, 12 truncated buttons).
- **Decision:** tabs and scroll areas for the tall parts; focus frame for list and table views.
- **Fix:** `MusicPage` tabs and tab scroll; Alerts inspector tabs; `Theme.cpp`.
- **Commits:** `3388cf9`, `d7bc215`, `1965291`.
- **Regression:** `s4layout`; `s4nativeclip`.
- **Evidence:** as F-19; native auditions scrolled half out of view stay inside their scroll areas.
- **Residual risk:** none known.
- **Status:** fixed and verified.

### F-24 (P2) Unbounded Twitch replies; WebSocket header overwrite

- **HEAD:** `app/src/twitch/TwitchHttp.cpp:87` (`readAll` without a limit); `app/src/twitch/WebSocketClient.cpp:146` (`QHash::insert` overwrote a repeated header, :140).
- **Verdict:** confirmed (minor).
- **Reproduction:** code reading; self-test.
- **Decision:** cap replies and abort oversized ones; combine repeated headers.
- **Fix:** `TwitchHttp` (`kMaxReplyBytes`), `TwitchApi`, `WebSocketClient`.
- **Commit:** `4d9e65a`.
- **Regression:** stage 2 runner, step `twitch`.
- **Evidence:** log 399 and log 416 (final): PASS, including the duplicate-header and oversize checks.
- **Residual risk:** none known.
- **Status:** fixed (fixture only).

### F-25 (P3) Onboarding offered a "test workspace"

- **HEAD:** `app/src/ui/OnboardingDialog.cpp:38` ("Set up a test workspace", :91); `app/src/core/AppSettings.cpp:141` ("Spindle Test").
- **Verdict:** confirmed.
- **Reproduction:** code reading.
- **Decision:** production wording; new setups create "Default" or "Default N" and never replace a collection; existing "Spindle Test" profiles are kept (O-4).
- **Fix:** `OnboardingDialog.cpp`, `app/src/app/Onboarding.cpp`, `AppSettings::defaultProfile`.
- **Commits:** `1965291`, `6fd6111`.
- **Regression:** stage 1 and stage 3 runners (first run on an empty config).
- **Evidence:** the final regression passed stage 1 (12/12 plus scales) and stage 3; see the screenshot atlas.
- **Residual risk:** none known.
- **Status:** fixed and verified.

### F-26 (P3) Coalesced automation counts lost on restart

- **HEAD:** `AutomationEngine.cpp:1054` (the coalesced count was kept only in memory; returned at :1058 before `appendAuditFile`).
- **Verdict:** confirmed.
- **Reproduction:** QA on the build before the fix (log 316): 100 lines dropped during a stall, nothing reported after reload.
- **Decision:** write audit lines through the bounded appender; when lines are lost, write one notice that says how many, retried once a second.
- **Fix:** `AutomationEngine` (`reportAuditLoss`, dirty timer); `AsyncFileAppender` (S4-21).
- **Commits:** `0457619`, `6fd6111`.
- **Regression:** `s4findings` with `F-26`.
- **Evidence:** 100 lines dropped and 100 reported: "100 earlier log entries were not written: the disk fell behind." 300 entries after reload; the coalesced note survived a reload.
- **Residual risk:** when the disk falls behind, entries are dropped (and counted), never waited for.
- **Status:** fixed and verified.

### F-27 (P3) Overlay page transform saw commented-out scripts

- **HEAD:** `LiquidGlassOverlay.cpp:161` (script regex over raw HTML, comments included; :174).
- **Verdict:** confirmed. A `<head>` inside a comment put the content security policy inside the comment (fail-open), and a commented-out `script.js` passed.
- **Reproduction:** fixture cases.
- **Decision:** parse with comments, raw-text elements and attribute quoting in mind; use the first real `<head>`; refuse anything the copy cannot run safely.
- **Fix:** `LiquidGlassOverlay::transformIndex` (also S4-02).
- **Commit:** `56da29c`.
- **Regression:** `s4findings` with `F-27` (19 fixture cases).
- **Evidence:** 7 valid variants accepted with exactly one policy right after the head and the Twitch sign-in script left out. 12 refused with a clear reason: unknown script, inline script, unclosed comment, no head, script before head, meta refresh, `<base>`, `<plaintext>`, script before config, unterminated tag, unclosed script, no config.
- **Residual risk:** none known.
- **Status:** fixed and verified.

### F-28 (P3) Stale contract version comment

- **HEAD:** `app/src/engine/EngineTypes.hpp:3` (said "version 1.4" while `kContractMinor` was 9, :23).
- **Verdict:** confirmed.
- **Reproduction:** code reading.
- **Decision:** correct the comment; the contract is now 1.15 and each minor version is noted.
- **Fix:** `EngineTypes.hpp`.
- **Commit:** `240a7e2`.
- **Regression:** `baseline` step (reports the contract).
- **Evidence:** the final regression reports contract "1.15".
- **Residual risk:** none known.
- **Status:** fixed and verified.

## Findings from Studio's own Stage 4 work (S4)

| ID | Finding | Decision and fix | Commit | Evidence | Status |
|---|---|---|---|---|---|
| S4-01 | `ownLook()` read `config.js` and `script.js` on every chat message | cached `readOwnLook()` | `56da29c` | overlay QA | fixed and verified |
| S4-02 | the overlay transform accepted meta refresh, `<base>` and `<plaintext>` | refused | `56da29c` | `s4findings` F-27 cases | fixed and verified |
| S4-03 | QA analyser missed alert onsets | 1 ms RMS windows; new onset rule; `-Reanalyse` | `47209a9` | reanalysed log 256: 80/80, matches manual inspection | fixed and verified |
| S4-04 | 21 ms audio slip while libobs buffering was 0 ms | audio buffering floor source, 64 ms by default (0-200, in Settings) | `240a7e2` | logs 258, 260, 398: 0 gaps, 0 slips | fixed and verified |
| S4-05 | libobs raises buffering in 21 ms steps up to 960 ms under load | upstream behaviour; documented | - | log 254 | not fixed (documented) |
| S4-06 | one alert run missed the median gate (26.4 ms > 25 ms) | not changed retroactively; the plain-file baseline in that run drifted by one frame | - | log 260; not repeated in logs 398 and 415. Recurred once in the final regression: log 504 (28 busy threads, build 493), run 2 with tone, median 25.8 ms. The alerts sat where they do in every passing run (about -33 ms absolute); one baseline segment read -68.5 ms against about -52 ms, one frame. The gate is unchanged and the run is kept as a failure. The same command again (log 506) passed all four runs: 1 of 8 loaded runs in this regression | documented (recurs under load) |
| S4-07 | missing-file scans read plugin state while the graphics thread updated it | scans after a two-frame fence; `sceneItems()` reads a snapshot | `240a7e2`, `dbb9498` | log 273 | fixed and verified |
| S4-08 | a hidden chat view could keep the shared chat model paused | a hidden view that is not following resumes the model | `fdbeb34` | log 275 reproduced, log 277 fixed | fixed and verified |
| S4-09 | editing a rule replaced a missing scene's name with "(missing scene)" | pickers keep the remembered name | `0457619` | `s4flow` | fixed and verified |
| S4-10 | a 32.3 s wait was saved as 32,299 ms | `qRound` | `0457619` | `s4flow` | fixed and verified |
| S4-11 | status strip clipped at 1,100 px | `fitMetrics` hides lower-priority readings | `1965291` | `s4layout` | fixed and verified |
| S4-12 | `ElidedLabel` overwrote its owner's tooltip | tooltip kept | `1965291` | `s4layout` | fixed and verified |
| S4-13 | first layout run: 13 clipped controls, 12 truncated buttons | layout fixes across pages | several | log 291 before, log 394 after | fixed and verified |
| S4-14 | Alerts stage over-constrained; native stage covered rows at 1280×760 and smaller | left scroll area; `NativeClip` | `d7bc215` | `s4layout`, `s4nativeclip` | fixed and verified |
| S4-15 | native display surfaces spilled outside their parents | `AA_DontCreateNativeWidgetSiblings` and `NativeClip` | `240a7e2` | `s4nativeclip` (with a control that shows the spill) | fixed and verified |
| S4-16 | rewards backlog failure retried every 2 s forever | backoff reset only on a complete backlog | `0457619` | F-13 | fixed and verified |
| S4-17 | Audio balance stale for undecoded stereo media; mono toggle stale | follows the decoded layout | `dbb9498` | `s4audioprops` | fixed and verified |
| S4-18 | Music page cut off tabs; the e2e QA's `ensureWidgetVisible` did nothing | scroll bars as needed; QA fixed | `3388cf9` | stage 3 e2e | fixed and verified |
| S4-19 | Alerts left-column cards cut off on the right | `ColumnScrollArea`, inspector tabs | `d7bc215` | `s4layout` | fixed and verified |
| S4-20 | Audio console route buttons cut off at 1100×680 and 1280×760 | scroll as needed; balance split | `dbb9498` | `s4layout` | fixed and verified |
| S4-21 | `AsyncFileAppender::append` reported success for drops after the first | false for each drop | `6fd6111` | F-26 | fixed and verified |
| S4-22 | chat line changes must not hold the UI thread | ranged updates | `fdbeb34` | `s4chatstall`; soak trial uiLateMax 0.8 ms | fixed and verified |
| S4-23 | Chromium (CEF 150) background traffic: about 100 MB of component downloads and calls to Google each session | Studio relaunches itself with switches that turn the traffic off | `6fd6111` | `s4switches`, `s4quiet`: 0 external connections; negative control detects the traffic | fixed and verified |
| S4-24 | Windows 11 ignores timer resolution for a process with no visible window, which caused render-time tails | opt out of timer throttling while an output is active | `240a7e2` | logs 379-382: frames on time 97.8 % vs 8.5 % | fixed and verified |
| S4-25 | overlay preview covered the Chat panel's controls in short windows | preview fitted to the room left | `fdbeb34` | logs 394-396 | fixed and verified |
| S4-26 | "In , hidden." for an overlay in no scene | "Not in a scene yet." | `fdbeb34` | logs 394-396 | fixed and verified |
| S4-27 | final alert stress (log 415, run 1 with the steady tone, 28 busy threads): libobs added 106 ms of buffering when the steady-tone media source delivered audio late, leaving a 105 ms gap in the tone and a 43 ms spacing slip in one alert | upstream libobs behaviour under CPU saturation (the same mechanism as S4-05; the floor covers 64 ms, not 106). Not changed in Studio; the failed run is kept | - | log 415 (`C:\SpindleQA\s4-fin-alertstress`, run 1 FAIL, run 2 PASS); logs 260 and 398 had no buffering added under the same load. A milder form appeared in log 429 (coverage regression on build 418, `C:\SpindleQA\s4-cov-alertstress`): no buffering was added, but with the steady tone one item in each run started 21 ms late (spacing 1521 ms instead of 1500, about one 1024-sample audio packet at 48 kHz). In run 1 the late item was a plain media file ("file 3"), not an alert; in run 2 it was alert 17, which also had a 21 ms gap in its burst. The file check reported MISMATCH and the run is kept as failed evidence | not fixed (documented). Frequency: in the ten tone runs at 28 busy threads so far (logs 398, 415, 429, 443, 468; two each) an item started late in three (logs 415 run 1, 429 runs 1 and 2), and libobs added buffering in one (log 415 run 1); the final regression (log 468) had none |
| S4-28 | the final alert stress (log 468, build 457) listed 10 short stretches in the steady tone in each tone run, 2.1 to 2.6 ms each (earlier runs: 0 to 4), all under the 5 ms gate, so both runs passed | not a dropout: each stretch starts 302.5 ms after a burst onset, at the end of the 300 ms burst, and both bursts of the same alert show it (1500 ms apart is 300 whole cycles of the 200 Hz tone, so the same phase). In the raw recording the tone carries on at its level straight after the burst (peak 0.004 to 0.006 in every 1 ms window around 38.75 s, run 1); the dip appears only after the analysis's 350 Hz low-pass filter, which rings when the burst stops. How often it shows depends on the phase at which each burst ends. The gate is unchanged: a dropout of 5 ms or more is still found | - | log 468 (`C:\SpindleQA\s4-reg-alertstress`): raw and low-passed samples compared at one stretch | documented (measurement artefact) |
| S4-29 | after a recording stopped, Settings › Output could stay locked ("Locked: recording or streaming is running", Save and the studio preset disabled) although nothing was recording. Found while reviewing the screenshot atlas: log 471, the Output page after the quit-flow recording; with no recording earlier in the run (log 459, 125 %) the page was unlocked | root cause: libobs 33.0.3 sends an output's "stop" signal before its end-capture thread clears the output's active flag (`obs-output.c`, `obs_output_end_data_capture_internal` and `end_data_capture_thread`), and Studio announced the stop before releasing the output, so a listener that asked `outputsActive()` could still read true, and nothing asked again. Timing-dependent. Fix: the recording output is released before the stop is announced; its last reference waits for the end-capture thread (streaming already did this). The start-failure path has the same order now. New check in `s4studio`: on the stop announcement `outputsActive()` is false, and Settings › Output is unlocked | `5e3487b` | `s4studio` | verified: log 494 (`s4studio`: 0 outputs active at the stop, Output page unlocked); log 490 |
| S4-30 | in the comparison's W3 (GPU kept busy by a load tool) Studio's median render time was 2.5 ms above stock OBS's (log 478: 5.395 against 2.852 ms) and up to 0.6 ms above it in shorter pairs (log 480), against a gate of 0.5 ms; W1 and W2 were within or near it. Studio's output was not affected: 0 lagged frames in every W3 run, against 0.022 % for OBS in log 478 | the libobs profiler puts the whole gap in `render_displays`, the preview: 2.4 to 3.2 ms a frame for Studio in W3 (logs 478 to 485) against 0.002, 0.52 and 1.13 ms for OBS in three runs. With Studio's preview switched off (diagnostic `-NoSpindlePreview`, logs 482 to 485) W3 render falls from 5.117 to 2.277 ms, below OBS's total in every run, and `render_displays` to 0.001 ms; in W2 it costs 0.3 ms. Both apps create the display the same way (`OBSQTDisplay` against `ObsPreview`: BGRA, no depth buffer, flip-model swap chain from libobs), draw the same texture, and Studio's preview is the smaller one (1691 x 910 against 2250 x 981 physical pixels, log 486). Under a saturated GPU the present waits for the GPU; Studio's preview kept presenting about 60 frames a second, while OBS's skipped presents in at least one run (median 0.002 ms). Studio does not throttle its preview to pass the gate. While tracing this, one real difference turned up: OBS stops drawing its preview while its window is minimized (`OBSBasic::changeEvent`), and Studio did not. A minimized Studio kept drawing and presenting at 60 frames a second, at the same 5 ms under GPU load (log 487, build 481: minimized for 70 s, 60 draws a second throughout). Fix: every libobs display widget (program and Studio Mode previews, auditions) stops drawing while its top-level window is minimized and resumes when it comes back, without changing the preview switch (`engine/MinimizeWatch.hpp`). New check `s4minimize`: 60 draws a second shown, 0 minimized, 60 restored, switch unchanged. The window is minimized and restored without being activated. Under W3 with the fix (log 491, build 489), minimizing the window for 70 s took the preview to 0 draws a second and render time from 4.3 to 5.1 ms down to 2.1 to 2.4 ms; restoring brought the preview back at 60 a second | `7e334e1` | `s4minimize`; logs 478 to 487, 491 | verified: log 494 (`s4minimize`: 61 draws a second shown, 0 minimized, 60 restored); log 490 |
| S4-31 | the first full 240-minute soak (log 509) failed three gates: render lag (1327 lagged frames of 864,000), encode skips (1471) and private memory (+0.389 MB/min, 95 % interval 0.377 to 0.400, against 0.05). Handles, GDI, USER, drops, recording, owner files and the exit passed. The UI timer's lateness grew from 1 to 70 ms over the run, and every graphics stage in the libobs profiler had stalls of 140 to 170 ms. An earlier soak (log 508) was cut at 66 minutes by a Windows Update restart and is kept as interrupted evidence | the harness, not the app, caused the lag and the skips. It sampled `HeapSummary` every 10 s, which walks every process heap under its lock; its cost grew with the heap, from 11 to about 116 ms a sample over 90 minutes (log 512, which timed each part of the sample), and the render, encoder and audio threads that allocate waited on it. With only the heap summary left out, the same workload ran 60 minutes with 0 lagged and 0 skipped frames, against 113 and 106 at 60 minutes with it (logs 515, 509, 512). Fix: the heap summary is off unless asked for, and each sample now records its own cost and the lateness of the tick after it. Private memory: the growth is fastest early and slows (log 509: 186 MB in the first 20 minutes, then 1.1, 0.4, 0.4 and 0.2 MB/min in the later hour-long stretches). What it is not: no per-event leak in any chat, alert or automation consumer (log 510, leak probe: within ±21 bytes an event); not the alert media path (log 518: alerts every 8 s grew exactly as every 15 s, log 517); not bounded models, widgets, libobs sources or threads (flat in every run); not libobs's async frame cache (a QA-only read of its bookkeeping, log 526: 2 frames for the 1080p clip throughout). A heap census (log 521) found the growth spread over many sizes, with the largest single step nine 1080p frame buffers (28 MB) between minutes 30 and 60 and almost none (4 MB) between 60 and 88. The memory result of the qualifying soak is in the next column | `7aceba4` | soak (`s4soak`), `-HeapCensus`; logs 508 to 526 | lag and skips verified: log 530 (240 minutes, build `52d1136`: 9 lagged frames and 9 skipped of 864,000, 0.001 %). **Memory FAIL**, kept: log 530, private memory +0.221 MB/min (upper 0.229), process family +0.466, handles +0.302 a minute (upper 0.374); log 529 (84 minutes, stopped for gaming) showed the same. The growth slows (private 0.30 MB/min in hour two, 0.19 in hour three; handles 1.2 then 0.06 a minute); naming its allocator needs an administrator heap trace (owner decision) |

## Other review items (O)

| ID | Item | Decision | Status |
|---|---|---|---|
| O-1 | the Stage 3 runner hashed the owner file that holds the stream key | that file is excluded from hashing | fixed and verified: `ownerFilesUnchanged` ok in every Stage 4 run (16 files, 0 changed) |
| O-4 | renaming the onboarding defaults must not rename what the user has | existing profiles kept | fixed (F-25) |
| O-5 | `obs_source_update` defers video source updates to the graphics thread | correction of an earlier residual; the cost moves to the graphics thread | documented; stress recordings had 0 dropped frames |
| O-6 | `scan()` reads `script.js` on the UI thread, once per change | accepted | not fixed (documented) |
| O-7 | autosave during a temporary visibility override saved the temporary state | contract 1.15 `holdSavedVisibility` | fixed and verified (F-11) |
| O-10 | per-request provider for Spindle control | built and tested | fixed and verified (stage 3 e2e) |
| O-11 | Tonearm source-type inventory (contract 1.12) | built and tested | fixed and verified |

## Full source coverage (A05)

Independent read-only reviewers covered all 272 source files at `47209a9`: eight bundles in the first round (every file the audit left out), six in the second (the rest). Two more reviewed the fixes at `1dd0536` (third round, RV). The manifest of reviewed paths and line ranges is in `docs/evidence/stage4/coverage-manifest.md`. Every finding was checked in the code before a decision was made.

| ID | Sev | Finding | Verdict | Decision | Commit | Regression | Status |
|---|---|---|---|---|---|---|---|
| ENG-1 | P2 | the selection outline of an item stayed drawn after a scene change | confirmed | clear selection flags when a scene leaves Program or Preview; `SceneItemInfo.selected` | `b94a65a` | `s4studio` steps `staleSelectionStudio`, `staleSelectionProgram` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| UIA-1 | P1 | redemption text in tooltips was read as HTML (could load a `file://` picture) | confirmed | app-wide guard: labels plain text, rich tooltips escaped | `b94a65a` | `s4findings` `UIA-1` | fixed; verified on build 432 (the product code of `26bda5e`), log 433 |
| UIA-2 | P1 | Alerts kind checkbox deleted while its own signal ran (use after free) | confirmed | rows updated in place; rebuild through `deleteLater` | `b94a65a` | `s4findings` `UIA-2` | fixed; verified on build 432 (the product code of `26bda5e`), log 433 |
| UIA-3 | P1 | now-playing text read as HTML | confirmed | `ElidedLabel` plain text; guard | `b94a65a` | `s4findings` `UIA-1` | fixed; verified on build 432 (the product code of `26bda5e`), log 433 |
| UIA-4 | P2 | rules tree item deleted inside `itemChanged` | confirmed | queued refresh; error path deferred | `b94a65a` | `s4flow`, `automation` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| UIA-5 | P2 | relink probed up to 5,000 paths on the UI thread | confirmed | probe in a background thread | `b94a65a` | `s4scenes` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| UIA-6 | P3 | Alerts focus and spin boxes reverted while typing | confirmed | focused fields not overwritten | `b94a65a` | code review | fixed (code review only) |
| UIA-7 | P3 | Alerts lists rebuilt every 200 ms | confirmed | rows in place; scroll kept | `b94a65a` | code review | fixed (code review only) |
| UIB-1 | P2 | now-playing HTML | confirmed | as UIA-3 | `b94a65a` | `s4findings` `UIA-1` | fixed; verified on build 432 (the product code of `26bda5e`), log 433 |
| UIB-2 | P2 | Tonearm panel did not reload after "All settings…" | confirmed | reload when the properties dialog closes | `b94a65a` | code review | fixed (code review only) |
| UIB-3 | P2 | relink dialog probed network paths; walked up one level only | suspected (UNC), confirmed (walk) | no probe for UNC or remote drives; walk up by string | `b94a65a` | code review | fixed (code review only) |
| UIB-4 | P3 | chat cooldown timers multiplied | confirmed | one member timer | `b94a65a` | `s4chat` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| UIB-5 | P3 | Insights process table rebuilt each refresh | confirmed | rows updated by process ID | `b94a65a` | `s4insights` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| UIB-6 | P3 | "mark played" and "resolve" acted without confirmation | suspected | confirm first | `b94a65a` | stage 3 e2e | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| UIC-1 | P2 | Ctrl+R and hotkeys could start a recording during the quit question | confirmed | guarded; hotkeys held during the question | `b94a65a` | `s4hotkeys`, `s4quit` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| UIC-2 | P2 | a filter without properties could not be bypassed | confirmed | checkable when its type is available | `b94a65a` | code review | fixed (code review only) |
| UIC-3 | P2 | encoder option changes not marked as pending | confirmed | marked pending | `b94a65a` | code review | fixed (code review only) |
| UIC-4 | P2 | audio track matrix text stale after an outside change | confirmed | text updated with the state | `b94a65a` | `s4findings` `UIC-4` | fixed; verified on build 432 (the product code of `26bda5e`), log 433 |
| UIC-5 | P2 | imported OBS collection names with reserved characters | confirmed | `importBaseName` | `b94a65a` | code review | fixed (code review only) |
| UIC-6 | P3 | gaps in the refused hotkey list | confirmed | Ctrl+Up/Down owned by Studio; Ctrl and Ctrl+Shift with navigation keys refused | `b94a65a` | `s4hotkeys` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| UIC-7 | P3 | a profile change from outside discarded edits in progress | confirmed | pending blocks kept | `b94a65a` | code review | fixed (code review only) |
| UIC-8 | P3 | tally stale after a timed transition | suspected | `programTransitionFinished` signal | `b94a65a` | `s4studio` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| QAL-1 | P1 | `--qa` without `--config-dir` used the real config | confirmed | refused with exit code 2 | `b94a65a` | manual check (closeout) | fixed; verified by the manual check in the closeout |
| QAL-2, 4, 5, 6, 8, 10 | P2/P3 | QA runner and tool gaps | confirmed | fixed in the QA tooling | `1dd0536` | runner self-checks | fixed; the runners' self-checks held in every run of the final regression on build 457 (`70a551b`), logs 458 to 469 |
| QAL-3 | P2 | Stage 3 closeout soak statements were wrong | confirmed | erratum in the Stage 4 closeout; the Stage 3 document is kept as it was | docs | - | fixed (documented) |
| QAL-7 | P2 | the build stamp was taken at configure time | confirmed (also in Stage 4 results) | build-time stamp with `+dirty` and the full commit | `a0617b3` | `baseline` step reports the commit | fixed and verified: every result file of the final regression on build 457 (`70a551b`), logs 458 to 469 names `70a551b+dirty` (only documentation was uncommitted) |
| QAL-9 | P3 | see the closeout | confirmed | residual | - | - | not fixed (documented) |
| QA4-1..14, 16, 17, 19, 21, 23 | P2/P3 | bench and soak gate gaps | confirmed | fixed in the QA tooling | `1dd0536` | runner self-checks | verified: log 507 (the full comparison reports every gate per workload, N=5 pairs, and its owner-file guard caught changes made outside the bench) |
| QA4-15, 18, 20, 22 | P3 | bench and soak notes | suspected | residual | - | - | not fixed (documented) |
| SPD-1 | P2 | protocol document disagreed with the Spindle server | confirmed | Studio document corrected; server change handed to A04 | `b94a65a` | - | fixed (Studio side); A04 |
| SPD-2 | P2 | "in player" shown for providers that only receive the request | confirmed | "Sent to player" for non-Apple providers | `26bda5e` | `music` self-test | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| SPD-3 | P2 | `request.add` could time out while the server was still working | confirmed (server) | 15 s timeout for adds; server fix handed to A04 | `26bda5e` | `music` self-test | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| SPD-4..7 | P2/P3 | Spindle server items | suspected/confirmed | companion repository not modified; A04 | - | - | deferred (A04) |
| TNK-1..6 | P2 | Tonearm and Kerlo items | 4 confirmed, 2 suspected | companion repositories not modified; A04 | - | - | deferred (A04) |

### Second round

The first eight bundles covered 139 of the 272 source files. Six more bundles (COR, MUS, TWI, AUT, AST, QAX) covered the remaining 133 files, also at `47209a9`.

| ID | Sev | Finding | Verdict | Decision | Commit | Regression | Status |
|---|---|---|---|---|---|---|---|
| COR-1 | P2 | stopping a recording or stream announced "Recovered" for the issue it caused | confirmed | an issue tied to an output closes quietly when that output stops | `26bda5e` | `overload` (new scenario) | fixed; verified on build 432 (the product code of `26bda5e`), log 437 |
| COR-2 | P2 | the process family followed parent PIDs without checking creation time, so a reused PID could pull in unrelated processes | confirmed | a child counts only if created at or after its parent; unreadable processes left out | `26bda5e` | `s4insights`, `perf-sample` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| MUS-1 | P3 | showing the Music page could wait on the UI thread for a Windows media call still running | suspected | `start()` never joins a run that has not ended; retried after 100 ms | `26bda5e` | `music` self-test | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| MUS-2 | P3 | the control lease was renewed every 10 s whatever its length | suspected | renew at a third of the lease (1 to 10 s) | `26bda5e` | `spindle-control` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| MUS-3 | P3 | "unavailable" on `session.open` became a permanent "Refused" | suspected | retried with back-off | `26bda5e` | `spindle-control` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| MUS-4 | P3 | the test owner sent no snapshots to a read-only client | suspected | test owner fixed; the real owner's behaviour is A04 | `26bda5e` | `spindle-control` | fixed (fixture); A04 |
| MUS-5 | P3 | content before `<head>` could put the overlay policy outside the real head | suspected | such a page is refused | `26bda5e` | `s4findings` `F-27` (2 new cases) | fixed; verified on build 432 (the product code of `26bda5e`), log 433 |
| TWI-1 | P2 | a refused bot sign-in (the broadcaster's own account) was shown as signed in | confirmed | validation stops when a handler signed the account out | `26bda5e` | `twitch` self-test | fixed (code review and self-test) |
| TWI-2 | P2 | a sign-in that finished during a token renewal blocked every later renewal and 401 retry | confirmed | renewals carry a generation; a renewal overtaken by a sign-in is settled | `26bda5e` | `twitch-auth` (new mock check) | fixed; verified on build 445 (`1dd0536`), log 446 |
| TWI-3 | P3 | token wiping never zeroed live tokens | confirmed | documented under F-14; comments corrected | `26bda5e` | - | not fixed (documented) |
| AUT-1 | P2 | a lasting show/hide matching a pending temporary one was undone by its timer | confirmed | the lasting change replaces the temporary record | `26bda5e` | `s4findings` `F-11` (new step) | fixed; verified on build 432 (the product code of `26bda5e`), log 433 |
| AUT-2 | P2 | an alert waiting for a file check had no deadline; rechecks piled up on the worker | suspected | no recheck while a check runs; a check over 30 s misses the alert | `26bda5e` | `s4alerts`, `alertsync` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| AUT-3 | P2 | the 4 s readiness limit counted time spent paused or off program | suspected | the clock restarts while held | `26bda5e` | `s4alerts` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| AUT-4 | P3 | a clip change during a file check loaded the new clip unchecked | confirmed | checks carry a generation | `26bda5e` | code review | fixed (code review only) |
| AUT-5 | P3 | a blocked dry run listed every action twice | confirmed | listed once | `26bda5e` | code review | fixed (code review only) |
| AUT-6 | P3 | cancelled queued runs kept their cooldown | confirmed | refunded, newest first | `26bda5e` | `s4findings` `F-12` (new step) | fixed; verified on build 432 (the product code of `26bda5e`), log 433 |
| AST-1 | P2 | the asset index was saved on the UI thread about every 1.5 s during long probe runs, at a cost that grows with the library | suspected | the next automatic save waits 30 times as long as the last save took (1.5 to 30 s) | `26bda5e` | `s4scenes`, `assets` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| AST-2 | P3 | the scan kept checking known files after it was cancelled, so quitting could wait on an offline share | suspected | the scan stops as soon as it is cancelled | `26bda5e` | code review | fixed (code review only) |
| QAX-1 | P2 | the "TEST line is blocked" chat check could not fail | confirmed | a modal is watched for inside the click and the reply target is compared | `1dd0536` | `s4chat` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| QAX-2 | P2 | the relink check never looked at the LUT filter's file, so a relink to the decoy passed | confirmed | the saved collection must point at the moved file, not the decoy | `1dd0536` | `s4scenes` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| QAX-3 | P2 | the scene hotkey checks passed with only one scene | confirmed | a second scene is created; the shortcut pass is gone | `1dd0536` | `s4hotkeys` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| QAX-4 | P2 | three QA steps recorded into the profile's default folder, the owner's Videos folder | suspected (the folder was found empty) | every QA run records under its own output folder | `1dd0536` | all runners; folder checked empty | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| QAX-5 | P3 | the Spindle control step connected to the production pipe, which would take a running Spindle's lease | confirmed | the pipe is probed without connecting; when served, it is left alone | `1dd0536` | `spindle-control` | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| QAX-6 | P3 | the native clip step's header promised checks it does not make | confirmed | header corrected | `1dd0536` | - | fixed |
| QAX-7 | P3 | a short CSV row could crash the Insights check | confirmed | bounds check | `1dd0536` | `s4insights` | fixed |
| QAX-8 | P3 | the opt-in graphics sampler unwinds a suspended thread's stack | suspected | opt-in diagnostic only, not used by any gate | - | - | not fixed (documented) |
| QAX-9 | P3 | a missing drop line would crash the Flow check | confirmed | null check | `1dd0536` | `s4flow` | fixed |
| QAX-10 | P2 | the Spindle control check gave a silent owner 9 s to answer, but SPD-3 made `request.add` wait 15 s before it reports uncertain, so the check failed in regression (log 423) | confirmed | wait 20 s | `1dd0536` | stage3 `spindle-control` | fixed; verified on build 432, log 437 |
| QAX-11 | P3 | the Twitch sign-in check counted every Connected signal as a connection report; a profile reply from the previous stage repeated Connected just after the mock had answered this stage's validation with 401, so the new TWI-2 check failed while the renewal itself worked (log 444) | confirmed | count only changes into Connected; the check detail names each condition | `1dd0536` | stage2 `twitch-auth` | fixed; verified on build 445 (`1dd0536`), log 446 |

### Third round: reviews of the fixes

Two more independent read-only reviewers checked the coverage fixes themselves at `1dd0536`: one the product code, one the QA tooling. Their items are numbered RV.

| ID | Sev | Finding | Verdict | Decision | Commit | Regression | Status |
|---|---|---|---|---|---|---|---|
| RV-1 | P2 | the MUS-5 check could be passed: `trimmed()` also drops characters HTML does not treat as space (a no-break space, for one), and an end tag such as `</br>` before `<head>` was let through | confirmed | only HTML space (tab, line feed, form feed, carriage return, space), and a byte order mark at the very start, may come before `<head>`; every end tag before it is refused | `fb68b23` | `s4findings` `F-27` (4 new cases) | fixed and verified on build 470 (`d7e0082`), log 471 |
| RV-2 | P3 | automation tooltips were escaped twice (by the page and again by the plain-text guard), and the guard also forced Qt's own tooltip label to plain text | confirmed | tooltip text is stored as written and escaped once by the guard; Qt's tooltip label is left alone | `fb68b23` (check: `70a551b`, `d7e0082`) | `s4findings` `UIA-1` (shown tooltip label) | fixed and verified on build 470 (`d7e0082`), log 471 |
| RV-3 | P3 | the MUS-3 back-off was reset on every pipe connection, so an owner that kept answering "unavailable" was asked again every 2 s | confirmed | the back-off is reset only when `session.open` is accepted | `fb68b23` | `spindle-control` (new stage: opens in 10 s while unavailable) | fixed and verified on build 457 (`70a551b`), log 462 |
| RV-4 | P3 | chained `QString::arg()` calls substituted into text that had already taken a file path, scene or service name, so a `%1` in that name was replaced | confirmed | one multi-argument `arg()` in 16 places; the remaining chains start with a number or constant | `fb68b23` | full regression | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| RV-5 | P2 | the QAL-8 fix did not reach chained stages: `QaChain` and the Stage 3 chain ran their stages from timers without the step's generation, so an abandoned step's chain could still act | confirmed | a chain keeps the generation it started in, runs each stage as that generation and stops once that step is abandoned | `70a551b` | every runner | fixed and verified in the final regression on build 457 (`70a551b`), logs 458 to 469 |
| RV-6 | P2 | the QAX-5 fix passed vacuously: with the production pipe served, the read-only fallback went unchecked and the step still passed | confirmed | the step reports skip and names the unchecked fallback; a Windows error other than "not found" counts as unknown | `70a551b` | `spindle-control` | fixed; log 462 (build 457) checked the fallback because no Spindle served the pipe; the skip path by code review |
| RV-7 | P3 | the soak's heat guard passed when no temperature was read | confirmed | at least 90 % of the expected readings must be valid | `70a551b` | soak script | verified: log 530 (957 of 957 expected temperature readings valid, 864 needed; 73 °C maximum) |
| RV-8 | P3 | the Stage 3 file checks could accept alert recording and sync files left by an earlier run | confirmed | when `alerts` or `alertsync` passed, this run's file must exist | `70a551b` | stage 3 file checks | fixed and verified on build 457 (`70a551b`), log 462 |
| RV-9 | P3 | Stage 2 did not hash the owner's files, and the bench did not fail when they changed | confirmed | Stage 2 hashes them before and after; the bench exits 1 when they change | `70a551b` | stage 2, bench | fixed; Stage 2 verified on build 457, log 464 (`ownerFilesUnchanged` ok); the bench exit by code review |
| RV-10 | P3 | the build stamp's `git status` could take the index lock during a build | suspected | `git --no-optional-locks` | `70a551b` | every build | fixed; builds 457 and 470 stamped the right commit |
| RV-11 | P3 | the hotkey step left its extra scene in the QA collection | confirmed | Program restored and the scene removed at the end | `70a551b` | `s4hotkeys` | fixed and verified on build 470 (`d7e0082`), log 471 |
| RV-12 | P3 | the steady-tone gap comment overstated the measurement's precision | confirmed | comment corrected (the measured gap can be up to about 1.7 ms long) | `70a551b` | - | fixed |
| RV-13 | P3 | the soak analysis could stop with a `KeyError` when a counter was missing | confirmed | the after-warm-up block needs all four counters | `70a551b` | soak analysis | fixed |
| RV-14 | P3 | the bench did not report how fast the W3 GPU load ran, so how much of the GPU each app left to it was not compared | confirmed (both apps left it about 49 of its 60 frames per second in trial 3) | reported and compared as a metric | `70a551b` | bench comparison on trial 3 | fixed; checked on the trial 3 runs |
| RV-15 | P3 | UIC-6 makes Studio refuse existing hotkeys on Ctrl or Ctrl+Shift with a navigation key | confirmed | intended; release note in `CHANGES.md` | - | - | documented |
| RV-16 | P3 | a refused `--qa` start is reported only on standard error, which a Windows GUI program does not show | confirmed | exit code 2 is the signal for scripts; there is no log folder to write to at that point | - | - | documented |
| RV-17 | P3 | the AUT-1 and AUT-6 checks are recorded under the F-11 and F-12 step names | confirmed | documented here | - | - | documented |
| RV-18 | P3 | the Stage 2 recording check depends on the installed ffmpeg's output | confirmed | documented | - | - | documented |

## Commits

| Commit | Contents |
|---|---|
| `684f884` | build and licensing |
| `6fd6111` | core: log, audit writer, diagnostics, GPU counters, Chromium switches |
| `240a7e2` | engine contract 1.15 |
| `56da29c` | Liquid Glass overlay |
| `d7bc215` | alerts |
| `4d9e65a` | Twitch |
| `0457619` | automation and rewards |
| `3388cf9` | music |
| `fdbeb34` | chat |
| `dbb9498` | scenes and broadcast |
| `1965291` | workspace |
| `4405eb8` | Stage 4 QA steps |
| `47209a9` | QA scripts and tools |
| `a0617b3` | build-time git stamp (QAL-7) |
| `b94a65a` | coverage review fixes, first round: engine, UI, hotkeys, `--qa` guard |
| `26bda5e` | coverage review fixes, second round, with the Spindle control items of the first |
| `1dd0536` | QA tooling and checks from the coverage review |
| `fb68b23` | product fixes from the review of the coverage fixes (RV-1 to RV-4) |
| `70a551b` | QA fixes from the same review (RV-5 to RV-14) |
| `d7e0082` | QA: the tooltip-label check finds the label by its text (RV-2); its message blames the fade effect, but log 471 showed the effect off and the label not yet visible, which the next commit's comment corrects |
