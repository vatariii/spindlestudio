# Source coverage manifest (A05)

Fourteen independent read-only reviewers read the files below in full at Studio `47209a91adcea308246913ada986daf6598aaf41` (companions at the commits named): eight in the first round (ENG, UIA, UIB, UIC, QAL, QA4, SPD, TNK) and six in the second (AST, AUT, COR, MUS, QAX, TWI), which covered the files the first round left out. Each section is copied from that reviewer's report; the full reports, with findings and the parts checked and found fine, are in `coverage/`. Decisions and fixes for every finding are in `docs/STAGE4_FINDINGS.md`.

## AST (asset library, metadata worker, self-test; libobs alert stage, audio meter, audition, browser events)
Reviewer: AST subagent, Repository and commit: spindle-studio 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

Everything was read with `git show 47209a9:<path>`. Stage 4 changes were read with `git diff 803e44e 47209a9`: only ObsAlertStage.cpp/.hpp, ObsAudition.cpp and ObsBrowserEvents.cpp/.hpp changed in this bundle. The assets files did not change. libobs behaviour was checked against upstream/obs-studio (read only): obs_queue_task and the graphics loop order (obs.c, obs-video.c), obs_source_set_async_decoupled and obs_source_active (obs-source.c), the volmeter callback locking (obs-audio-controls.c), ffmpeg_source update/activate/deactivate/stop/restart (plugins/obs-ffmpeg/obs-ffmpeg-source.c) and mp_media reset/eof/stop (shared/media-playback/media.c).

### Manifest
| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| app/src/assets/AssetLibrary.cpp | 1619 | 1-1619 | scan thread, merge, save, relink, probe apply |
| app/src/assets/AssetLibrary.hpp | 284 | 1-284 | |
| app/src/assets/AssetsSelfTest.cpp | 735 | 1-735 | |
| app/src/assets/AssetsSelfTest.hpp | 32 | 1-32 | |
| app/src/assets/MetadataWorker.cpp | 1128 | 1-1128 | thread pool, FFmpeg probe/thumbnail, disk cache |
| app/src/assets/MetadataWorker.hpp | 137 | 1-137 | |
| app/src/engine/ObsAlertStage.cpp | 632 | 1-632 | plus the Stage 4 diff |
| app/src/engine/ObsAlertStage.hpp | 118 | 1-118 | plus the Stage 4 diff |
| app/src/engine/ObsAudioMeter.cpp | 64 | 1-64 | |
| app/src/engine/ObsAudioMeter.hpp | 38 | 1-38 | |
| app/src/engine/ObsAudition.cpp | 275 | 1-275 | plus the Stage 4 diff |
| app/src/engine/ObsAudition.hpp | 59 | 1-59 | |
| app/src/engine/ObsBrowserEvents.cpp | 123 | 1-123 | plus the Stage 4 diff |
| app/src/engine/ObsBrowserEvents.hpp | 42 | 1-42 | plus the Stage 4 diff |

Context read only to trace call paths (outside this bundle, not reviewed): AlertEngine.cpp 1380-1530, AlertsPage.cpp 835-905, ObsEngine.cpp 800-840, 925-947, 1060-1100 and 2200-2240, OverlayPanel.cpp 290-312, TonearmPanel.cpp 655-680, LiquidGlassOverlay.cpp 1170-1190, AssetsPage.cpp 895-920.

## AUT (automation engine and channel-point rewards, alert engine and alert packs, chat model/service/assets/image cache)
Reviewer: AUT subagent, Repository and commit: spindle-studio 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

All files read with `git show 47209a9:<path>`; Stage 4 changes read with `git diff 803e44e 47209a9 -- <path>`. Supporting reads (not in bundle, read only to check semantics): app/src/core/AsyncFileAppender.hpp (whole), AsyncFileAppender.cpp (append/dropped lines), app/src/engine/ObsAlertStage.cpp lines 375-560 (load/ready/play/stop).

### Manifest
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

## COR (core, app controller, health, logging, events, build glue)
Reviewer: COR subagent, Repository and commit: spindle-studio 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

All files were read with `git show 47209a9:<path>`. Stage 4 changes were read with `git diff 803e44e 47209a9 -- <path>`. Nothing was built or run.

### Manifest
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

## ENG

Reviewer: ENG coverage subagent. Repository and commit: <studio repo> 47209a91adcea308246913ada986daf6598aaf41. Date: 2026-12-16.

