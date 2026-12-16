# Coverage: QAX (Stage 4 QA steps, QA helpers, icon script, OBS config fixture)

Reviewer: QAX subagent, Repository and commit: spindle-studio 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

All files were read at 47209a9 with `git show 47209a9:<path>` (the working tree has uncommitted edits to the QA files and was not read). Read-only: nothing was built, run or fetched. `tests/fixtures/obs-config/basic/profiles/Fixture_1440p60/service.json` was excluded on purpose and not opened.

## Manifest

| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| app/src/qa/QaNetwork.hpp | 18 | 1-18 | |
| app/src/qa/QaNetwork.cpp | 77 | 1-77 | TCP-only connection snapshot |
| app/src/qa/QaGraphicsSampler.hpp | 57 | 1-57 | QAX-8 |
| app/src/qa/QaGraphicsSampler.cpp | 318 | 1-318 | QAX-8 |
| app/src/qa/QaActivity.cpp | 480 | 1-480 | |
| app/src/qa/QaAlerts.cpp | 1220 | 1-1220 | redirects recordings (reference for QAX-4) |
| app/src/qa/QaAutomation.cpp | 1182 | 1-1182 | |
| app/src/qa/QaChatActions.cpp | 379 | 1-379 | QAX-1 |
| app/src/qa/QaCreator.cpp | 283 | 1-283 | |
| app/src/qa/QaFinal.cpp | 1767 | 1-1767 | QAX-4, QAX-5 |
| app/src/qa/QaFlow.cpp | 664 | 1-664 | QAX-9 |
| app/src/qa/QaHotkeys.cpp | 242 | 1-242 | QAX-3 |
| app/src/qa/QaInsights.cpp | 567 | 1-567 | QAX-4, QAX-7 |
| app/src/qa/QaNativeClip.cpp | 241 | 1-241 | QAX-6 |
| app/src/qa/QaOverlay.cpp | 364 | 1-364 | |
| app/src/qa/QaScenes.cpp | 448 | 1-448 | QAX-2 |
| app/src/qa/QaStudioMode.cpp | 432 | 1-432 | QAX-4 |
| scripts/make-icon.py | 136 | 1-136 | |
| tests/fixtures/obs-config/README.md | 22 | 1-22 | |
| tests/fixtures/obs-config/basic/profiles/Fixture_1440p60/basic.ini | 41 | 1-41 | fake secrets only |
| tests/fixtures/obs-config/basic/profiles/Fixture_1440p60/recordEncoder.json | 7 (no final newline, 8 lines shown) | 1-8 | fake secret only |
| tests/fixtures/obs-config/basic/profiles/Fixture_1440p60/streamEncoder.json | 6 (no final newline, 7 lines shown) | 1-7 | |
| tests/fixtures/obs-config/basic/scenes/Fixture Show.json | 922 | 1-922 | |
| tests/fixtures/obs-config/basic/scenes/Unreadable.json | 1 | 1 | deliberately invalid JSON |

Supporting code read in part to confirm findings (not in the bundle): app/src/ui/chat/ChatPage.cpp 238-258, 425-435, 472-479, 585-610; app/src/ui/Widgets.cpp 272-299; app/src/music/SpindleControl.cpp 455-479; app/src/core/Paths.cpp 94-102; app/src/core/AppSettings.cpp (default recording directory); app/src/app/Studio.cpp 198-223, 460-500; app/src/main.cpp 145-170; app/src/core/SecretStore.cpp 1-70; app/src/twitch/TwitchAuth.hpp and .cpp 55-185; app/src/events/EventBus.cpp 100-200; app/src/qa/QaRunner.cpp 215-245, 1160-1185; app/src/qa/QaStage3.cpp 255-272.

## Findings

### QAX-1 (P2, CONFIRMED): "the page's own check still blocks the action" can never fail, and Reply is not checked at all
- Where: app/src/qa/QaChatActions.cpp:226-238 (claim at 9-11); app/src/ui/chat/ChatPage.cpp:243-253, 472-479, 585-605
- What: After `bReply->click(); bTimeout->click(); bDelete->click();` the step reads `QApplication::activeModalWidget() == nullptr` and records it as `pageBlockedTestLine`. The page's moderation path shows its confirmation with `confirm()`, a blocking `QDialog::exec()`. If the page did act on the TEST line, `click()` would not return until the dialog closed, so after the three clicks no modal can be active: the expression is true by construction. The Reply action does not open a dialog at all (`setReply()` shows the reply bar and sets `m_replyTo`), so a page that accepted Reply on a TEST line is not observed by anything.
- Failure scenario: A change to `ChatPage::quickActionsFor()` makes a TEST line `reply && replyEnabled`. Clicking Reply (or pressing R, lines 216-219) now arms a reply to the fake line; the step still records `pageBlockedTestLine: true` and passes. For Delete/Time out a regression would block inside `click()` until the watchdog fires, so it shows up as a hang with an unrelated message, not as this check failing.
- Evidence:
  ```
  bReply->click();
  bTimeout->click();
  bDelete->click();
  const QStringList clicks = *emitted;
  const bool noModal = QApplication::activeModalWidget() == nullptr;
  ...
  expect(noModal, QStringLiteral("the page acted on a TEST line"));
  ```
