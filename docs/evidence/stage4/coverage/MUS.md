# Coverage: MUS (media session, now playing, Spindle control client, Liquid Glass overlay)
Reviewer: MUS subagent, Repository and commit: spindle-studio 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

All files were read with `git show 47209a9:<path>`. Stage 4 changes were read with `git diff 803e44e 47209a9 -- <path>`. Nothing was built or run.

## Manifest
| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| app/resources/res/overlay/lgm-studio-bridge.js | 282 | 1-282 | gen/seq resync, avatar patching |
| app/resources/res/overlay/lgm-studio-guard.js | 43 | 1-43 | |
| app/src/music/GsmtcReader.cpp | 1039 | 1-1039 | plus the Stage 4 diff (requestStop/start join) |
| app/src/music/GsmtcReader.hpp | 138 | 1-138 | |
| app/src/music/MusicSelfTest.cpp | 764 | 1-764 | |
| app/src/music/MusicSelfTest.hpp | 27 | 1-27 | |
| app/src/music/NowPlayingService.cpp | 225 | 1-225 | |
| app/src/music/NowPlayingService.hpp | 98 | 1-98 | |
| app/src/music/NowPlayingTypes.hpp | 93 | 1-93 | |
| app/src/music/SpindleControl.cpp | 768 | 1-768 | plus the full Stage 4 diff |
| app/src/music/SpindleControl.hpp | 251 | 1-251 | |
| app/src/music/SpindleFakeOwner.cpp | 464 | 1-464 | |
| app/src/music/SpindleFakeOwner.hpp | 117 | 1-117 | |
| app/src/music/SpindleQueue.cpp | 818 | 1-818 | plus the Stage 4 diff |
| app/src/music/SpindleQueue.hpp | 243 | 1-243 | |
| app/src/overlay/LiquidGlassOverlay.cpp | 1842 | 1-1842 | |
| app/src/overlay/LiquidGlassOverlay.hpp | 334 | 1-334 | |
| docs/SPINDLE_CONTROL_PROTOCOL.md (reference) | 238 | 1-238 | reference only |
| tests/overlay/bridge.test.mjs (reference) | 268 | 1-268 | read, not run |

## Findings

### MUS-1 (P3, SUSPECTED): GsmtcReader::start() still joins the old reader thread on the UI thread
- Where: app/src/music/GsmtcReader.cpp:869-880, 902-923; app/src/music/NowPlayingService.cpp:62-78
- What: Stage 4 moved the join out of stop() (NowPlayingService::stop now calls requestStop()). But start() calls `d->thread.join()` on the calling (UI) thread when the previous run was asked to stop and has not ended yet. requestStop() cancels only the async call stored in `signal->inflight` (the calls made through `bounded()`). The reader also makes synchronous cross-process WinRT calls that cannot be cancelled and have no time limit: `manager.GetSessions()` (445-465, 467-486), `GetCurrentSession()` (523), `GetPlaybackInfo()` / `GetTimelineProperties()` / `Controls().Is*Enabled()` (570-596, 731-739), `AppInfo::GetFromAppUserModelId` (833), `stream.Size()` (674), and the revoker teardown in `dropManager()` (436-443), which runs from `run()` after `loop()` returns. The header comment "prompt: the call in flight was cancelled" is true only for the async calls.
- Failure scenario: the user hides the Music page while the reader is inside one of those synchronous calls against a slow or hung player or media broker (requestStop sets stop, but nothing can interrupt the call). The user shows the page again: setWanted -> isRunning() is false -> start() -> join() blocks the UI thread until the Windows call returns. This is the same class of stall as F-18, now on show instead of hide.
- Evidence: `// The last run was asked to stop and is ending (its Windows call was cancelled): wait for it before starting again.` followed by `d->thread.join();`
- Suggested fix: do not join on the UI thread. Set an atomic "finished" flag at the end of `run()`. If start() finds the old thread not finished, mark "restart wanted" and retry from a short QTimer (or hand the old std::thread to a reaper). Join only once the flag says the thread has finished.

