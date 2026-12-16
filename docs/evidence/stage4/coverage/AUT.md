# Coverage: AUT (automation engine and channel-point rewards, alert engine and alert packs, chat model/service/assets/image cache)
Reviewer: AUT subagent, Repository and commit: spindle-studio 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

All files read with `git show 47209a9:<path>`; Stage 4 changes read with `git diff 803e44e 47209a9 -- <path>`. Supporting reads (not in bundle, read only to check semantics): app/src/core/AsyncFileAppender.hpp (whole), AsyncFileAppender.cpp (append/dropped lines), app/src/engine/ObsAlertStage.cpp lines 375-560 (load/ready/play/stop).

## Manifest
| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| app/src/alerts/AlertEngine.cpp | 1563 | 1-1563 | Stage 4 diff read (worker checks, readiness poll) |
| app/src/alerts/AlertEngine.hpp | 348 | 1-348 | diff read |
| app/src/alerts/AlertPack.cpp | 558 | 1-558 | unchanged in Stage 4 |
| app/src/alerts/AlertPack.hpp | 67 | 1-67 | |
| app/src/automation/Automation.cpp | 536 | 1-536 | unchanged in Stage 4 |
| app/src/automation/Automation.hpp | 153 | 1-153 | |
| app/src/automation/AutomationEngine.cpp | 1403 | 1-1403 | Stage 4 diff read in full |
| app/src/automation/AutomationEngine.hpp | 294 | 1-294 | |
| app/src/automation/Rewards.cpp | 666 | 1-666 | Stage 4 diff read |
| app/src/automation/Rewards.hpp | 205 | 1-205 | |
| app/src/chat/ChatAssets.cpp | 328 | 1-328 | |
| app/src/chat/ChatAssets.hpp | 105 | 1-105 | |
| app/src/chat/ChatModel.cpp | 382 | 1-382 | |
| app/src/chat/ChatModel.hpp | 142 | 1-142 | |
| app/src/chat/ChatService.cpp | 104 | 1-104 | |
| app/src/chat/ChatService.hpp | 65 | 1-65 | |
| app/src/chat/ImageCache.cpp | 208 | 1-208 | Stage 4 diff read |
| app/src/chat/ImageCache.hpp | 90 | 1-90 | |

## Findings

### AUT-1 (P2, CONFIRMED): a lasting show/hide that matches a pending temporary change is undone when the timer runs out
- Where: app/src/automation/AutomationEngine.cpp:1046-1057 (compare 1074-1079)
- What: in the F-11 fix, a lasting change (durationMs == 0) clears the pending temporary record only when it actually changes the source (line 1074). If the source is already in the state the lasting action asks for, it goes to the "Already as asked" branch. That branch leaves the pending record alone, so restoreDueVisibility/restoreOne later put the source back to `restoreTo`. The saved-visibility hold (line 1067) also keeps saving the old state until then.
- Failure scenario: the webcam is visible. Rule A ("!brb": hide Webcam for 60 s) runs and hides it. Ten seconds later rule B ("Stream ending": hide Webcam, lasting) runs. B logs "Already hidden." and leaves the record. At 60 s restoreOne sees visible == applied (false) and shows the webcam again, against rule B. A collection save in between also stores the webcam as visible (the hold).
- Evidence:
  `if (before == a.visible) { if (a.durationMs > 0 && pending != end && pending->applied == a.visible) {...} else { s.detail = ... "Already hidden." } }` ... `} else if (pending != m_tempVisibility.end()) { // A lasting change replaces an earlier temporary one.`
- Suggested fix: in the `before == a.visible` branch, when `a.durationMs == 0` and a pending record exists, erase it and clear the hold, the same as lines 1076-1078.

