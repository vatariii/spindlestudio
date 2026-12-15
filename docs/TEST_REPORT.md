# Stage 2 test report

> **Final refinement (2026-12-15).** The closeout of this stage, with the R01–R15 gate matrix,
> the new focused QA steps (`meters`, `overload`, `twitch-auth`, `stream-record`, `tonearm`,
> `spindle-control`, `pages`) and the owner steps that remain, is in
> [STAGE2_CLOSEOUT.md](STAGE2_CLOSEOUT.md). The rows below are from the earlier full runs and are
> kept as evidence; where the refinement pass changed a row's status, the row says so.

**Build:** Spindle Studio 0.2.0 (Stage 2), engine contract 1.4, libobs 33.0.3 (commit f2aa9ce),
RelWithDebInfo, Direct3D 11. Tonearm 0.4.2 (commit 1940a00f) built with `scripts/build-tonearm.ps1`.
Final build `50583b1`. The full QA runs ran on `26dfb1b`, which differs only in win-capture's
compatibility-list URL (bug 10 below); a focused run on `50583b1` repeated the capture, media,
stream and recording steps, and the launch check and the OBS Studio hash check ran on it.
**Machine:** Intel i9-14900F, NVIDIA RTX 4070 Ti SUPER, 32 GB RAM, two 2560×1440 displays,
Windows 11 build 26300. Other applications were running throughout.
**Date:** 2026-12-13.

Everything below comes from `scripts/run-qa-stage2.ps1 -Clean` and `scripts/run-qa.ps1 -Clean
-Scales "1.25,1.5"`, unless a row says otherwise. Evidence in this repository:

- [evidence/stage2/](evidence/stage2/): results of each run (JSON and text), the ffprobe file checks,
  the Twitch, music and assets self-test logs, and a sanitised diagnostics export. The Windows
  home folder is replaced by `%USERPROFILE%` in these files.
- [screenshots/stage2/](screenshots/stage2/): screenshots of the QA runs. Captures of the Scenes
  page are left out because its header shows the full path of the collections folder, which is
  inside the Windows user folder. At 125 % the QA window sat under the mouse pointer, so those
  captures show a hover highlight on a second navigation item; only the 150 % set is included.

Nothing in this report was sent to Twitch or any other service. Every stream went to an ffmpeg
RTMP listener on 127.0.0.1 that the QA run started itself.

The Stage 1 report is kept in [TEST_REPORT_STAGE1.md](TEST_REPORT_STAGE1.md).

## Status matrix

**IMPLEMENTED + VERIFIED** = exercised by the scripted QA on the final build, with evidence.
**IMPLEMENTED, UNVERIFIED** = built and reviewed, but not exercised end to end here.
**BLOCKED** = cannot be done without something only the owner can provide or approve, or not
possible at all. **PLANNED** = Stage 3 or 4, labelled as upcoming in the app.

### Streaming

| Requirement | Status | Evidence / note |
| --- | --- | --- |
| Stream state machine; *Live* only after the output reports it started | IMPLEMENTED + VERIFIED | `stream-local`: phases validating → connecting → live → reconnecting → live → stopping → idle. `stream-fail`: bad address and missing key refused; a closed port fails visibly and never shows Live |
| Reconnect after a dropped connection | IMPLEMENTED + VERIFIED | `stream-local` kills the listener mid-stream: reconnecting, then live again on a new listener, then a clean end. Both captures checked with ffprobe (H.264 1280×720) |
| Go Live confirmation; key hidden; nothing starts on its own | IMPLEMENTED + VERIFIED | `golive-sheet`: offered only with a stored key; the key never appears; states the broadcast is public; "Not now" is the default button. The step cancels the sheet and the stream stays idle. No step or launch path starts a stream without the sheet, except the QA's own local-listener steps |
| Local RTMP test | IMPLEMENTED + VERIFIED | The sheet says "Start a local test stream?" for a 127.0.0.1 server; `stream-local` streams there |
| NVENC H.264 for streaming | IMPLEMENTED + VERIFIED | `stream-local`: encoder NVIDIA NVENC H.264, 2604 kbps at 1280×720 |
| Twitch VOD track (track 2) | IMPLEMENTED + VERIFIED locally | `stream-vod` sends the Twitch service configuration with the VOD track to a local listener; ffprobe sees two audio streams in the capture. How Twitch itself uses the track can only be checked with an approved broadcast |
| A real stream to Twitch | BLOCKED | Needs the owner's approval of that particular broadcast. Not attempted |
| Twitch Enhanced Broadcasting | Not offered (decision record) | Its workflow is part of OBS Studio's own frontend, and Twitch has not published a way for independent applications to use it; Spindle Studio sends one rendition and does not present itself as another application. Disclosed as "Not used — single rendition" in the Go Live sheet (`golive-sheet` checks this) and in Settings › Stream. Record: [DECISIONS.md D1](DECISIONS.md#d1-twitch-enhanced-broadcasting-one-rendition-not-offered) |