- Suggested fix: Check page state after the clicks: the reply bar is hidden and the pending reply id is empty. For moderation, arm a zero-delay `QTimer::singleShot` before each click that records `activeModalWidget()` (and rejects it) while the nested loop runs, or count calls through a test hook on `moderate()`.

### QAX-2 (P2, CONFIRMED): the relink step writes a decoy LUT but never checks which file the LUT was relinked to
- Where: app/src/qa/QaScenes.cpp:134-138, 170-172, 289-290, 321-331, 344-349, 416-423
- What: The step creates the missing `clut_filter` LUT (`oldLut`), then writes both the correct moved file (`newLut`, under `Stream/Grading/`) and a decoy with the same name (`decoyLut`, under `Downloads/`). After relinking, it checks the logo path (330) and the badge path (348). For the LUT it only checks that nothing is missing and, after reopening, that the panel still has one filter (`filters(...).size() == 1`). The filter's `image_path` is never compared with `newLut`.
- Failure scenario: A relink-ranking regression picks the first candidate found, or the shallowest path, and points the grade at `Downloads/qa-lut.png`. The decoy exists, so `missingAssets()` drops to the badge only, the first-apply report is unchanged, the filter count is still 1 after reopen, and the step passes while the user's grade now loads the wrong LUT. The decoy exists to catch exactly this case, but nothing asserts against it.
- Evidence:
  ```
  const QString newLut = moved + QStringLiteral("/Stream/Grading/qa-lut.png");
  const QString decoyLut = moved + QStringLiteral("/Downloads/qa-lut.png");
  ...
  lut = int(eng->filters(i.sourceUuid).size());
  expect(lut == 1, QStringLiteral("the LUT filter did not survive the reopen"));
  ```
- Suggested fix: After the first apply (and again after reopen), read the panel filter's `image_path` setting and `expect(samePath(path) == samePath(newLut))`. Also expect it is not `decoyLut`.

### QAX-3 (P2, CONFIRMED): the next-scene and Transition hotkey checks pass on their own when the collection has fewer than two scenes
- Where: app/src/qa/QaHotkeys.cpp:184-192
- What: Both checks are written `eng->scenes().size() < 2 || ...`. The step does not create any scenes, so it depends on whatever collection is loaded at that point. With one scene, "the next-scene hotkey did not change Preview" and "the Transition hotkey did not commit Preview" cannot fail, and the result records no skip.
- Failure scenario: The step runs on a fresh QA config, or after a step that left a one-scene collection. `scene.next` and `studio.transition` are broken (for example, the hotkey ids are not routed). Both expectations are satisfied through `size() < 2`, and the step reports the hotkeys as working.
- Evidence:
  ```
  const bool moved = eng->scenes().size() < 2 || staged != previewBefore;
  ...
  const bool committed = eng->scenes().size() < 2 || eng->currentSceneUuid() == staged;
  ```
- Suggested fix: Create two QA scenes at the start of the step (and remove them in cleanup), or fail or explicitly skip with a recorded reason when there are fewer than two.

### QAX-4 (P2, SUSPECTED): three QA recordings go to the profile's recording folder, which defaults to the owner's Videos folder, not the QA output folder
- Where: app/src/qa/QaFinal.cpp:1097-1127 (Tonearm output capture); app/src/qa/QaInsights.cpp:276-293 (changes only `format`); app/src/qa/QaStudioMode.cpp:232-237; default in app/src/core/Paths.cpp:96-102
- What: QaAlerts.cpp:205-211 / 861-867 and QaStage3.cpp:266-270 set `p.recording.directory` to `<qa out>/recordings` before recording. The three steps above start a recording with whatever directory the profile has. `paths::defaultRecordingDir()` is `<MoviesLocation>/Spindle Studio` and does not depend on the isolated `--config-dir`. QaFinal copies the result into the QA folder (1120) but does not delete the original. QaStudioMode and QaInsights do not delete their recordings either (QaInsights removes only its stream file and CSVs, 377/461-462/550-551).
- Failure scenario: A QA run in a fresh isolated config where these steps run before any step that redirects the directory, or where only one of these steps is selected. Each run leaves `.mkv`/`.mp4` files named like normal recordings in the owner's real `Videos/Spindle Studio` folder, mixed with their own recordings. This is a write outside the QA sandbox. Whether it happens depends on step order, so it is SUSPECTED.
- Evidence (QaInsights.cpp:279-281, only the format is changed):
  ```
  ProfileConfig p = m_studio->settings().profile();
  p.recording.format = QStringLiteral("mkv");
  m_studio->updateProfile(p);
  ```
  Paths.cpp:98-101: `videos = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation); ... return QDir::cleanPath(videos + QStringLiteral("/Spindle Studio"));`