The working tree under app/ equals the commit; `git status` shows only CHANGES.md, docs/ARCHITECTURE.md and docs/BUILD.md modified. Nothing was built or run.

### Manifest

| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| app/src/engine/ObsEngine.cpp | 3151 | 1-3151 | Read in chunks of about 400 lines. |
| app/src/engine/ObsEngine.hpp | 397 | 1-397 | |
| app/src/engine/ObsEngineFilters.cpp | 347 | 1-347 | ObsAlertStage.cpp 1-120 read for context (setAlertLevel). |
| app/src/engine/ObsEngineStream.cpp | 571 | 1-571 | |
| app/src/engine/ObsPreview.cpp | 539 | 1-539 | |
| app/src/engine/ObsPreview.hpp | 132 | 1-132 | |
| app/src/engine/ObsPropertiesDialog.cpp | 133 | 1-133 | |
| app/src/engine/ObsPropertiesDialog.hpp | 26 | 1-26 | |
| app/src/engine/ObsTransitions.cpp | 530 | 1-530 | |
| app/src/engine/ObsTranslator.cpp | 32 | 1-32 | |
| app/src/engine/ObsTranslator.hpp | 29 | 1-29 | |
| app/src/engine/TestPatternSource.cpp | 231 | 1-231 | |
| app/src/main.cpp | 313 | 1-313 | |
| app/src/migration/ObsImport.cpp | 605 | 1-605 | |
| app/src/migration/ObsImport.hpp | 112 | 1-112 | |
| app/src/migration/TransitionReconcile.cpp | 341 | 1-341 | |
| app/src/migration/TransitionReconcile.hpp | 72 | 1-72 | |
| app/src/engine/ObsStudioMode.cpp | 150 | 1-150 | |
| app/src/engine/ObsAudioFloor.cpp | 192 | 1-192 | |
| app/src/engine/ObsAudioFloor.hpp | 42 | 1-42 | |
| app/src/engine/NativeClip.cpp | 76 | 1-76 | |
| app/src/engine/NativeClip.hpp | 45 | 1-45 | |
| app/src/engine/BroadcastEngine.hpp | 374 | 1-374 | Consult-as-needed; read in full. |
| app/src/core/ChromiumSwitches.cpp | 294 | 1-294 | Extra read for the main() relaunch risk area. |
| app/src/core/ChromiumSwitches.hpp | 68 | 1-68 | Extra read for the relaunch risk area. |
| app/src/engine/EngineTypes.hpp | 382 | none | Consult-as-needed; not needed. |

Upstream contracts consulted (upstream/obs-studio, unmodified):
- libobs/obs-source.c: filter add, move and enum, and obs_source_release (with its NULL-obs guard).
- libobs/obs.c: obs_enum_sources and obs_get_video.
- libobs/obs-output.c: obs_output_active.
- libobs/obs-scene.c: the selected flag.
- libobs/obs-module.c: safe modules and core module loading.
- libobs/obs-core-modules-loader-win.c.
- libobs/util/platform-windows.c: get_dll_ver.
- win-version.h.
- plugins/win-capture/plugin-main.c and game-capture-file-init.c.

## MUS (media session, now playing, Spindle control client, Liquid Glass overlay)
Reviewer: MUS subagent, Repository and commit: spindle-studio 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

All files were read with `git show 47209a9:<path>`. Stage 4 changes were read with `git diff 803e44e 47209a9 -- <path>`. Nothing was built or run.

### Manifest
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

## QA4 (Stage 4 QA steps and measurement tools)

Reviewer: QA4 subagent, Repository and commit: <studio repo> 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

### Manifest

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

## QAL (QA harness and tests audit)
Reviewer: QAL subagent, Repository and commit: <studio repo> 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

### Manifest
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

## QAX (Stage 4 QA steps, QA helpers, icon script, OBS config fixture)

Reviewer: QAX subagent, Repository and commit: spindle-studio 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

All files were read at 47209a9 with `git show 47209a9:<path>` (the working tree has uncommitted edits to the QA files and was not read). Read-only: nothing was built, run or fetched. `tests/fixtures/obs-config/basic/profiles/Fixture_1440p60/service.json` was excluded on purpose and not opened.

### Manifest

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

## SPD (Spindle Python: spindle/ and app.py, plus the Studio control diff)
Reviewer: subagent (SPD), Repository and commit: spindle-review clone, branch review/studio-control-on-0.9.0, 4ff12cb976b6b0ed3b27405ca4108a27ae1e2e21, Date: 2026-12-16