### Sources and transitions

| Requirement | Status | Evidence / note |
| --- | --- | --- |
| Browser source (obs-browser), local file, page control held at read-only | IMPLEMENTED + VERIFIED | `browser-source` with a local HTML fixture (not in the repository): rendered, 5 CEF helper processes, control level 1. Its screenshot is not published |
| Media: looping MP4 and alpha WebM | IMPLEMENTED + VERIFIED | `media`: both play in one scene (generated test media) |
| Transitions including stinger | IMPLEMENTED + VERIFIED | `transitions`: cut, fade, swipe, slide, fade to colour, luma wipe and stinger each switched scenes |
| Moving test pattern (makes repeated frames visible) | IMPLEMENTED + VERIFIED | `test-pattern`: 4.21 % of sampled preview pixels changed in 0.7 s |
| Plugin allowlist; no untrusted DLLs | IMPLEMENTED + VERIFIED | Engine log of every run: only allow-listed modules load; Tonearm only from `spindle-plugins` by name |

### Twitch

| Requirement | Status | Evidence / note |
| --- | --- | --- |
| Device-code sign-in, public Client ID, no client secret | IMPLEMENTED, UNVERIFIED against Twitch | Refinement pass: `twitch-auth` runs the sign-in state machine against a loopback mock (expired and revoked tokens, unreachable Twitch, expired device code, *connected* only after validation). Self-tested offline (34 passed, 0 failed): only the six read scopes are requested, never a write, edit, manage or bot scope; form bodies are encoded; credentials go only over HTTPS; tokens, device codes and refresh tokens are redacted. A real sign-in needs a Client ID registered by the owner |
| Tokens only in the Credential Manager | IMPLEMENTED + VERIFIED | `secrets`: write, read and delete in an isolated namespace, value never in settings or log. `twitch`: no token fields in settings |
| EventSub: de-duplication, bounded queue, age check | IMPLEMENTED + VERIFIED offline | `twitch`: the same notification twice is accepted once; an hour-old message is rejected; the queue drains. Self-tests: the queue keeps the newest 500 and counts drops; revocation; `session_reconnect`; subscriptions only for granted scopes; RFC 6455 framing, fragmentation, size limits, UTF-8 and close codes |
| EventSub reconnect backoff (1–60 s, jitter) and a live session | IMPLEMENTED, UNVERIFIED | Not exercised offline. A live session is BLOCKED on sign-in |
| Activity page | IMPLEMENTED + VERIFIED | `twitch`: follow, sub, cheer, raid, chat and redemption test events, each marked as a test, 7 rows added |
| No unauthenticated IPC | IMPLEMENTED + VERIFIED | The broker runs inside the app; no listening socket. Checked on the launched app with `Get-NetTCPConnection` (see *Launch check*) |
| Changing channel settings, rewards or chat | Not done (by design) | Stage 2 reads only. Nothing was changed on any Twitch account |

### Workspace

