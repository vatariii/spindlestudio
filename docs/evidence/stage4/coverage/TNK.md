# Coverage: TNK (Tonearm + Kerlo)

Reviewer: coverage subagent TNK. Repositories and commits:
- Tonearm, `<tonearm repo>`, 1940a00f95914e7bf80a7b716d30b17817bc121f
- Kerlo, `<kerlo clone>`, fbca36ac7cfe8605e81bed533d32068672309633

Date: 2026-12-16

Method: read-only. Every C/C++ file under Tonearm `src/` (82 files, 17,574 lines) and every `.cs` file in Kerlo (11 files, 1,237 lines) was read in full with Read. Only `git rev-parse`, `git ls-files`, `git show`, `git grep`, `grep`, `sed -n` and `wc` were run. Nothing was built, run or changed.

## Manifest

### Tonearm (src/)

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

### Kerlo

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

## Findings

### TNK-1 (P2, CONFIRMED): Tonearm joins the animated-artwork resolver thread on the OBS graphics thread when settings change

- Where: src/obs/tonearm-source.cpp:97-123 (update), :109; src/obs/motion-player.cpp:95-150 (teardown/configure), :107; src/obs/motion-player.cpp:252-282 (switchToHardwareDecode); src/obs/tonearm-source.cpp:344 (OBS_SOURCE_VIDEO)
- What: Tonearm registers as `OBS_SOURCE_VIDEO`. For video sources, libobs does not call `info.update` on the caller's thread. It counts a deferred update and runs it from `obs_source_video_tick`, on the graphics thread. The plugin's own comment says so (motion-player.cpp:34-37). `TonearmSource::update` and `MotionPlayer::configure` are still written and commented as if they ran on the UI thread. When the artwork mode, the local folder or the online quality changes, `configure()` calls `teardown()`, which runs `resolver.reset()`. That joins the resolver thread synchronously on the graphics thread. The thread can be in non-cancellable work that lasts up to seconds:
  - `switchToHardwareDecode` polls for up to 50 x 20 ms = 1 s without checking cancellation (motion-player.cpp:265-266).
  - `deliver()` creates the FFmpeg child source, which opens the file on the calling thread (motion-player.cpp:32-33).
  - `~AsyncRequest` waits up to `kCloseWait` (2 s) for WinHTTP's closing callback (http-client.cpp:143-151).
  - `LocalFolderSource::rescanIfStale` lists up to 20,000 directory entries and does not check `cancelled` (motion_resolver.cpp:24-43). This is slow on a network or cloud-synced folder.

  Separately, turning on "sample when idle" generates five 384 px procedural covers (blur, noise, gradients) inside `update()`, so it also runs on the graphics thread. The comment at tonearm-source.cpp:112 claims the opposite.
- Failure scenario: A streamer is live with animated artwork on, and a lookup or a >1080p hardware-decode switch is in flight (for example, just after a track change). They switch Artwork to Static, change Online motion quality, or pick a different local folder. The graphics thread blocks in `thread_.join()` until the resolver returns. Every OBS source stops rendering for that time, so the stream and recording drop frames for up to about 1-3 s.
- Evidence:
  ```
  // tonearm-source.cpp
  info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
  ...
  motion.configure(s); // UI thread: creates or tears down the animated artwork player
  // motion-player.cpp teardown()
  resolver.reset(); // joins the resolver thread (it may be opening media) outside the lock
  // motion-player.cpp:34-36
  // for video sources OBS defers updates to the graphics thread's tick
  ```
- Suggested fix: Do not join on the graphics thread. Hand the old `MotionResolver` (and the child release) to a reaper thread or `std::async` that destroys it off-thread. Alternatively, apply style changes from `update()` through an atomic or pending flag and do the teardown on a worker. Make the hardware-switch wait and the folder scan check `cancelled`. Correct the "UI thread" comments, and build the sample tracks off the graphics thread, for example on the raster worker.

### TNK-2 (P2, SUSPECTED): The SMTC provider never replaces a session whose AUMID is unchanged, so a stale or closed session can stay tracked