The scope was larger than the brief's estimate: 86 files, 26,076 lines rather than about 15,000. Every file was read in full. Also read: `git diff --stat 9d66539..HEAD` (23 files, +5061/-55), the whole diff of every changed file under spindle/ plus docs/STUDIO_CONTROL.md (218 lines), and the client protocol document (`git -C spindle-studio show 47209a9:docs/SPINDLE_CONTROL_PROTOCOL.md`, 238 lines). I did not run, build or test anything. I opened no token, settings, database or service.json file and did not touch the production folder.

### Manifest
| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| app.py | 10 | 1-10 | |
| spindle/__init__.py | 2 | 1-2 | |
| spindle/__main__.py | 10 | 1-10 | |
| spindle/apple_media.py | 217 | 1-217 | |
| spindle/auto_queue.py | 1201 | 1-1201 | changed in diff |
| spindle/catalog.py | 305 | 1-305 | |
| spindle/commands.py | 321 | 1-321 | changed in diff |
| spindle/control/__init__.py | 23 | 1-23 | new, read first |
| spindle/control/pipe.py | 834 | 1-834 | new, read first |
| spindle/control/protocol.py | 238 | 1-238 | new, read first |
| spindle/control/qt_bridge.py | 106 | 1-106 | new, read first |
| spindle/control/server.py | 404 | 1-404 | new, read first |
| spindle/control/service.py | 378 | 1-378 | new, read first |
| spindle/control/snapshot.py | 259 | 1-259 | new, read first |
| spindle/diagnostics.py | 167 | 1-167 | |
| spindle/gui/__init__.py | 6 | 1-6 | |
| spindle/gui/anim.py | 66 | 1-66 | |
| spindle/gui/artwork.py | 539 | 1-539 | |
| spindle/gui/atmosphere.py | 683 | 1-683 | |
| spindle/gui/brand.py | 176 | 1-176 | |
| spindle/gui/brand_paths.py | 109 | 1-109 | generated SVG path data |
| spindle/gui/covers.py | 364 | 1-364 | |
| spindle/gui/data.py | 588 | 1-588 | |
| spindle/gui/dialogs.py | 206 | 1-206 | |
| spindle/gui/fonts.py | 145 | 1-145 | |
| spindle/gui/icons.py | 162 | 1-162 | |
| spindle/gui/modes.py | 1044 | 1-1044 | |
| spindle/gui/music_settings.py | 205 | 1-205 | |
| spindle/gui/now.py | 638 | 1-638 | |
| spindle/gui/pages.py | 272 | 1-272 | |
| spindle/gui/prefs.py | 73 | 1-73 | |
| spindle/gui/provider_health.py | 250 | 1-250 | |
| spindle/gui/settings_form.py | 251 | 1-251 | changed in diff |
| spindle/gui/settings_page.py | 483 | 1-483 | |
| spindle/gui/studio.py | 884 | 1-884 | |
| spindle/gui/system.py | 61 | 1-61 | |
| spindle/gui/theme.py | 446 | 1-446 | |
| spindle/gui/thread.py | 458 | 1-458 | |
| spindle/gui/widgets.py | 756 | 1-756 | |
| spindle/media_monitor.py | 207 | 1-207 | |
| spindle/models.py | 53 | 1-53 | |
| spindle/motion/__init__.py | 18 | 1-18 | |
| spindle/motion/hls.py | 559 | 1-559 | |
| spindle/motion/index.py | 71 | 1-71 | |
| spindle/motion/match.py | 254 | 1-254 | |
| spindle/motion/remote.py | 277 | 1-277 | |
| spindle/motion/resolver.py | 152 | 1-152 | |
| spindle/motion/stills.py | 155 | 1-155 | |
| spindle/music_service.py | 368 | 1-368 | |
| spindle/native_queue.py | 1540 | 1-1540 | |
| spindle/providers/__init__.py | 8 | 1-8 | |
| spindle/providers/apple.py | 180 | 1-180 | |
| spindle/providers/contracts.py | 306 | 1-306 | |
| spindle/providers/fake.py | 201 | 1-201 | |
| spindle/providers/occurrence.py | 88 | 1-88 | |
| spindle/providers/reconcile.py | 112 | 1-112 | |
| spindle/providers/runtime.py | 268 | 1-268 | |
| spindle/providers/session.py | 244 | 1-244 | |
| spindle/providers/spotify/__init__.py | 13 | 1-13 | |
| spindle/providers/spotify/account.py | 163 | 1-163 | |
| spindle/providers/spotify/api.py | 221 | 1-221 | |
| spindle/providers/spotify/auth.py | 329 | 1-329 | |
| spindle/providers/spotify/callback.py | 104 | 1-104 | |
| spindle/providers/spotify/catalog.py | 53 | 1-53 | |
| spindle/providers/spotify/covers.py | 105 | 1-105 | |
| spindle/providers/spotify/errors.py | 57 | 1-57 | |
| spindle/providers/spotify/limits.py | 72 | 1-72 | |
| spindle/providers/spotify/links.py | 50 | 1-50 | |
| spindle/providers/spotify/parse.py | 88 | 1-88 | |
| spindle/providers/spotify/pkce.py | 34 | 1-34 | |
| spindle/providers/spotify/provider.py | 183 | 1-183 | |
| spindle/providers/spotify/tokens.py | 208 | 1-208 | |
| spindle/providers/spotify/transport.py | 118 | 1-118 | |
| spindle/queue_store.py | 948 | 1-948 | |
| spindle/restore.py | 539 | 1-539 | |
| spindle/settings.py | 127 | 1-127 | changed in diff |
| spindle/twitch.py | 340 | 1-340 | |
| spindle/ui.py | 1801 | 1-1801 | changed in diff |
| spindle/uia2/__init__.py | 11 | 1-11 | |
| spindle/uia2/backend.py | 973 | 1-973 | |
| spindle/uia2/bridge.py | 159 | 1-159 | |
| spindle/uia2/focus.py | 384 | 1-384 | |
| spindle/uia2/matching.py | 289 | 1-289 | |
| spindle/uia2/session.py | 306 | 1-306 | |
| Total | 26076 | 26076 | |