### MUS-2 (P3, SUSPECTED): the renew interval ignores the lease length the owner grants
- Where: app/src/music/SpindleControl.cpp:206, 614-622, 637-643, 759-765
- What: the client takes `leaseSeconds` from session.open and session.renew and sets `m_leaseValidUntil = sentAt + leaseSeconds`, but the renew timer stays at a fixed 10 s (`m_renew.setInterval(kRenewMs)`). checkTimeouts() aborts the connection once `now >= m_leaseValidUntil`.
- Failure scenario: an owner grants `leaseSeconds: 10`, or anything up to about 10. The first renewal is sent 10 s after the accept reply, which is already past `openSentAt + 10 s`. The 500 ms timeout check aborts the socket before or just as the renewal goes out. The result is a reconnect every ~10 s, `leaseLosses` keeps climbing, any change in flight is reported "uncertain", and the UI flips between Connected and Reconnecting. QA hides this by calling setRenewIntervalForTesting() whenever it shortens the fake lease.
- Evidence: `m_leaseSeconds = secs > 0 ? secs : kDefaultLeaseSeconds; m_leaseValidUntil = m_openSentAt.addSecs(m_leaseSeconds); m_renew.start();` (interval still kRenewMs)
- Suggested fix: on each accepted open or renew, set `m_renew.setInterval(qBound(1000, leaseSeconds*1000/3, kRenewMs))`, or refuse leases shorter than the renew period.

### MUS-3 (P3, SUSPECTED): a session.open answered "unavailable" becomes a permanent "Refused"
- Where: app/src/music/SpindleControl.cpp:629-634 (protocol: docs/SPINDLE_CONTROL_PROTOCOL.md:96)
- What: any result for session.open other than accepted or conflict leads to `State::Refused`, with no retry. The protocol defines `unavailable` as transient: "no lease, control turned off, Spindle closing". The socket also stays open in this state.
- Failure scenario: Spindle answers session.open with `unavailable` while it is starting up or while its control switch is being toggled, and keeps the pipe open. Studio shows "Control refused" and stays read-only after Spindle becomes ready, until the user selects Try again (reconnectNow). Only a later disconnect triggers the normal back-off.
- Evidence: `} else { // The owner refused this client outright; asking again unchanged would be refused the same way. setState(State::Refused, ...` (this covers `unavailable` as well as `rejected`)
- Suggested fix: treat `unavailable` like `conflict` (keep the state, `scheduleRetry()` or `m_retry.start(...)`). Keep Refused for `rejected` and for the identity checks.

### MUS-4 (P3, SUSPECTED): a read-only (conflict) client receives no snapshots between 15 s reconnects
- Where: app/src/music/SpindleFakeOwner.cpp:192-198; app/src/music/SpindleControl.cpp:623-628
- What: the protocol says a client refused the lease "stays read-only: it sees snapshots" (doc line 165). The "protocol-faithful" test owner returns `conflict` before it sets `client.subscribed`, so a conflicted client is never pushed snapshots. The client never sends `queue.snapshot` while ReadOnly; it only reconnects every 15 s (`m_retry.start(15000)`), which tears the pipe down and opens it again.
- Failure scenario: a second Studio instance, or any second client, shows a queue that is up to 15 s old, refreshed only by a full reconnect. The QA step "A second client is read-only" does not check for snapshot updates, so this passes unnoticed. If real Spindle copies the test owner's behaviour, users see it.
- Evidence: `if (!m_leaseHolder.isEmpty() && m_leaseHolder != client.leaseId) return reply(msg, "conflict", ...);` comes before `client.subscribed = p.value("subscribe").toBool();`
- Suggested fix: in the test owner, record `subscribed` before the lease check. In the client, while ReadOnly, poll `queue.snapshot` (no lease needed) instead of relying only on reconnects. Add a QA assertion for snapshot updates while read-only.

### MUS-5 (P3, SUSPECTED): the CSP meta can land outside the real head, and Chromium then ignores it
- Where: app/src/overlay/LiquidGlassOverlay.cpp:342-346, 397-404
- What: transformIndex() inserts the `<meta http-equiv="Content-Security-Policy">` right after the first literal `<head>` tag. It does not check that nothing before that tag has already made the browser create the head and body implicitly. A start tag such as `<div>`, or non-whitespace text, before `<head>` makes the HTML parser open `<body>`. It then ignores the later `<head>` tag, and the inserted meta becomes a body descendant. Chromium ignores a CSP `<meta>` outside `<head>` ("delivered via a <meta> element outside the document's <head> ... ignored"). The script-order check (399-400) only compares script positions with that `<head>` and still passes.
- Failure scenario: an owner index.html of the form `<html><div id="chat"></div><head><script src="config.js">...` is accepted and copied. The copy then runs with no CSP, so connect-src 'none' and the other limits do not apply, and only the JS guard is left. The page is the owner's own file, so the trigger is a malformed page rather than an attacker.
- Evidence: `if (name == QLatin1String("head")) { out += tag; if (headEnd < 0) headEnd = out.size(); ...}` and `out.insert(headEnd, ... Content-Security-Policy ...)`
- Suggested fix: refuse the page, as for `<base>`, when any start tag other than `html` (or head-only elements such as meta, link, title, style) or any non-whitespace text appears before the first `<head>`. Alternatively, always emit a fresh `<head>` with the CSP at the top of the output and drop the owner's head start tag.