- Where: src/media/smtc_provider.cpp:298-326 (syncSessions), :265-275 (refresh loop reads `entry.session`)
- What: `syncSessions` keys sessions only by `SourceAppUserModelId`. `live.emplace` keeps the first session seen per AUMID. Any id already in `entries_` is skipped (`if (entries_.count(id)) continue;`) without comparing the stored `GSession` with the live one. When an app's session object is replaced but its AUMID stays the same, the stored entry keeps pointing at the old session. Its event subscriptions are dead, and the new session is never subscribed. Two cases trigger this: the app closes and reopens its SMTC registration within one coalesced event round, or two sessions share an AUMID and the first one goes away. `refreshMedia` and `refreshState` keep querying the dead session, so the overlay shows frozen metadata and state until the AUMID disappears completely.
- Failure scenario: A player restarts or re-registers its media controls (an app restart, or reconnect logic in some players) while Tonearm is running, and both changes land in the same 60 ms coalesce window or while the MTA thread is busy on a 2 s `awaitWithin`. The overlay keeps the old track "playing" until the user restarts OBS or the app exits for good. The same happens when a second session with the same AUMID survives the first. In that case the surviving session's media is never shown.
- Evidence:
  ```
  for (const auto &s : manager.GetSessions())
      live.emplace(winrt::to_string(s.SourceAppUserModelId()), s);
  ...
  for (auto &[id, session] : live) {
      if (entries_.count(id))
          continue;
  ```
- Suggested fix: For an existing id, compare `entries_[id].session` with `live[id]` (WinRT `==` compares the underlying object identity). If they differ, unsubscribe and resubscribe, and mark the id media-dirty. Decide explicitly how to handle several sessions per AUMID, for example by keying on AUMID plus session identity.
- Confidence note: The code path is certain. How often real players produce it depends on Windows and player behaviour, which I could not observe without running anything.

### TNK-3 (P2, CONFIRMED): The animated-artwork privacy note leaves out that searches go to Apple's iTunes API

- Where: data/locale/en-US.ini:123 (MotionNote); src/obs/remote-motion-source.cpp:123-125, 158-160, 205-208, 252-255
- What: The only disclosure for the opt-in online lookup says "Album metadata is sent to artwork.m8tec.top." The code also sends album titles and "artist + album" search terms to `itunes.apple.com` (`/search?term=...`, `/lookup?id=...`). It sends Apple Music album URLs, which carry catalog ids, to the third-party host, and then downloads HLS video from Apple CDNs. The feature is off by default (settings.cpp default `artwork_mode` "static"), so this is a disclosure accuracy issue, not an unconsented send.
- Failure scenario: A privacy-conscious streamer reads the note, decides that sending album metadata to one host is acceptable, and enables the feature. Their listening history (artist and album of every track played) also goes to Apple's search API, and the user's IP is exposed to Apple CDNs, which the note never mentions.
- Evidence:
  ```
  const std::string term = q.artist + " " + album;
  const std::string path = "/search?term=" + percentEncode(term) + "&entity=album&country=US&limit=25";
  const std::string jsonText = getJson("itunes.apple.com", path, cancelled, &status);
  ...
  MotionNote="... Album metadata is sent to artwork.m8tec.top. ..."
  ```
- Suggested fix: State every recipient in the note: artist and album search terms to itunes.apple.com (Apple), the Apple Music album link to artwork.m8tec.top, and video downloads from Apple CDNs (mzstatic/apple.com).

### TNK-4 (P2, CONFIRMED): Kerlo's 1,800-sample history keeps a full process list in every sample, tens of MB that nothing reads

- Where: src/Kerlo/MainWindow.xaml.cs:19, :71; src/Kerlo.Core/Models.cs:19-28; src/Kerlo/Services/WindowsSampler.cs:82-133
- What: Each `MachineSample` carries `IReadOnlyList<ProcessSample> Processes`, a new list of one record per process with a freshly allocated `ProcessName` string. `SampleHistory(1800)` keeps every sample. The history is only read for `CpuPercent`, `MemoryPercent` and `DownloadBytesPerSecond` (MainWindow.xaml.cs:115, 121-125) and for the CSV export, which writes no process data (Calculations.cs:126-143). The process lists of the 1,799 older samples are never used.
- Failure scenario: On a typical Windows 11 machine with 300-400 processes, after 1 hour at the default 2 s refresh (30 minutes at 1 s), the history holds about 540,000-720,000 process records plus their name strings. That is on the order of 50-70 MB of managed heap promoted to gen2, in an activity monitor whose stated purpose is to point out memory pressure. The steady GC churn also makes Kerlo's own footprint grow over the first hour.
- Evidence:
  ```
  private readonly SampleHistory _history = new(1800);
  ...
  _history.Add(sample);           // sample includes Processes
  OverviewCpuChart.Update(_history.Samples.Select(h => h.CpuPercent), ...);
  ```