### AUT-2 (P2, SUSPECTED): an alert waiting for its file check has no deadline, and the single worker queues a duplicate recheck every 5 s
- Where: app/src/alerts/AlertEngine.cpp:1466-1480 (prepare step), 1452-1464 (hold/age check only in the off-program branch), 529-532 and 609-620 (recheck queued without checking m_checking), 253 (one worker thread)
- What: startNext() returns at line 1479 while the front alert's files are being checked. Nothing bounds that wait: the holdSeconds age check runs only when the stage is not ready or alerts are not on program, and kReadyTimeoutMs starts only after load(). Every check runs on the one m_io thread. packSummary() queues checkInBackground(mappedFiles()) at most every 5 s while the Alerts page asks for it, without skipping files already in m_checking (only media() skips those). If each stat/probe is slow, these jobs pile up ahead of the alert's prepare job in QThreadPool's queue, which has no limit.
- Failure scenario: the alert clips are on a network share that has gone to sleep or dropped, so each QFileInfo/probe call blocks for many seconds. With the Alerts page open, a recheck job is queued every 5 s. A raid arrives with alerts on program, and its prepare job lands behind the backlog. The raid alert plays minutes late, or the queue stalls for as long as the share stays slow, and none of it ends up as "Missed". This undoes the "fails instead of playing late" goal of the F-08/F-18 readiness work.
- Evidence: `if (m_preparedId != next.id) { if (m_preparingId != next.id) { ... prepareMedia(...); } return; }`; `if (!m_lastRecheck.isValid() || m_lastRecheck.elapsed() > kRecheckMs) { ... checkInBackground(mappedFiles()); }`
- Suggested fix: apply the holdSeconds age check (or a prepare deadline) before the prepare branch. In checkInBackground, skip files already in m_checking, or skip the periodic recheck while one is still in flight.

### AUT-3 (P2, SUSPECTED): the 4 s readiness limit counts from load(), including time held paused or off program
- Where: app/src/alerts/AlertEngine.cpp:1445-1448, 1452-1453, 1497-1504; stage side app/src/engine/ObsAlertStage.cpp ready() (m_inactiveFor starts on the first ready() call and needs m_settleMs, which is 40-250 ms)
- What: m_loadedAt starts at load (line 1498). If the queue is paused, or the alert scene leaves program, before ready() has been polled, startNext() returns early and keeps m_loadedId. When play can resume, the first poll is `!m_stage->ready()` with `m_loadedAt.elapsed() >= 4000`. ObsAlertStage::ready() returns false on its first call, because the settle timer starts then, so the alert fails at once.
- Failure scenario: an alert loads and the tick drops to 15 ms. Within that window the streamer switches to a scene without the Studio alerts scene (or presses Pause). Ten seconds later they switch back. On the next tick the alert is failed with "The clip was not ready to play within 4 seconds" without ever being given time to get ready. The window is narrow (load to first poll), so this is rare.
- Evidence: `if (!m_stage->ready()) { if (m_loadedAt.elapsed() < kReadyTimeoutMs) return; m_stage->stop(); ... item.status = AlertStatus::Failed;`
- Suggested fix: when startNext() bails out for pause or off-program with an alert loaded, reset m_loadedId (reload later) or restart m_loadedAt when play can resume.

### AUT-4 (P3, CONFIRMED): a clip change during an in-flight prepare loads the new clip unchecked, with default size and length
- Where: app/src/alerts/AlertEngine.cpp:559 (setRule) and 482 (applyPack) reset m_preparedId only; 1472-1477 (the callback sets m_preparedId from m_preparingId); 705-717 (cueFor treats `checking` as usable); 1538-1541 (limit from media seconds)
- What: setRule() resets m_preparedId so that changed files are checked again. A prepare callback already in flight for the old files still finds `m_preparingId == id` and sets `m_preparedId = id`. startNext then calls cueFor() on the new file. That file is not in m_mediaCache, so media() reports checking = true, which cueFor accepts.
- Failure scenario: an alert is waiting while its check runs (worker busy). The owner maps a different follow clip. The alert loads the new clip with placement computed for 768x576 (v.width = 0) instead of the clip's real size, so it is mispositioned or mis-scaled. Its time limit falls back to 15 s + 2.5 s. A missing or invalid file is caught only by the 4 s ready timeout, not with a clear reason.
- Suggested fix: also set m_preparingId = 0 in setRule() and applyPack(), so stale callbacks are ignored. Or, in startNext, treat `checking` as "not prepared".

### AUT-5 (P3, CONFIRMED): a blocked dry run lists every action twice in the automation log
- Where: app/src/automation/AutomationEngine.cpp:932-935 and 1215-1216 (behaviour already present at 803e44e)
- What: the dry branch in pump() appends a "would" step for every action, then calls finish() with run.next still 0. finish() appends a "skipped" step for every action from run->next.
- Failure scenario: in Dry run, a rule whose scene was deleted is triggered. The Log shows each action twice, once as "would" and once as "skipped".
- Suggested fix: set `run.next = run.rule.actions.size()` after appending the "would" steps, or skip the "not reached" loop when the steps already cover the actions.