## TNK (Tonearm + Kerlo)

Reviewer: coverage subagent TNK. Repositories and commits:
- Tonearm, `<tonearm repo>`, 1940a00f95914e7bf80a7b716d30b17817bc121f
- Kerlo, `<kerlo clone>`, fbca36ac7cfe8605e81bed533d32068672309633

Date: 2026-12-16

Method: read-only. Every C/C++ file under Tonearm `src/` (82 files, 17,574 lines) and every `.cs` file in Kerlo (11 files, 1,237 lines) was read in full with Read. Only `git rev-parse`, `git ls-files`, `git show`, `git grep`, `grep`, `sed -n` and `wc` were run. Nothing was built, run or changed.

### Manifest

#### Tonearm (src/)

| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| src/obs/tonearm-source.cpp | 359 | 1-359 | source lifecycle, update/tick/render (TNK-1) |
| src/obs/tonearm-source.hpp | 6 | 1-6 | |
| src/obs/plugin-main.cpp | 33 | 1-33 | module unload order |
| src/obs/motion-player.cpp | 607 | 1-607 | TNK-1 |
| src/obs/motion-player.hpp | 129 | 1-129 | |
| src/obs/remote-motion-source.cpp | 412 | 1-412 | hosts contacted (TNK-3) |
| src/obs/remote-motion-source.hpp | 18 | 1-18 | |
| src/obs/http-client.cpp | 345 | 1-345 | WinHTTP async, TLS, caps |
| src/obs/http-client.hpp | 54 | 1-54 | |
| src/obs/http-client-testing.hpp | 19 | 1-19 | |
| src/obs/hls-cache.cpp | 571 | 1-571 | HLS download/cache |
| src/obs/hls-cache.hpp | 17 | 1-17 | |
| src/obs/motion-index.cpp | 187 | 1-187 | |
| src/obs/motion-index.hpp | 19 | 1-19 | |
| src/obs/raster-worker.cpp | 122 | 1-122 | |
| src/obs/raster-worker.hpp | 57 | 1-57 | |
| src/obs/audio-tap.cpp | 344 | 1-344 | |
| src/obs/audio-tap.hpp | 71 | 1-71 | |
| src/obs/gpu-compositor.cpp | 319 | 1-319 | |
| src/obs/gpu-compositor.hpp | 60 | 1-60 | |
| src/obs/media-service.cpp | 71 | 1-71 | |
| src/obs/media-service.hpp | 29 | 1-29 | |
| src/obs/settings.cpp | 866 | 1-866 | read as 1-450, 450-866 |
| src/obs/settings.hpp | 46 | 1-46 | |
| src/media/smtc_provider.cpp | 481 | 1-481 | TNK-2 |
| src/media/motion_resolver.cpp | 205 | 1-205 | |
| src/media/motion_resolver.hpp | 111 | 1-111 | |
| src/media/cache_budget.cpp | 296 | 1-296 | |
| src/media/cache_budget.hpp | 93 | 1-93 | |
| src/media/net_policy.cpp | 221 | 1-221 | |
| src/media/net_policy.hpp | 96 | 1-96 | |
| src/media/catalog_match.cpp | 134 | 1-134 | |
| src/media/catalog_match.hpp | 50 | 1-50 | |
| src/media/provider.cpp | 28 | 1-28 | |
| src/media/provider.hpp | 67 | 1-67 | |
| src/media/scripted_provider.cpp | 131 | 1-131 | |
| src/media/demo_provider.cpp | 33 | 1-33 | |
| src/media/wic_decode.cpp | 95 | 1-95 | |
| src/media/wic_decode.hpp | 16 | 1-16 | |
| src/media/image_bounds.hpp | 49 | 1-49 | |
| src/text/text_dwrite.cpp | 439 | 1-439 | DirectWrite backend |
| src/text/text_pango.cpp | 199 | 1-199 | Linux only (tests/renders) |
| src/core/activity.hpp | 75 | 1-75 | |
| src/core/animation.hpp | 89 | 1-89 | |
| src/core/color.cpp | 330 | 1-330 | |
| src/core/color.hpp | 65 | 1-65 | |
| src/core/compositor_cpu.cpp | 334 | 1-334 | CPU reference path |
| src/core/compositor_cpu.hpp | 21 | 1-21 | |
| src/core/demo.cpp | 165 | 1-165 | |
| src/core/demo.hpp | 18 | 1-18 | |
| src/core/geometry.hpp | 61 | 1-61 | |
| src/core/image.cpp | 513 | 1-513 | |
| src/core/image.hpp | 129 | 1-129 | |
| src/core/layout.cpp | 444 | 1-444 | |
| src/core/layout.hpp | 123 | 1-123 | |
| src/core/layout_collection.cpp | 850 | 1-850 | read as 1-430, 430-850 |
| src/core/layout_internal.hpp | 28 | 1-28 | |
| src/core/media.cpp | 238 | 1-238 | |
| src/core/media.hpp | 93 | 1-93 | |
| src/core/motion.cpp | 425 | 1-425 | |
| src/core/motion.hpp | 99 | 1-99 | |
| src/core/pixel_art.cpp | 110 | 1-110 | |
| src/core/pixel_art.hpp | 61 | 1-61 | |
| src/core/pixel_font.cpp | 132 | 1-132 | |
| src/core/pixel_font.hpp | 35 | 1-35 | |
| src/core/raster.cpp | 734 | 1-734 | |
| src/core/raster.hpp | 107 | 1-107 | |
| src/core/raster_collection.cpp | 757 | 1-757 | |
| src/core/raster_collection.hpp | 31 | 1-31 | |
| src/core/scene.cpp | 802 | 1-802 | |
| src/core/scene.hpp | 233 | 1-233 | |
| src/core/scene_arcade.cpp | 180 | 1-180 | |
| src/core/scene_collection.cpp | 452 | 1-452 | |
| src/core/scene_internal.hpp | 9 | 1-9 | |
| src/core/shapes.cpp | 217 | 1-217 | |
| src/core/shapes.hpp | 69 | 1-69 | |
| src/core/spectrum.cpp | 227 | 1-227 | lock-free audio ring |
| src/core/spectrum.hpp | 113 | 1-113 | |
| src/core/style.cpp | 569 | 1-569 | |
| src/core/style.hpp | 201 | 1-201 | |
| src/core/text.hpp | 67 | 1-67 | |
| src/core/text_limits.hpp | 129 | 1-129 | |
| src/core/turntable.cpp | 674 | 1-674 | |
| src/core/turntable.hpp | 60 | 1-60 | |
| data/locale/en-US.ini | n/a | grep only | context for TNK-3 (not in scope) |