- Suggested fix: Store a scalar-only history record (timestamp, CPU, memory, GPU, disk, network) in `SampleHistory`. Keep only the latest process list (already held in `_lastSample` and `_groups`).

### TNK-5 (P2, CONFIRMED): Kerlo's "GPU 3D" figure adds together the 3D utilization of different GPUs

- Where: src/Kerlo/Services/WindowsSampler.cs:194-196, :259-262
- What: Discovery keeps every `GPU Engine` instance whose name contains `engtype_3D`, across all adapters (`luid_...`) and physical GPUs (`phys_...`). Sampling adds all their `Utilization Percentage` values into one number and clamps it to 100. Adding per-process values is right for one engine. Adding across different adapters' engines is not a meaningful utilization.
- Failure scenario: On a hybrid-graphics laptop or a desktop with the iGPU enabled, a game puts the dGPU 3D engine at 60% while browser and desktop composition put the iGPU 3D engine at 50%. Kerlo shows "GPU 100%", and its insights and history treat the GPU as saturated even though neither GPU is.
- Evidence:
  ```
  var names = instances.Where(n => n.Contains("engtype_3D", StringComparison.OrdinalIgnoreCase)).ToArray();
  ...
  foreach (var counter in _gpuCounters) total += Math.Max(0, counter.NextValue());
  previousReading = Math.Clamp(total, 0, 100);
  ```
- Suggested fix: Group instances by `luid_..._phys_..._eng_...`, sum per engine, then report per adapter, or report the maximum engine as Task Manager does. Label which adapter the figure refers to.

### TNK-6 (P2, SUSPECTED): Kerlo reads up to 256 GPU Engine counters one by one; each read may fetch the whole category

- Where: src/Kerlo/Services/WindowsSampler.cs:209-217 (open and prime up to 256 counters every 30 s), :259-262 (one `NextValue()` per counter per tick)
- What: `System.Diagnostics.PerformanceCounter.NextValue()` on Windows gets a fresh category sample for every call. It queries `HKEY_PERFORMANCE_DATA` for the category and parses every instance, with no sharing between counters of the same category. The `GPU Engine` category has one instance per process, engine and adapter, often hundreds. With N 3D instances this costs N full category reads and parses per refresh. Every 30 s a further N are spent opening and priming the replacement set.
- Failure scenario: At the 1 s refresh setting on a busy machine (browsers, games, many GPU clients), Kerlo's own sampling thread spends a noticeable share of CPU in perflib. Sampling can take longer than the interval, so ticks are skipped (`_sampling` guard) and the display updates less often than chosen. The monitor then inflates the load it is measuring.
- Evidence:
  ```
  var counter = new PerformanceCounter("GPU Engine", "Utilization Percentage", name, true);
  _ = counter.NextValue(); // Warm up before the next tick.
  ...
  foreach (var counter in _gpuCounters) total += Math.Max(0, counter.NextValue());
  ```
- Suggested fix: Read the category once per tick with `new PerformanceCounterCategory("GPU Engine").ReadCategory()`, and compute utilization from two consecutive raw `CounterSample`s per instance (`CounterSample.Calculate`). Alternatively, use a single PDH query with a wildcard path (`\GPU Engine(*engtype_3D)\Utilization Percentage`).
- Confidence note: This rests on the documented and implemented per-call category fetch in `System.Diagnostics.PerformanceCounter`. I did not measure the actual cost, because running the program was out of scope.

## Checked and fine