| Requirement | Status | Evidence / note |
| --- | --- | --- |
| Broadcast control centre with a transport bar | IMPLEMENTED + VERIFIED | Screenshots of idle, live, reconnecting and ended states (local listener) |
| Grouped Settings | IMPLEMENTED + VERIFIED | General, Stream, Output, Audio, Video, Transitions, Hotkeys, Connections, Advanced, About. `settings` step refuses invalid input and restores a video reset |
| Music and Assets as full workspaces | IMPLEMENTED + VERIFIED | `music` and `assets` steps |
| Chat, Alerts, Automation and Insights labelled as upcoming | IMPLEMENTED + VERIFIED | Sidebar "Upcoming stages"; pages show no fake data |
| 1080p and 1440p layouts | IMPLEMENTED + VERIFIED | Default window (1600×940) in every run; `maximized` captures six pages at 2560x1369 on a 2560×1440 display |
| 100, 125 and 150 % scaling | IMPLEMENTED + VERIFIED | `run-qa.ps1` `dpi-125` and `dpi-150` screenshot runs (dpi-125 2/2, dpi-150 2/2) |
| Accessibility (contrast, screen-reader names, keyboard paths) | IMPLEMENTED, UNVERIFIED | Names are set on controls; contrast and keyboard paths not measured |

### Audio

| Requirement | Status | Evidence / note |
| --- | --- | --- |
| dBFS meters with peak hold and clip latch | IMPLEMENTED + VERIFIED | `audio`: meter reads -20.0 dBFS for the −20 dBFS test tone. Refinement pass: `meters` asserts the 1.5 s stereo peak hold, the clip latch at −0.5 dBFS and its reset |
| Filters: RNNoise, gate/expander, EQ, compressor, limiter, gain | IMPLEMENTED + VERIFIED | `filters`: each added, reordered, bypassed and removed |
| Six tracks; 1 live, 2 Twitch VOD, 3 recording | IMPLEMENTED + VERIFIED | `record-av1`: three audio tracks, each carrying its own tone (see *Recording evidence*) |
| Mute, volume, monitoring, routing | IMPLEMENTED + VERIFIED | `audio` |

### Recording

| Requirement | Status | Evidence / note |
| --- | --- | --- |
| 1440p60 NV12 Rec. 709 limited, NVENC AV1 CQP 18, Hybrid MP4, P5, quarter-res multipass, look-ahead off, AQ on | IMPLEMENTED + VERIFIED | `record-av1` plus ffprobe (see *Recording evidence*); encoder settings from the libobs log |
| Per-track test tones | IMPLEMENTED + VERIFIED | 440 Hz on track 1, 1 kHz on track 2, 2.5 kHz on track 3; each track's strongest band matches |
| Recording errors are visible; the next recording works | IMPLEMENTED + VERIFIED | `error-path` |

### Migration

| Requirement | Status | Evidence / note |
| --- | --- | --- |
| Round trip A→B→A with nested scenes, groups, unknown items and filters, fake secrets | IMPLEMENTED + VERIFIED | `migration`: identical after A→B→A; nested scene, group and an unknown filter inside a group kept; rollback works |
| Redaction of secrets | IMPLEMENTED + VERIFIED | `migration`: the fixture's fake secret never reaches the log. `redaction`: log and diagnostics export scrubbed |
| Imported URLs never opened automatically | IMPLEMENTED + VERIFIED | `migration`: the fixture's remote page is held (blank, host `example.invalid` shown) until allowed; allowing restores it |
| Import of the owner's real OBS collections | BLOCKED | Waiting for the owner to review the discovery report. Not run |

### Music

| Requirement | Status | Evidence / note |
| --- | --- | --- |
| Now playing (Windows media sessions) | IMPLEMENTED + VERIFIED | `music`: reads while the page is shown, stops when hidden. Nothing is sent to the media session |
| Spindle queue, read-only | IMPLEMENTED + VERIFIED | Self-tests on fixture databases (schema versions 0 and 2, read-only open). The real database was opened read-only |
| Tonearm as a native source | IMPLEMENTED + VERIFIED | Tonearm 0.4.2 loads from `spindle-plugins`. Refinement pass: `tonearm` renders all 40 preset × layout looks in an isolated audition, checks Arcade, Frequency, the hidden lifecycle and the apply boundary, and records an output capture |
| No chat replies, skips or queue changes during QA | Verified by design | No QA step presses a transport control or writes to Spindle; the Tonearm checkout was unchanged after its build |