- Suggested fix: In each recording step, set `p.recording.directory = QDir(m_out).filePath("recordings")` (as QaAlerts does) and restore the saved `RecordingConfig` afterwards. Alternatively, have QaRunner point the profile's recording directory into the QA output once at start, and assert it is under `m_out` before any `startRecording`.

### QAX-5 (P3, CONFIRMED): Spindle control stage 0 opens a session with a real Spindle on the production pipe, while its note says "QA sent nothing"
- Where: app/src/qa/QaFinal.cpp:477-493; app/src/music/SpindleControl.cpp:455-479
- What: Stage 0 sets the production pipe name and `setWanted(viewer, true)`, then waits for any state other than Connecting/Off. When a real Spindle is running, the client connects and `onConnected` sends `session.open`, which takes that Spindle's control lease. The stage then records "A real Spindle offers control; QA sent nothing and stopped." This contradicts both the note and the runner's statement that QA does not talk to a Spindle the owner may have running.
- Failure scenario: The owner has Spindle and their normal Spindle Studio open while running QA. The QA instance opens a session on the real pipe, so for the length of the step the owner's own Studio can be pushed to read-only (the lease is held by the QA client) until QA disconnects. The QA report says nothing was sent.
- Evidence:
  ```
  c->setPipeName(music::SpindleControl::productionPipeName());
  c->setWanted(viewer, true);
  ...
  QStringLiteral("A real Spindle offers control; QA sent nothing and stopped.")
  ```
- Suggested fix: Before connecting, probe only whether the production pipe exists (for example `WaitNamedPipe` with a 0 timeout, or a client option that connects without `session.open`). Skip the stage if the pipe exists, and never call `setWanted` on the production name in QA.