#### Kerlo

| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| src/Kerlo.Core/Calculations.cs | 144 | 1-144 | |
| src/Kerlo.Core/Models.cs | 38 | 1-38 | |
| src/Kerlo/App.xaml.cs | 17 | 1-17 | |
| src/Kerlo/Controls/TrendGraph.cs | 48 | 1-48 | |
| src/Kerlo/GlobalUsings.cs | 5 | 1-5 | |
| src/Kerlo/MainWindow.xaml.cs | 459 | 1-459 | TNK-4 |
| src/Kerlo/Services/SettingsStore.cs | 39 | 1-39 | |
| src/Kerlo/Services/StartupReader.cs | 39 | 1-39 | |
| src/Kerlo/Services/WindowsSampler.cs | 333 | 1-333 | TNK-5, TNK-6 |
| tests/Kerlo.SelfTests/Program.cs | 55 | 1-55 | |
| tests/Kerlo.WindowsChecks/Program.cs | 60 | 1-60 | |
| src/Kerlo/App.xaml, Kerlo.csproj | n/a | full (context) | ShutdownMode default, AnyCPU, net10.0-windows |
| src/Kerlo/MainWindow.xaml, app.manifest | n/a | grep only | event wiring, asInvoker |

## TWI (Twitch client: auth, HTTP, Helix API, EventSub WebSocket, broker, scopes, self-test)
Reviewer: TWI subagent, Repository and commit: spindle-studio 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