Music self-tests: 61 passed, 0 failed. The music screenshot shows the owner's real track and request
queue, so it is kept out of the repository.

### Assets and diagnostics

| Requirement | Status | Evidence / note |
| --- | --- | --- |
| Assets workspace | IMPLEMENTED + VERIFIED | `assets`: 55 self-tests on generated media (indexing, kinds, FFmpeg probes, thumbnails and caches, tags and search, save and reload, damaged index backup, relink of a moved file and folder, and a final SHA-256 check that no media file changed). A generated folder is indexed into the QA configuration's own library |
| Diagnostics export | IMPLEMENTED + VERIFIED | `redaction`: secrets, the user folder and URL paths are removed from the export ([sample](evidence/stage2/diagnostics-export.txt)) |

### Safety of the owner's setup

| Check | Status | Evidence / note |
| --- | --- | --- |
| OBS Studio installation, `%APPDATA%\obs-studio`, `%ProgramData%\obs-studio-hook`, Vulkan layer registration | VERIFIED unchanged | SHA-256 of every file (2,347 install files, 3,956 configuration files, 4 hook files) and the registry keys, taken before Stage 2 and compared after QA: identical, no files added |
| No stream key, token, personal path or reference material in Git | VERIFIED | Scan of every commit's diff and of the evidence files before each commit |
| Sibling projects unchanged | VERIFIED | `build-tonearm.ps1` checks the Tonearm checkout's status and HEAD before and after; Spindle's database is opened read-only |
| No network listener or connection at launch | VERIFIED | Launch check on `50583b1`: no listening TCP socket, no UDP endpoint, no established connection (see [Launch check](#launch-check)) |

### Upcoming (PLANNED)

| Item | Stage |
| --- | --- |
| Chat in the workspace, on-stream chat, moderation | 3 |
| Alerts with a bounded queue, replay and skip | 3 |
| Music ducking from meters; Tonearm settings in the Music page | 3 |
| Native overlay renderer; hotkey editing | 3 |
| Automation Studio and Kerlo Bot rules with dry run and audit log | 3 |
| Insights (local history, no telemetry upload) | 3 |
| Plugin API for third-party extensions | 3 |

## Recording evidence (final run)

| | AV1 recording (`record-av1` step, 10 s) |
| --- | --- |
| Container | MP4 (Hybrid MP4 writer) |
| Video | AV1 Main, 2560×1440, 60/1, yuv420p (from NV12), BT.709 primaries, transfer and matrix, limited range |
| Encoder (libobs log) | NVENC AV1, CQP 18, preset p5, tuning hq, multipass qres, look-ahead off, AQ on, 2 B-frames |
| Audio | 3 AAC tracks, 160 kbps each |
| Tracks | track 1: 440 Hz strongest (-21 dB in its band); track 2: 1000 Hz strongest (-21 dB in its band); track 3: 2500 Hz strongest (-21 dB in its band) |
| Duration | 10.07 s |
| Decoded video frames | 604, ffmpeg `-xerror` exit 0 |
| libobs output | 0 dropped frames; file 1.0 MB |

Full ffprobe output: [evidence/stage2/av1-recording.ffprobe.txt](evidence/stage2/av1-recording.ffprobe.txt).

## Stream evidence (final run)

| | Local listener 1 (killed mid-stream) | Local listener 2 (after reconnect) | Twitch VOD configuration |
| --- | --- | --- | --- |
| Video | h264 1280x720, 394 packets | h264 1280x720, 242 packets, 4.1 s | h264 1280x720 |
| Audio streams seen by ffmpeg | 1 | 1 | 2 (live mix and VOD track) |
| Encoder | NVIDIA NVENC H.264, 2604 kbps measured | same | NVIDIA NVENC H.264 |
| Dropped frames | 0 | | |
| Reconnect attempts | 1 | | |

State sequence observed by the `stream-local` step: validating → connecting → live → reconnecting → live → stopping → idle.

## QA runs today

| Run | Passed | Skipped |
| --- | --- | --- |
| Stage 2 `s2-run1` (full suite) | 26 / 26 | 0 |
| Stage 2 `s2-run2` (restart) | 2 / 2 | 0 |
| Stage 1 suite `run1-100` | 12 / 12 | 0 |
| Stage 1 restart | 2 / 2 | 0 |
| 125 % screens | 2 / 2 | 0 |
| 150 % screens | 2 / 2 | 0 |
| Stage 2 `s2-focus` on `50583b1`: baseline, test pattern, media, local stream, AV1 and H.264 recording | 6 / 6 | 0 |

ffprobe file checks: stream1 OK, stream2 OK, vod OK, av1 OK.

The focused run on `50583b1` repeated the results above: the stream went through validating →
connecting → live → reconnecting → live → stopping → idle at 2564 kbps with NVENC H.264, and the
AV1 recording had 0 dropped frames with the 440, 1000 and 2500 Hz tones on tracks 1, 2 and 3
([results](evidence/stage2/s2-focus-results.txt)).

Stage 2 suite time: 113 s; restart run 3 s.

### Performance

- Idle preview, 10 s: minimum 60 fps of 60, maximum render time 0.673 ms, 0 lagged frames, app CPU 0.33 % on average, memory 294–338 MB.
- Browser source: 5 CEF helper processes; the app and its helpers used 711 MB private memory together.
- Local stream at 1280×720: 2604 kbps measured against a 2500 kbps target, 0 dropped frames.
- AV1 recording at 2560×1440: 0 dropped frames.

These numbers describe this machine with other applications running. They are not a benchmark,
and no efficiency claim is made from them. The controlled recipe in the
[Stage 1 report](TEST_REPORT_STAGE1.md#performance-what-was-measured-not-claimed) still applies.

## Bugs found by QA and fixed in Stage 2

Found by looking at the QA screenshots:

1. The end-stream control's icon was drawn in the same red as its fill, so it was invisible.
2. The transport showed the full user folder in the recording path. It now shows `~\…` and
   keeps the full path in the tooltip.
3. Assets: the page header printed the full path of the library index; the empty-state text was
   clipped top and bottom; the Details panel ran past its right edge because one row of three
   buttons was wider than the panel; the *+* icon on the primary buttons was invisible on the
   lilac fill.
4. The Go Live sheet spread spare height between its heading, warning and details.

Found by the scripted QA:

5. The audio step measured a scene that had no tone source (a QA bug; the meter was right).
6. Two self-test expectations were wrong: the RFC 6455 handshake value, and the error code
   Windows returns for an absent named pipe (`ERROR_BAD_PIPE`). The code under test was right in
   both cases.
7. The first stream capture has no duration in its FLV header, because its listener is killed on
   purpose. The file check now counts video packets instead.

Found while building:

8. A local variable shadowed a Qt signal in the Twitch sign-in code (compile error), and a
   constant was used without its namespace.
9. Tonearm was first built with a newer MSVC toolset than the app. `build-tonearm.ps1` now reuses
   the main build's generator and toolset.

Found by the launch check:

10. Every launch opened an HTTPS connection to obsproject.com. OBS Studio 33.0.3's win-capture
    ignores `ENABLE_COMPAT_UPDATES=OFF` (`plugins/win-capture/plugin-main.c` starts the update
    unconditionally) and downloads its game-capture compatibility list on every load. The
    upstream code stays unmodified; `scripts/build.ps1` now configures an empty `COMPAT_URL`, so
    curl rejects the host-less URL before any DNS lookup and win-capture uses the list bundled
    in its `data` folder.

Not fixed: upstream's 32-bit helper sub-build can lose a race on a lock file during a parallel
build (`MSB3374` in `inject-helper`). Running the build again completes it. Fixing it would mean
changing upstream's build.

## Launch check

`spindle-studio.exe` from build `50583b1` was started with the owner's normal configuration and
left running for review. Nothing was streamed, recorded or imported. After 12 seconds the
process (it had started no child processes) had:

| Check | Result |
| --- | --- |
| Listening TCP sockets | 0 |
| UDP endpoints | 0 |
| Established TCP connections | 0 |

The same check on `26dfb1b` found one established connection, to obsproject.com port 443, from
win-capture's compatibility-list update (bug 10). With the fix the log shows one expected
warning instead: `[win-capture plugin] Remote update of URL "/v1/package.json" failed: URL
rejected: No host part in the URL`.

What still opens connections, and when: Twitch sign-in, EventSub and the stream-key fetch start
only after the owner signs in, which needs a registered Client ID (BLOCKED above); a stream starts
only after a confirmed Go Live; a browser source starts CEF, which loads the page it is given.

## Top risks

1. **Twitch is untested end to end.** Sign-in, EventSub and the stream-key fetch are tested only
   offline until the owner registers a Client ID and approves a test broadcast.
2. **The VOD track at Twitch is unproven.** It reaches a local listener as a second audio stream;
   whether Twitch's VODs use it needs one approved broadcast and a check of the VOD's audio.
3. **Encoder contention.** NVENC is shared with other applications; Stage 1 measured repeated
   frames under load. The refinement pass adds overload diagnostics that name the cause, tested on
   injected counters; a real overload has not been induced.
4. **In-process libobs and CEF.** A crashing plugin or browser helper can take the app down. Each
   upstream update needs the full QA again.
5. **Real collections.** Migration is tested on a synthetic fixture. A real OBS import may contain
   sources and plugins the fixture does not.
6. **GPL-2.0 obligations.** Any binary release must ship the corresponding source.

## Manual review checklist

Use a separate configuration folder for the first look, so nothing you try affects later use:
`spindle-studio.exe --config-dir "$env:TEMP\spindle-review"`. Nothing below sends anything to
Twitch.

1. **Start-up.** The app opens on Broadcast. Nothing streams or records until you ask. The
   transport shows *Not recording* and *Not streaming*.
2. **Scenes and sources.** Add, rename, reorder and delete a scene; add a colour, image, media and
   browser source (a local HTML file); move, crop and hide them in the preview.
3. **Transitions.** Settings › Transitions: pick fade, swipe or stinger, then switch scenes.
4. **Audio.** Audio page: the meters read dBFS; a loud source latches the clip marker. Open a
   source's filters and add noise suppression, gate, EQ, compressor, limiter or gain. Track
   routing shows six named tracks.
5. **Recording preset.** Settings › Output › *Apply studio preset…* (it asks first). Record 10 s,
   then open the file: 2560×1440 at 60 fps, AV1, three audio tracks.
6. **Local test stream.** In PowerShell, start a listener:
   `ffmpeg -listen 1 -i rtmp://127.0.0.1:19350/live/test -c copy "$env:TEMP\spindle-test.flv"`.
   In Settings › Stream choose *Custom*, server `rtmp://127.0.0.1:19350/live`, and set the stream
   key to `test`. Press Go Live: the sheet says *Start a local test stream?* and shows the key as
   *not shown*. Start it; *Live* appears only once the listener accepts. Close the listener to
   see *Reconnecting*.
7. **Go Live safety.** Switch Settings › Stream back to Twitch without a key: Go Live explains
   that no key is saved and opens nothing. With a key, the sheet's default button is *Not now*.
8. **Twitch (only when you decide to).** Register an application at the Twitch developer console
   as a *public* client, then paste its Client ID in Settings › Connections and sign in. The app
   asks for six read-only scopes. Activity then shows real events.
9. **Music.** The Music page shows the track playing in a Windows media app and the Spindle
   request queue. It changes nothing unless you press a transport button.
10. **Assets.** Add a folder of overlays or videos: thumbnails, tags, search, and *Add to current
    scene*.
11. **Migration.** Scenes › *Review OBS setup…* shows a read-only discovery report of your
    OBS configuration first. An import works on copies and can be rolled back; imported
    web pages stay blank until you allow each one in the Inspector. The real import is yours to
    start.
12. **Diagnostics.** Settings › Advanced › *Export diagnostics…*: the file contains no key, token,
    user folder or URL path.

**Going back to OBS Studio.** Close Spindle Studio and open OBS Studio as usual. Spindle Studio
never wrote to OBS Studio's installation, its configuration, its graphics hook or its stream keys
(checked by hash above), so there is nothing to undo. To remove Spindle Studio's own data, delete
its configuration folder and its `Vatari/Spindle Studio/*` entries in the Windows Credential
Manager.
