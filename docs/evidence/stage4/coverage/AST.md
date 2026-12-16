# Coverage: AST (asset library, metadata worker, self-test; libobs alert stage, audio meter, audition, browser events)
Reviewer: AST subagent, Repository and commit: spindle-studio 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

Everything was read with `git show 47209a9:<path>`. Stage 4 changes were read with `git diff 803e44e 47209a9`: only ObsAlertStage.cpp/.hpp, ObsAudition.cpp and ObsBrowserEvents.cpp/.hpp changed in this bundle. The assets files did not change. libobs behaviour was checked against upstream/obs-studio (read only): obs_queue_task and the graphics loop order (obs.c, obs-video.c), obs_source_set_async_decoupled and obs_source_active (obs-source.c), the volmeter callback locking (obs-audio-controls.c), ffmpeg_source update/activate/deactivate/stop/restart (plugins/obs-ffmpeg/obs-ffmpeg-source.c) and mp_media reset/eof/stop (shared/media-playback/media.c).

## Manifest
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

## Findings

### AST-1 (P2, SUSPECTED): The whole asset index is serialized and fsync-written on the UI thread every ~1.5 s while probes or edits keep arriving
- Where: app/src/assets/AssetLibrary.cpp:596-604, 728-801, 803-809, 1586-1617
- What: `markDirty()` starts the 1.5 s save timer only if it is not already running ("a long probe run still saves regularly"). Every `applyProbe()` (wired from `MetadataWorker::probed` in AssetsPage.cpp:276) calls `markDirty()`. Each save runs on the UI thread and does all of this: copy every Asset pointer, sort by key, build a `QJsonObject` per asset, `toJson(Indented)` the whole document, then write it through `QSaveFile`. `QSaveFile::commit()` flushes the file to disk before the rename. The cost grows with the library size, which can reach several folders of up to 5000 files each, not with the size of the change.
- Failure scenario: The user has several large media folders (for example 15k assets, a library.json of several MB) and scrolls the Assets grid. Visible items get probed, and probe results arrive continuously. Every ~1.5 s the UI thread spends tens to hundreds of ms building and flushing the full JSON. The flush takes longer on a busy HDD or when the config dir is on a synced or slow volume, which is common while recording to the same disk. The result is repeated UI stalls that affect the preview and controls during a broadcast. Severity and confidence depend on the library size; no timing was measured (read-only review).
- Evidence:
  - `// Not restarted on every change: a long probe run still saves regularly.` `if (!m_saveTimer.isActive()) m_saveTimer.start();` (803-809)
  - `const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);` `... !file.commit()` (793-794)
- Suggested fix: Snapshot the data on the UI thread (a copy of `m_folders`/`m_assets`, or a prebuilt QJsonArray of only changed records), then serialize and write it on a worker thread, with at most one save in flight. Alternatively, lengthen the interval during probe runs (for example save after 10-30 s, or when the probe run is idle) and keep the synchronous save for the destructor only.

### AST-2 (P3, SUSPECTED): The scan thread's known-file stat loop does not check cancellation, so `stopScanThread()` can block the UI thread on slow or unreachable paths
- Where: app/src/assets/AssetLibrary.cpp:352-368 (loop), 625-629 (join), 610-612 and 641 (callers)
- What: `runScan()` checks `cancel` once before the loop over `known`. It then calls `statFile()` (`GetFileAttributesExW`) for every known file the walk did not see, and never checks `cancel` again. The standalone check (root empty) stats every standalone asset, wherever it lives. `stopScanThread()` sets the flag and then calls `join()` on the UI thread. It runs from `load()` and from `~AssetLibrary()` at exit.
- Failure scenario: Many relinked standalone files live on a NAS share that is offline. A rescan is running and the app quits, or the library is reloaded. The scan thread keeps statting each file on the dead share, and each stat can take the SMB timeout. The UI thread waits in `join()` for the whole remaining loop, so the app appears hung on exit or reload. The walk itself checks `cancel` per directory entry (246, 290), so the stat loop is the uncancellable part.
- Evidence: `for (const QString &path : known) { ... if (statFile(path, &f)) out.present.insert(key, f); }` (358-368), with no `cancel.load()` inside the loop.
- Suggested fix: Check `cancel.load()` at the top of each iteration, the same way `Walker::walk` does, and return early. Optionally skip statting for paths on roots already found unreachable in this pass.

## Checked and fine
- Alert stage program start on the graphics thread (ObsAlertStage.cpp:174-212, 489-534):
  - `obs_queue_task(OBS_TASK_GRAPHICS, ..., false)` runs after `render_displays()` and before the next `tick_sources()` (upstream obs-video.c graphics loop), which matches the header's claim.
  - The task owns its `ProgramStart` through `unique_ptr` and holds only a `shared_ptr<StartGate>` and a weak scene ref, never `this`. A start queued before the stage is destroyed is therefore harmless. The destructor calls `stop()`, which bumps the generation under the gate.
  - Lock order is the same on both sides: gate, then scene full lock. This holds in `runProgramStart` and in `stop()` (536-559), so there is no inversion. `obs_source_set_async_decoupled` (audio_buf_mutex) is called outside the scene lock.
  - The `item_visible` signals now fire on the graphics thread under the scene lock. They are forwarded with `Qt::QueuedConnection` (ObsEngine.cpp:925-934), so nothing blocks back into the UI thread.