All files read with `git show 47209a9:<path>`; Stage 4 changes read with `git diff 803e44e 47209a9 -- app/src/twitch`.
Helper semantics checked outside the bundle (read only the relevant functions): `secrets::wipe` (app/src/core/SecretStore.cpp:36-48, .hpp:31-35) and `log::registerSecret` / `g_secrets` (app/src/core/Log.cpp:93, 509-521).

### Manifest
| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| app/src/twitch/EventSubClient.cpp | 932 | 1-932 | Stage 4: paced subscriptions, rate-limit requeue |
| app/src/twitch/EventSubClient.hpp | 175 | 1-175 | |
| app/src/twitch/TwitchApi.cpp | 393 | 1-393 | Stage 4: guard(), 429 split, cursor |
| app/src/twitch/TwitchApi.hpp | 127 | 1-127 | |
| app/src/twitch/TwitchAuth.cpp | 883 | 1-883 | Stage 4: issuing client ID, token wiping, guard() |
| app/src/twitch/TwitchAuth.hpp | 196 | 1-196 | |
| app/src/twitch/TwitchBroker.cpp | 520 | 1-520 | |
| app/src/twitch/TwitchBroker.hpp | 175 | 1-175 | |
| app/src/twitch/TwitchEvents.hpp | 222 | 1-222 | |
| app/src/twitch/TwitchHttp.cpp | 162 | 1-162 | Stage 4: reply size cap, headers, rate-limit helpers |
| app/src/twitch/TwitchHttp.hpp | 71 | 1-71 | |
| app/src/twitch/TwitchScopes.cpp | 208 | 1-208 | |
| app/src/twitch/TwitchScopes.hpp | 52 | 1-52 | |
| app/src/twitch/TwitchSelfTest.cpp | 517 | 1-517 | Stage 4: new header/rate-limit checks |
| app/src/twitch/TwitchSelfTest.hpp | 18 | 1-18 | |
| app/src/twitch/WebSocketClient.cpp | 641 | 1-641 | Stage 4: repeated handshake headers combined |
| app/src/twitch/WebSocketClient.hpp | 178 | 1-178 | |

## UIA (ui core widgets, Alerts, Assets, Audio console, Automation, Broadcast docks)
Reviewer: subagent (UIA bundle), Repository and commit: <studio repo> 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

The working tree under app/ is identical to the commit: `git diff --stat HEAD -- app/` is empty. Paths below are relative to app/src/.

### Manifest
| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| ui/Theme.cpp | 294 | 1-294 | |
| ui/Theme.hpp | 44 | 1-44 | |
| ui/TransitionsManager.cpp | 560 | 1-560 | |
| ui/TransitionsManager.hpp | 65 | 1-65 | |
| ui/Widgets.cpp | 394 | 1-394 | ElidedLabel is the root of UIA-3 |
| ui/Widgets.hpp | 76 | 1-76 | |
| ui/alerts/AlertsPage.cpp | 1648 | 1-1648 | UIA-2, UIA-6, UIA-7 |
| ui/alerts/AlertsPage.hpp | 198 | 1-198 | |
| ui/assets/AssetGridView.cpp | 738 | 1-738 | |
| ui/assets/AssetGridView.hpp | 134 | 1-134 | |
| ui/assets/AssetsPage.cpp | 1554 | 1-1554 | UIA-5 |
| ui/assets/AssetsPage.hpp | 171 | 1-171 | |
| ui/audio/AudioConsole.cpp | 434 | 1-434 | |
| ui/audio/AudioConsole.hpp | 107 | 1-107 | |
| ui/automation/AutomationPage.cpp | 1595 | 1-1595 | UIA-1, UIA-4 |
| ui/automation/AutomationPage.hpp | 156 | 1-156 | |
| ui/automation/RuleDialog.cpp | 609 | 1-609 | |
| ui/automation/RuleDialog.hpp | 105 | 1-105 | |
| ui/automation/RuleEditing.cpp | 143 | 1-143 | |
| ui/automation/RuleEditing.hpp | 45 | 1-45 | |
| ui/automation/RuleFlow.cpp | 2308 | 1-2308 | |
| ui/automation/RuleFlow.hpp | 245 | 1-245 | |
| ui/broadcast/ActivityDock.cpp | 135 | 1-135 | |
| ui/broadcast/ActivityDock.hpp | 48 | 1-48 | |
| ui/broadcast/NowPlayingDock.cpp | 285 | 1-285 | UIA-3 |
| ui/broadcast/NowPlayingDock.hpp | 62 | 1-62 | |
| **Total** | **12153** | **12153** | |