## Checked and fine
- Pipe identity (F-05): the client opens the pipe itself with `SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION` and checks the server's PID, session and user SID before QLocalSocket reads or writes a byte (SpindleControl.cpp:358-413, 424-453). A failed check or ERROR_ACCESS_DENIED gives Refused with no automatic retry (374-392). Confirms the fix for F-05. A same-user, lower-integrity process would pass the check; the protocol doc (lines 44-45) accepts same-user trust explicitly.
- Open timeout and lease (F-10): the 5 s open timer is armed on every openSession, including the re-open after a lost lease, and is stopped by the matching reply only (462-485, 601-603). A refused renewal asks for the lease again on the same pipe (499-509, 637-647). Lease expiry is counted from the time the request was sent and aborts the connection (759-765). resetSession clears every timer and id (316-326). Confirms the fix for F-10, apart from MUS-2.
- 64 KiB frames: outgoing changes over the limit are refused before anything is sent and reported as certain (`rejected`) (658-665, 709-716). Incoming lines over the limit, unterminated buffers over the limit, and non-object JSON close the connection as protocol violations (529-568). The loop guards against the socket being dropped re-entrantly during `replied` (543).
- Pending requests become `uncertain` on timeout, disconnect, reconnect or pipe switch (726-758). Each snapshot is accepted only at the same or a higher revision, except on a detected epoch change (577-611).
- Per-request provider: `canRetry` limits the re-check to Apple Music or unnamed providers (SpindleControl.cpp:118-124). providerDisplayName is shared with the database view (SpindleQueue.cpp:158-174), and the self-test covers it (MusicSelfTest.cpp:397-415).
- GSMTC stop: requestStop sets `stop` and takes `inflight` under the same mutex that bounded() uses to register a call, so a call cannot slip in uncancelled (GsmtcReader.cpp:266-300, 902-923). The destructors join (864-867; NowPlayingService.cpp:49-55). The callback never runs on two threads at once, because start() joins the old run first (see MUS-1 for the cost).
- The SpindleQueue database reader is read-only (READONLY|URI, query_only, NO_CKPT_ON_CLOSE). It uses one read transaction per read and drops stale snapshots after a path change (SpindleQueue.cpp:364-390, 527-545, 753-761).
- Overlay generation and sequence resync (F-06): every event is numbered per stream (deliver, LiquidGlassOverlay.cpp:1623-1663). A clear advances the generation, and the snapshot carries look, gen, seq and the messages that have not faded, within the byte limit (1760-1791). I traced the bridge's fresh()/sync()/remember() through these cases: page loaded mid-stream, missed clear, snapshot from another generation, deleted message, repeated snapshot, avatar patch on an unsynced page. Each case behaves as intended (bridge.js:193-246; the scenarios match tests/overlay/bridge.test.mjs). Confirms the fix for F-06.
- purgePending (F-07 moderation part): delete, clearuser and clear drop unsent messages only for the streams the moderation event goes to, and go out ahead of messages waiting for avatars (1521-1587). Late avatars are patched into `shown`, so snapshots carry them (1638-1643, 1684-1702). Ordinary messages still wait in order for an avatar for up to 1.5 s, by design.
- transformIndex parsing: comments (including `<!-->`, `<!--->`, `--!>`), bogus comments, doctype, raw-text and RCDATA elements, quoted `>` in attributes, `<base>`, `<plaintext>`, meta refresh, inline scripts, twitch-auth.js and unknown scripts are all handled, and the script order is checked (187-406). Comments are dropped from the copy, which confirms the fix for F-27. The exception is MUS-5.
- The guard and bridge validate every field. Images are limited to the two CDNs by regex and by CSP img-src. Text arrives as data. Look keys are allowlisted on both sides (LiquidGlassOverlay.cpp:920-959; bridge.js:34-60, 73-118).
- Copy and check work runs on the single-thread pool. The `cancel` flag and the destructor's waitForDone keep `this` valid for queued results, and stale checks are dropped by generation (753-880).

## Not reviewed
- Nothing in the bundle was skipped. I did not open the callers of these classes (Music page, OverlayPanel, QA drivers such as QaSpindleE2E.cpp and QaOverlaySync.cpp), the owner's Liquid Glass script.js (not in the repository), or Spindle's own server code. So the findings that depend on the real Spindle owner's behaviour (MUS-3, MUS-4) are SUSPECTED. I did not run tests/overlay/bridge.test.mjs, as the brief forbids it.
