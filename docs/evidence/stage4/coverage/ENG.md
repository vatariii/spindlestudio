# Coverage: ENG

Reviewer: ENG coverage subagent. Repository and commit: <studio repo> 47209a91adcea308246913ada986daf6598aaf41. Date: 2026-12-16.

The working tree under app/ equals the commit; `git status` shows only CHANGES.md, docs/ARCHITECTURE.md and docs/BUILD.md modified. Nothing was built or run.

## Manifest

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

## Findings

### ENG-1 (P2, CONFIRMED): A scene switch leaves a selection outline in the preview that the rest of the UI does not show as selected

- **Where:**
  - The scene-switch paths reset only Spindle's own selection and leave libobs's per-item `selected` flag untouched:
    - app/src/engine/ObsEngine.cpp:1199 and 1205 (setCurrentScene)
    - app/src/engine/ObsStudioMode.cpp:63 (setStudioMode off)
    - app/src/engine/ObsStudioMode.cpp:92 (setPreviewScene)
    - app/src/engine/ObsStudioMode.cpp:109 (ensurePreviewSceneValid)
  - The outline is drawn from that libobs flag at app/src/engine/ObsPreview.cpp:52-68.
- **What:**
  - selectItem (ObsEngine.cpp:1721-1737) is the only place that sets or clears the libobs flag. It calls `obs_sceneitem_select` on the items of the scene being selected in.
  - The scene-switch paths set `m_selectedItem = 0` and emit `selectionChanged(uuid, 0)`, but never call `obs_sceneitem_select(item, false)` on the scene that loses the selection.
  - The libobs flag therefore stays true on that item.
  - drawSelected outlines every item with `obs_sceneitem_selected(item)`, regardless of `m_selectedItem`.
- **Failure scenario:**
  1. Click item X in scene A. The outline appears and m_selectedItem = X.
  2. Switch to scene B. m_selectedItem = 0, and X's libobs flag stays true.
  3. Switch back to scene A. The preview again draws the lilac (or peach, if locked) outline around X.
  4. The Sources list and the Inspector show no selection. The arrow keys do nothing, because nudge uses `m_engine->selectedItem()` = 0 (ObsPreview.cpp:486-490). Delete, Enter and Space act on nothing.
  5. The user sees a source that looks selected but cannot be edited until they click it again or press Escape.
  - In Studio Mode the same thing happens: pick preview scene B, then go back to A.
- **Evidence:**
  ```
  ObsEngine.cpp:1204-1207   } else { m_selectedItem = 0; emit editSceneChanged(uuid); emit selectionChanged(uuid, 0); }
  ObsStudioMode.cpp:91-95   setPreviewSource(target); m_selectedItem = 0; ... emit selectionChanged(uuid, 0);
  ObsPreview.cpp:54         if (!obs_sceneitem_selected(item) || !obs_sceneitem_visible(item)) return true;
  ```
  - libobs 33 does not save or load the flag; obs-scene.c only copies it in a duplicate at line 1847. So the stale state lasts only for the session.
- **Suggested fix:** before resetting `m_selectedItem` in these four paths, clear the flag on all items of the scene that held the selection. For example, call a helper that runs `obs_scene_enum_items(old, select(false))`, or call `selectItem(oldSceneUuid, 0)`.
  - Alternatively, have drawSelected outline only the item whose id equals `m_engine->selectedItem()`.

## Checked and fine

- **Recording state machine** (ObsEngine.cpp:2892-3056; shutdown path at 738-746):
  - A failed start releases the output.
  - The stop signal is marshalled to the main thread with `self` as the context object.
  - At shutdown the code waits up to 10 s and then force-stops.
  - The ffmpeg_muxer and mp4_output outputs finalize the file before the output becomes inactive.