### AUT-6 (P3, CONFIRMED): cancelled queued runs keep their cooldown charge
- Where: app/src/automation/AutomationEngine.cpp:1227-1233 (cancelAll), 299-301 (removeRule); intent stated at AutomationEngine.hpp:203-204
- What: the F-12 fix refunds the cooldown only for runs blocked in pump(). Runs cancelled from the queue (Cancel all, Off, qaUseOutlet) are recorded "Cancelled before it started." but their m_lastRun/m_lastUser clocks stay set.
- Failure scenario: Armed, the queue is busy, and a viewer's "!lurk" (10 s rule cooldown, 300 s per viewer) is queued. The owner presses Cancel all. Nothing ran, yet that viewer's next "!lurk" within 5 minutes is logged "Cooling down for this viewer", and the rule is held for 10 s.
- Suggested fix: call refundCooldown(*run) for each run popped in cancelAll(). The current run should not be refunded if any of its actions ran.

## Checked and fine
- Cooldown charge, refund and prune (F-12 fix confirmed): charged only after enqueue succeeds (AutomationEngine.cpp:609-630). Refund restores only if no later run restarted the clock (641-654). The prune at 5000 first drops expired clocks, then the oldest tenth via nth_element; the index arithmetic is sound and drop >= 1 (656-686).
- De-duplication by event/redemption id with a bounded order list (576-619). The bot user id and recent-reply guards on commands (520-525). m_inAction stops rules from triggering rules (1010-1014).
- Overlapping temporary visibility (F-11 fix confirmed, apart from AUT-1): one record per scene item, the earliest restoreTo is kept, the deadline is extended to the later end, the timer re-arms on the earliest deadline (797-808), holds are cleared before restore (830-863), and everything is reverted on collection switch and final save (161-166). The known restoreOne ABA was not re-reported.
- Async Twitch steps: the `answered` shared flag plus a token check stop double completion; a pending Twitch write is marked "uncertain" on finish/cancel (1098-1175, 1197-1210).
- Audit file (F-18/F-26 fixes confirmed): writes go to AsyncFileAppender. The loss count (dropped - noticeDrops - reported) matches the appender, which counts only refused appends (AsyncFileAppender.cpp:30-58). The dirty repeat line is rewritten under the same id and merged on reload (1328-1376). Clear resets the loss baseline (1378-1388).
- Rewards (F-13 fix confirmed, S4-16 not re-reported): retry only for no answer, 429 or 5xx, with backoff doubling up to 60 s (Rewards.cpp:87-90, 306-313). Backlog pagination is generation-guarded, capped at 10 pages per reward, and keeps the pages read so far on failure (337-388). Merge skips ids already in the inbox, ids settled by a live update, and non-unfulfilled items, then sorts and trims to 200 (390-417). Live intake ignores duplicate ids (625-664).
- Reply templates: placeholder values are stripped of braces and controls, the output is single-line, and a command prefix is neutralised (Automation.cpp:325-340). Rule JSON is clamped and unknown actions dropped (207-254).
- AlertEngine worker checks (F-18 probeMedia fix confirmed): file reads happen only on m_io. Results are delivered with a queued invokeMethod to `this`. The destructor cancels and waits (280-288). The cache is touched only on the UI thread.
- Alert queue bounds: pending is capped at 50 (oldest dropped, never the front request), history at 100, follow memory at 5000 and gift memory at 512 (1146-1172, 1184-1225, 1247-1252).
- AlertPack header parsers: bounded reads (2 MB/32 MB) and an EBML depth limit of 8. Truncated and unknown sizes are handled, and MP4/WAV box walks are capped at 64 steps; a huge or negative box size ends the loop (AlertPack.cpp:93-182, 201-247, 316-348).
- Chat (F-22 fix confirmed): whole-word mention matching (ChatModel.cpp:32-46, 171-177). markDeleted sends one dataChanged per run of rows (283-307); notice and already-deleted rows inside a run cause only harmless repaints. Pending is bounded by capacity (251-262).
- ImageCache/ChatAssets: host allowlist, no redirects, 1 MB/1024 px limits, 6 running / 300 queued / 800 cached, failed URLs remembered and cleared above 1000 (ImageCache.cpp:50-58, 60-85, 118-145, 160-206). Avatar lookups are generation-guarded and batched at 100 (ChatAssets.cpp:290-326). The 7TV reply is aborted above 4 MB (246-249).

## Not reviewed
- Nothing in the bundle was left unread. The engine-side holdSavedVisibility, AlertStage internals beyond load/ready/play/stop, and TwitchApi/TwitchBroker callback guarantees (for example, whether sendChat or getUsers can call back synchronously or never) are outside this bundle and were not verified.