### QAX-6 (P3, CONFIRMED): the NativeClip step's header describes a geometry check that the step does not contain
- Where: app/src/qa/QaNativeClip.cpp:13-14
- What: The header says "The window's geometry is checked too: no surface may show outside its ancestors and none may cover a control." The step compares only the composited image strips (clipped vs hidden vs spill). Nothing in the file compares native-window regions or rectangles with ancestor or control geometry.
- Failure scenario: A NativeClip regression that leaves a surface's region covering a control button outside the scrolled strip (for example, the region is computed against the wrong ancestor horizontally) is not detected. Reviewers relying on the header assume it is covered.
- Evidence: header lines 13-14 as quoted above. No geometry assertion follows in lines 15-241.
- Suggested fix: Implement the check (for each preview/audition HWND, `GetWindowRgn`/`GetWindowRect` intersected with each ancestor's visible rect and with sibling control rects), or remove the sentence.

### QAX-7 (P3, CONFIRMED): readings CSV check indexes `c[7]` when a row has exactly 7 fields
- Where: app/src/qa/QaInsights.cpp:471-474
- What: The guard is `c.size() > 6`, but the body reads `c[7]`. A row with exactly 7 comma-separated fields triggers `Q_ASSERT` in debug builds and reads out of bounds in release.
- Failure scenario: A CSV-writer regression that truncates rows (the very thing the shape check is there to report) crashes the QA process instead of producing "readings CSV shape wrong". The whole run is lost and the report does not show the cause.
- Evidence: `if (c.size() > 6 && c[6].isEmpty() && c[7].isEmpty())`
- Suggested fix: `c.size() > 7`.

### QAX-8 (P3, SUSPECTED): the graphics sampler unwinds the stack while the graphics thread is suspended, which can wait on a loader lock that thread holds
- Where: app/src/qa/QaGraphicsSampler.cpp:29-53, 151-161; claim in app/src/qa/QaGraphicsSampler.hpp:17-20
- What: The header says the sampler "never waits on a lock the suspended thread might hold". However, `unwind()` calls `RtlLookupFunctionEntry` / `RtlVirtualUnwind` between `SuspendThread` and `ResumeThread`. `RtlLookupFunctionEntry` takes the loader's inverted-function-table lock in shared mode, and the dynamic-function-table lock for addresses outside images. If the graphics thread is suspended while it holds one of those exclusively (during a module load or unload, or while registering a dynamic function table), the sampler thread blocks and never resumes the target.
- Failure scenario: With `SPINDLE_QA_GFX_SAMPLER` set, the graphics thread loads a module (a driver DLL, or a plugin lazily loading one) at the moment it is sampled. The sampler blocks on the lock and the graphics thread stays suspended, so rendering and the QA run hang. This is limited to the opt-in diagnostic and depends on timing.
- Evidence:
  ```
  if (SuspendThread(target) == DWORD(-1)) { ... }
  ...
  if (GetThreadContext(target, &ctx))
      depth = unwind(ctx, m_samples[i].pc, kDepth);   // RtlLookupFunctionEntry inside
  ResumeThread(target);
  ```
- Suggested fix: While suspended, copy only the context and the top of the stack (a fixed number of bytes from `Rsp`) into the preallocated buffer, resume, and then unwind against the copy. Or resolve function entries from a module/unwind-table map built before sampling starts, so no ntdll lookup runs while suspended.

### QAX-9 (P3, CONFIRMED): the Flow drop-line check dereferences a possibly null child
- Where: app/src/qa/QaFlow.cpp:295
- What: `area->findChild<QFrame *>("FlowDropLine")->isVisible()` dereferences the result without a null check.
- Failure scenario: The drop indicator is renamed, created lazily on first drag, or removed in a refactor. The QA process crashes with an access violation instead of failing "drop line not shown", and every later step's result is lost.
- Evidence: `const bool lineShown = area->findChild<QFrame *>(QStringLiteral("FlowDropLine"))->isVisible();`
- Suggested fix: `QFrame *line = area->findChild<QFrame *>(...); const bool lineShown = line && line->isVisible();` and `expect(line, "drop line missing")`.

## Checked and fine

- Credential isolation: `--qa`/`--config-dir` switch the secret namespace (main.cpp:155-162), and the Twitch step uses `setEndpointsForTesting` with a separate `twitch/oauth-qa-test` slot and loopback-only MockTwitch endpoints (QaFinal.cpp 1543-1721). The F-14 client-id checks (refresh and revoke clients) are present and assert the right ids. The QaInsights loopback RTMP stream uses a throwaway key in the isolated namespace.
- QaAutomation installs its fixture outlet and rewards before arming, and restores `qaUseOutlet(nullptr)` and the Helix backend in `done` (1155-1178). Its checks compare emitted actions with expected lists and are not vacuous.
- QaAlerts: the owner's alert pack and collection are opened read-only, a sanitised copy goes into the QA config, and all three recording sub-steps redirect to the QA output (205-211, 861-867, 1057-1063). The audition is muted by accessible name. Bus checks are valid because `EventBus::publishTwitch` delivers synchronously.
- QaOverlay hashes the owner's overlay folder before and after (read-only). The CEF page fetching an emote from the Twitch CDN is acknowledged in the step as by design.
- QaActivity: the 50 ms stall threshold (`worst < 50000` µs) is correct. The step 2 shown == category count is self-referential, but step 1 already validates the counts.
- QaStudioMode reopen: `Studio::openCollection` reloads from disk even for the same name (Studio.cpp:198-223), so the reopen assertions test the saved file. The tally check runs before `next()`.
- QaCreator: decoder and allowlist checks assert on actual results. Image prefs are changed only in the QA config.
- QaNetwork: the snapshot is TCP only (UDP/QUIC not covered), and IPv4-mapped loopback would show as a false failure, not a false pass. This limits what it can catch but does not mislead in the passing direction for TCP.
- scripts/make-icon.py: correct PNG chunk CRCs, ICO directory (256 encoded as 0, 32 bpp, offsets cumulative). It writes only to the paths given on the command line.
- tests/fixtures/obs-config: all secret-like values carry the `SPINDLE-FIXTURE-FAKE-SECRET` marker. Paths are synthetic (`D:/Spindle Fixture/...`, `C:/Spindle Fixture/...`) apart from a stock Windows wallpaper path used as the "present" image. Device ids are fake. No real account, host or user path. Unreadable.json is deliberately invalid. The content matches the README description (two scenes, a group, browser/VST/unknown/device sources, a fake token in a URL).
- Minor hygiene, not reported as findings: QaFlow's `done` (639-660) does not restore `ae->qaUseOutlet(nullptr)` as QaAutomation does, so the FlowOutlet fixture stays installed for later steps. QaHotkeys cleanup clears the edits without `editingFinished`, so test bindings remain in the QA config. QaGraphicsSampler `start()` after `stop()` reopens the thread handle without closing the old one. In QaFinal, Tonearm frequency deltas and arcade captures are recorded but not asserted (already acknowledged in the code).

## Not reviewed

- tests/fixtures/obs-config/basic/profiles/Fixture_1440p60/service.json (excluded by the brief).
- The QA script and analysis tooling that consumes the JSON results and recordings (for example the audio/visual measurements QaAlerts defers to "the QA script"), and the QaRunner step order beyond lines 215-245 and 1160-1185. QAX-4 is SUSPECTED because the order was not fully traced.
- Runtime behaviour: nothing was built or run, so the timing-dependent waits (`after(ms)`, `waitFor`) were judged only by reading the code.