- **Stream state machine** (ObsEngineStream.cpp:159-569):
  - Start, stopping, stop, reconnect and reconnect_success are all marshalled to the main thread.
  - Stale events are guarded by checking the output identity.
  - releaseStream disconnects the signals before releasing the output.
  - cancelStreaming has a queued fallback.
  - stopStreamForShutdown stops gracefully only when Live, and force-stops only when `obs_output_active` is true (that is, active or reconnecting).
  - The RTMP connect thread is joined by libobs in stop and destroy.
  - Only a brief flicker of the Live state is possible in a cancel race; not reported.
- **Signal trampolines** (ObsEngine.cpp:844-1014): they take strong references (OBSSafeRef) on the libobs thread before queuing. The queued lambdas use the engine as the context object, so they are dropped if the engine is destroyed.
- **afterGraphicsFrames and the missing-media scan** (ObsEngine.cpp:2396-2552): they check obs_initialized() before calling obs_get_video. In main.cpp, shutdown runs after app.exec() returns, so no queued scan can run once libobs has shut down.
- **win-capture hook guard** (ObsEngine.cpp:425-480):
  - It mirrors upstream game-capture-file-init.c: update_hook_file, the file version compare that ignores revis, and init_vulkan_registry.
  - It is conservative: a directory, a non-DWORD value, or no elevation means the plugin is not loaded.
  - The build sets an empty COMPAT_URL and ENABLE_SERVICE_UPDATES=OFF, so the plugin makes no network fetch.
- **Plugin allowlist:**
  - obs_add_safe_module is called before the modules load.
  - Spindle plugins load only from the spindle-plugins/64bit directory.
  - An nv-filters load failure is tolerated as intended.
  - The upstream core-module loop stops at the first missing core module file. This is only a packaging concern, not an engine defect.
- **Frame pacing** (ObsEngine.cpp:673-701): the PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION ControlMask and StateMask are used correctly.
- **Audio floor** (ObsAudioFloor.cpp:88-167, ObsEngine.cpp:709-728):
  - The raw audio callback is removed (libobs takes its mutex) before the state is freed.
  - obs_source_output_audio runs on the audio thread after the mix, so it cannot deadlock.
  - Shared fields are atomics.
  - The source is released on the main thread.
  - The audio floor starts before resetVideo and is stopped in reverse order.
- **Studio Mode** (ObsStudioMode.cpp:1-150):
  - obs_source_inc_showing and dec_showing on the preview are balanced across setPreviewSource, shutdown, clearCollection and ensurePreviewSceneValid.
  - current_scene and current_program_scene are saved the way OBS saves them.
  - forceCut is reset after use.
- **Transitions** (ObsTransitions.cpp:1-530):
  - Swaps are bracketed by swap_begin and swap_end.
  - Custom transitions are released.
  - Remote stinger paths are rejected both on load and in updateTransitionSettings.
- **Migration** (ObsImport.cpp, TransitionReconcile.cpp):
  - The OBS files are opened read-only, copied, and hashed before and after the import.
  - Rollback moves files to `.removed` rather than deleting them.
  - Remote browser-source URLs are held back.
  - The reconcile plan writes nothing until apply.
- **main() relaunch** (main.cpp, ChromiumSwitches.cpp:1-294):
  - Arguments are quoted in a form CommandLineToArgvW parses back correctly.
  - The loop-guard environment variable is set for the child and cleared afterwards, with a StillMissing outcome.
  - CreateProcessW inherits handles only with STARTF_USESTDHANDLES.
- **NativeClip** (NativeClip.cpp:1-76): the mask and region logic is correct. The display spill is already known as S4-15.
- **Other files:**
  - **ObsPropertiesDialog:** Cancel restores the original settings.
  - **TestPatternSource:** sources are registered once.
  - **ObsTranslator:** no defects found.
- **ObsEngineFilters.cpp:274:** addFilter can place a new user filter after the managed alert-gain filter. setAlertLevel reorders before every alert, and the gain is 1.0 when no alert is active, so there is no audible effect. Not reported.

## Not reviewed

- app/src/engine/EngineTypes.hpp (382 lines) was not read; it was consult-as-needed and no finding depended on it.
- All other files in the bundle were read in full.