I also read these files outside the bundle, but only to trace the findings above. They are not claimed as reviewed:
- alerts/AlertEngine.cpp 422-447, 540-600, 676-701, plus the emit sites
- alerts/AlertEngine.hpp
- automation/AutomationEngine.cpp 308-334, 699-740, 870-887
- automation/Rewards.cpp 366-372, 632-640
- twitch/EventSubClient.cpp 38-48
- music/NowPlayingService.cpp 120-175
- assets/AssetLibrary.hpp
- assets/AssetLibrary.cpp 1502-1547
- ui/AudioPage.cpp 575-640
- ui/twitch/ActivityPage.cpp 125-180
- ui/MainWindow.cpp 130-171

## UIB

Reviewer: subagent UIB (Claude Opus 5.5), Repository and commit: <studio repo> 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

### Manifest

| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| app/src/ui/chat/ChatPage.hpp | 86 | 1-86 | |
| app/src/ui/chat/ChatPage.cpp | 635 | 1-635 | |
| app/src/ui/chat/ChatView.hpp | 226 | 1-226 | |
| app/src/ui/chat/ChatView.cpp | 1040 | 1-1040 | |
| app/src/ui/chat/OverlayPanel.hpp | 120 | 1-120 | |
| app/src/ui/chat/OverlayPanel.cpp | 713 | 1-713 | |
| app/src/ui/insights/InsightsPage.hpp | 128 | 1-128 | |
| app/src/ui/insights/InsightsPage.cpp | 1208 | 1-1208 | |
| app/src/ui/music/MusicPage.hpp | 166 | 1-166 | |
| app/src/ui/music/MusicPage.cpp | 1308 | 1-1308 | |
| app/src/ui/music/TonearmPanel.hpp | 180 | 1-180 | |
| app/src/ui/music/TonearmPanel.cpp | 1041 | 1-1041 | |
| app/src/ui/twitch/ActivityFormat.hpp | 27 | 1-27 | |
| app/src/ui/twitch/ActivityPage.hpp | 121 | 1-121 | |
| app/src/ui/twitch/ActivityPage.cpp | 1283 | 1-1283 | |
| app/src/ui/twitch/TwitchAccountPanel.hpp | 122 | 1-122 | |
| app/src/ui/twitch/TwitchAccountPanel.cpp | 760 | 1-760 | |
| app/src/ui/SceneStage.hpp | 89 | 1-89 | |
| app/src/ui/SceneStage.cpp | 587 | 1-587 | |
| app/src/ui/RelinkDialog.hpp | 96 | 1-96 | |
| app/src/ui/RelinkDialog.cpp | 533 | 1-533 | |
| Total in scope | 10469 | all | |

Consulted (partial, outside the bundle, to trace calls): chat/ChatModel.hpp (1-142), chat/ChatModel.cpp (1-319), twitch/TwitchBroker.cpp (371-521), overlay/LiquidGlassOverlay.hpp (100-180), engine/BroadcastEngine.hpp (53-77, 195-300), engine/ObsPropertiesDialog.hpp/.cpp (110-122), engine/ObsEngineFilters.cpp (97-104), engine/ObsEngine.cpp (2495-2545), ui/Widgets.hpp (all), ui/Widgets.cpp (76-207, 272-299), ui/MainWindow.cpp (165-215), ui/ScenesPage.cpp (100-140, 400-411), music/NowPlayingService.cpp (130-160), music/GsmtcReader.cpp (87-94, 611-614), music/SpindleQueue.hpp (49-109), app/HealthMonitor.cpp (242-264), automation/AutomationEngine.cpp (44).