Tonearm:
- WinHTTP client: async mode with refcounted callback state and a bounded close wait. TLS uses `WINHTTP_FLAG_SECURE` with no certificate-error overrides. Redirects are disabled and followed manually only after re-validation. Only status 200 is accepted. The size-cap arithmetic is overflow-safe (`read > req.cap || total > req.cap - read`). See http-client.cpp:123-151, 229-330.
- URL policy: strict https parsing (no userinfo, port 443, ASCII host), host-within-domain matching on label boundaries, redirect resolution that rejects other schemes and dot segments, and exponential backoff with jitter. See net_policy.cpp:80-147, 150-221.
- HLS cache: caps on manifest (256 KB), segment (20 MB), whole file (100 MB) and segment count (128). Only Apple https URLs are accepted. Downloads go to a building directory and are renamed into place. A per-key timed mutex with a lease is held during download. See hls-cache.cpp:37-43, 121-170, 315-433.
- Cache budget: 1 GiB LRU with leases. Eviction renames and then deletes, and is symlink-safe. Stale `-building` directories are removed only after 1 h unleased. See cache_budget.cpp:26-38, 181-258. Index files are confined to the cache root and replaced atomically with MoveFileExW. See motion-index.cpp:88-112.
- Opt-in defaults: animated artwork is off (`static`), and the Frequency audio source defaults to none. See settings.cpp:411-417. Preset import type-checks every field. See settings.cpp:590-678.
- Source lifetime: the destructor joins the raster worker before GPU teardown, then unsubscribes the audio tap and releases the media service. MotionPlayer and GpuCompositor enter graphics to free textures. Module unload shuts down audio taps, then the media service. See tonearm-source.cpp:90-95; motion-player.cpp:80-89; gpu-compositor.cpp:16-23; plugin-main.cpp.
- Audio tap: the OBS audio callback is bounded and never blocks on analysis. Detach waits for the callback mutex, and retired taps are detached on the worker. See audio-tap.cpp:51-61, 112-123, 151-192, 314-342. The AudioRing seqlock is correct: a release fence before the sample stores and an acquire fence before the `reserve_` check detect overwrites exactly when `reserved - start > capacity`. See spectrum.cpp:26-75.
- SMTC threading: a dedicated MTA thread, event handlers that capture only `weak_ptr<Signal>`, 2 s `awaitWithin` bounds, and unsubscription before teardown. See smtc_provider.cpp:104-116, 174-215, 280-288.
- DirectWrite: CoInitializeEx and CoUninitialize are balanced on the raster thread, and an isolated factory is used. Untrusted text is UTF-8-validated and capped (4,096 bytes), and bitmap size is checked against `kMaxTextRunPx` before allocation. See text_dwrite.cpp:91-117, 179-221; text_limits.hpp:27-127.
- WIC decode is bounded by `image_bounds.hpp` (wic_decode.cpp:36, 61-63; image_bounds.hpp:29-47). GPU texture cache ids come from a unique atomic counter (raster.cpp:17-21; gpu-compositor.cpp:80-107).
- Rasterizers (turntable, raster_collection, pixel_font, shapes, compositor_cpu) clamp every pixel loop to image bounds before writing, for example turntable.cpp:86-89 and raster_collection.cpp:316-327, 428-429. Scene builders never hold a `DrawOp&` across a later `push_back` (scene_collection.cpp:250-260, 406-410).

Kerlo:
- What it does: a WPF activity monitor. It shows system CPU (GetSystemTimes), memory (GlobalMemoryStatusEx), per-process CPU and working set, NIC byte rates, disk bytes/s, GPU 3D engine counters, a read-only list of HKCU and HKLM Run keys, CSV export of session history, and "End process" with confirmation.
- Nothing is sent off the machine: there is no HTTP, socket or web API use anywhere (`git grep`). The only file outputs are `%LOCALAPPDATA%\Kerlo\settings.json` (SettingsStore.cs:12-38) and a user-chosen CSV (MainWindow.xaml.cs:295-311). The registry is opened read-only (StartupReader.cs:24).
- Threads and timers: sampling runs on the thread pool through `Task.Run`, with all UI updates after `await` on the dispatcher. A `_sampling` flag prevents overlapping ticks (MainWindow.xaml.cs:63-89). `Process` objects are disposed (WindowsSampler.cs:91). Partial GPU discovery sets are disposed, and replaced sets are disposed after the last read (WindowsSampler.cs:244-249, 274-281). The tray icon is disposed on close (MainWindow.xaml.cs:59).
- Closing the window during an in-flight sample can race `Dispose()` against `Sample()` on `_gpuCounters` (MainWindow.xaml.cs:56-61). The exception is caught (RefreshAsync and the sampler catch filters), and the process then exits because the default ShutdownMode is OnLastWindowClose, so this is benign.
- System CPU math is correct: kernel time includes idle (WindowsSampler.cs:56-73). Network and CPU deltas guard against counter resets (Calculations.cs:8-18).
- End process blocks PIDs 4 and below and core service names, requires confirmation, and checks that the PID still has the same name before `Kill` (MainWindow.xaml.cs:314-341). The manifest is `asInvoker`.

## Not reviewed

- Tonearm `tests/` and `tools/` (about 7,123 lines): not read; the review budget was spent on `src/`.
- Tonearm non-C/C++ assets: `data/effects/tonearm.effect` (HLSL counterpart of the CPU reference paths), CMake and build scripts, and the locale file beyond the grep for the MotionNote text.
- Kerlo XAML (`MainWindow.xaml`, `App.xaml` styles) was only grepped or skimmed for event wiring; the docs (`*.md`) and the CI workflow were not read.