- Atomic visibility: show (149-172) and hide (545-553) each run under one `obs_scene_atomic_update`. `Items` holds strong refs (OBSScene/OBSSceneItem) for the duration.
- The async-decoupled toggle (204-208) matches upstream: setting true resets `timing_set` and buffered audio, and setting false is a plain flag store. This confirms the F-08 first-play skew fix as designed.
- Fallback refusal: `load()` refuses a program alert below full level when `gain_filter` is unavailable, before `stop()` (398-404). `setAlertLevel()` returns `linear >= 0.999` without the filter (31-32), and its failure path clears `m_loaded` and refuses (423-429). The mixer fader is never touched for program stages. This confirms the F-08 fader-fallback fix.
- Ref counts in ObsAlertStage:
  - `obs_source_get_filter_by_name`, `obs_source_get_private_settings`, `obs_weak_source_get_source` and `obs_source_create_private` are all held in AutoRelease wrappers.
  - `obs_scene_add` keeps the scene's ref (219).
  - The private view takes one explicit `obs_source_get_ref`, which ObsAudition adopts and releases once (272-273; ObsAudition.cpp:51-52).
  - No leaks or double releases were found.
- Readiness (454-487): it waits until both sources are inactive (`activate_refs == 0`) for at least two frames, so the next tick deactivates them before showing re-activates them. On repeats of the same file, `ffmpeg_source_update` does not reopen the media. That case is still fine, because `mp_media_eof()` and `mp_media_stop()` reset the media to its first frames (upstream media.c). Load failures never lead to `play()`: callers skip on error (AlertEngine.cpp:1483-1495, AlertsPage.cpp:851-857). `AlertEngine` only counts an alert done after it has seen it playing, so a queued start that has not run yet is not mistaken for an ended clip (AlertEngine.cpp:1405-1424).
- Browser control clamp: `clampBeforeUpdate` runs before `obs_source_update` in ObsAudition.cpp:155 (also in ObsEngineFilters.cpp:91 and ObsPropertiesDialog.cpp:47, outside this bundle). `clampControlLevel` lowers only explicit user values above 1. `spindle_original_webpage_control_level` is written but never read back, so it cannot restore a raised level. `createAudition` (ObsAudition.cpp:249-273) creates the source without clamping. Its only browser caller passes Studio-built settings with level 0 (OverlayPanel.cpp:307, LiquidGlassOverlay.cpp:1184), so this is a latent gap, not a current defect.
- Audio meter across threads (ObsAudioMeter.cpp): libobs calls volmeter callbacks under `callback_mutex`, and `obs_volmeter_remove_callback` takes the same mutex. No callback can therefore run after the destructor's remove/destroy. The callback only stores relaxed atomics, and `levels()` reads them with acquire on the timestamp. The per-channel snapshot may tear, which is cosmetic only.
- ObsAudition display: the draw callback is removed (under libobs' draw-callback mutex) before the display and source are released (85-91, 118-124). `m_enabled` and `m_margin` are atomics read on the graphics thread.
- Browser events: the event name regex and the JSON object/size check run before `proc_handler_call`. `reload()` frees its properties.
- Scan thread lifetime (AssetLibrary.cpp:1045-1101, 625-637): queued results are posted to `this` and filtered by `m_scanEpoch`. Cancel and join happen before destruction. Results for a folder removed mid-scan are dropped (1107-1109). Missing/present detection uses the `checked` set, so assets added after the scan started are not falsely marked missing.
- Walker (223-337): it skips name-surrogate reparse points (symlinks and junctions), hidden/system and dot entries, and the storage dir. It enforces depth, the 5000-file limit and the 100000-entry visit limit, and reads only attributes.
- MetadataWorker threading (930-1111):
  - The queue and the in-flight set are protected by `m_mutex`. The UI-only caches are touched only in queued lambdas.
  - The destructor sets `m_stop` (which also interrupts FFmpeg I/O through the interrupt callback) and joins.
  - The disk cache is serialized by `m_diskMutex`, and eviction deletes only files matching the `<16 hex>-<digits>.jpg` pattern.
- FFmpeg use (327-733): the protocol whitelist is `file` with a fixed demuxer whitelist. Probe size and duration are capped, and there is a deadline. Packet and decode counts are bounded. Contexts, packets, frames and sws are all freed on every path. A failed `avformat_open_input` correctly nulls the context.
- AssetsSelfTest: it writes only inside its uniquely named run folder and removes only that folder when every check passes (726-728). Early returns keep fixtures for inspection, as documented.

## Not reviewed
- Nothing in the bundle was left unread.
- Code outside the bundle was read only for call-path context (listed under the manifest) and was not reviewed.
- NativeClip (referenced from ObsAudition.cpp:60) is not in this bundle and was not read.
- No runtime timing was measured for AST-1 (read-only review).