## UIC

Reviewer: subagent (bundle UIC), Repository and commit: <studio repo> 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

The working tree differs from the commit only in CHANGES.md and docs/*, so every app/ file below is as committed.

### Manifest

| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| app/src/ui/MainWindow.cpp | 492 | 1-492 | Quit flow, shortcuts, runHotkey |
| app/src/ui/MainWindow.hpp | 125 | 1-125 | |
| app/src/ui/BroadcastPage.cpp | 1082 | 1-1082 (1-400, 400-749, 749-1082) | Studio Mode, tally, fit logic |
| app/src/ui/BroadcastPage.hpp | 172 | 1-172 | |
| app/src/ui/SettingsPage.cpp | 1733 | 1-1733 (1-330, 330-659, 660-959, 959-1258, 1258-1733) | Pending and restart states, stream key, hotkey editor |
| app/src/ui/SettingsPage.hpp | 197 | 1-197 | |
| app/src/ui/ScenesPage.cpp | 567 | 1-567 | |
| app/src/ui/ScenesPage.hpp | 85 | 1-85 | |
| app/src/ui/ScenesPanel.cpp | 246 | 1-246 | |
| app/src/ui/ScenesPanel.hpp | 47 | 1-47 | |
| app/src/ui/SourcesPanel.cpp | 387 | 1-387 | |
| app/src/ui/SourcesPanel.hpp | 64 | 1-64 | |
| app/src/ui/InspectorPanel.cpp | 476 | 1-476 | |
| app/src/ui/InspectorPanel.hpp | 83 | 1-83 | |
| app/src/ui/AudioPage.cpp | 830 | 1-830 (1-420, 420-830) | |
| app/src/ui/AudioPage.hpp | 126 | 1-126 | |
| app/src/ui/PerformanceStrip.cpp | 221 | 1-221 | |
| app/src/ui/PerformanceStrip.hpp | 62 | 1-62 | |
| app/src/ui/OutputBar.cpp | 405 | 1-405 | |
| app/src/ui/OutputBar.hpp | 72 | 1-72 | |
| app/src/ui/MixerPanel.cpp | 371 | 1-371 | |
| app/src/ui/MixerPanel.hpp | 96 | 1-96 | |
| app/src/ui/FilterChain.cpp | 292 | 1-292 | |
| app/src/ui/FilterChain.hpp | 60 | 1-60 | |
| app/src/ui/GoLiveDialog.cpp | 176 | 1-176 | |
| app/src/ui/GoLiveDialog.hpp | 25 | 1-25 | |
| app/src/ui/MigrationDialog.cpp | 261 | 1-261 | |
| app/src/ui/MigrationDialog.hpp | 48 | 1-48 | |
| app/src/ui/OnboardingDialog.cpp | 134 | 1-134 | |
| app/src/ui/OnboardingDialog.hpp | 40 | 1-40 | |
| app/src/ui/Sidebar.cpp | 162 | 1-162 | |
| app/src/ui/Sidebar.hpp | 56 | 1-56 | |
| app/src/ui/Icons.cpp | 205 | 1-205 | |
| app/src/ui/Icons.hpp | 19 | 1-19 | |
| app/src/core/GlobalHotkeys.cpp | 327 | 1-327 | |
| app/src/core/GlobalHotkeys.hpp | 96 | 1-96 | |

Supporting excerpts, consulted only to trace findings and not part of the bundle:
- BroadcastEngine.hpp 280-420 (Studio Mode API).
- ObsAlertStage.cpp 626-630 (sourceOnProgram).
- ObsEngineFilters.cpp 155-260 and 309-329 (filters, filterTypes).
- ObsEngine.cpp 703-707 (outputsActive), 1041-1050, 2662, 2715-2722 (setMixers and the audio state signal).
- ObsEngineStream.cpp 396-436 (stopStreaming, cancelStreaming).
- Studio.cpp 106-109 (collectionPath) and the start/stop pass-throughs.
- ObsImport.cpp 169-177 and 433-473 (collection name, importCollection name check).
- Theme.cpp 101-103 and 170-175.
- upstream/obs-studio: plugins/obs-filters/invert-audio-polarity.c 40-48 and libobs/obs-source.c 1055-1059.
- docs/evidence/stage2/s2-run1-results.json 158-167.
