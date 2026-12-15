# Decision records

Short records of choices that trade one thing for another. Each one says what was decided, why,
what it costs, and what would change it.

## D1. Twitch Enhanced Broadcasting: one rendition, not offered

**Decision.** Spindle Studio sends one video rendition (NVENC H.264; the studio preset uses
6000 kbps at 1920×1080). Twitch Enhanced Broadcasting, where the broadcaster sends several renditions whose
settings Twitch chooses, is not offered. Settings › Stream and the Go Live sheet say so ("One video
quality" / "Not used — single rendition").

**Feasibility record.**

| Question | Finding |
| --- | --- |
| Does libobs 33.0.3 provide it? | Not as a feature. libobs can run several video encoders on one RTMP output (the Twitch VOD track uses the same multitrack output for audio). The Enhanced Broadcasting workflow itself (ask Twitch for a configuration, build the encoder ladder, report the system) lives in OBS Studio's own frontend (`frontend/utility/MultitrackVideoOutput.cpp` and `GoLiveAPI_*`), which Spindle Studio does not include. |
| Is the configuration service a published interface? | No. Twitch documents the feature for broadcasters, not a public API that independent applications can call. OBS Studio identifies itself to that service as OBS Studio. |
| Could Spindle Studio call it anyway? | Only by sending what OBS Studio sends, which means presenting itself as another application. That is ruled out (no impersonating another application's identity). |
| Could Spindle Studio build its own ladder? | It could encode several renditions, but Twitch decides what it accepts from a channel; without Twitch's agreement this would at best be ignored and at worst break the stream. Not done. |

**Cost.** Viewers get whatever quality options Twitch's own transcoding gives the channel. One
NVENC session is used for the stream, which leaves room for the AV1 recording.

**Would change if** Twitch publishes a way for independent broadcasting applications to use
Enhanced Broadcasting, or the owner obtains Twitch's agreement for Spindle Studio. Either needs
the owner's approval and a test broadcast the owner approves.

## D2. win-capture's compatibility list: bundled, not fetched

**Decision.** The build sets an empty `COMPAT_URL` for win-capture, so it never downloads its
game-capture compatibility list and uses the list bundled with OBS Studio 33.0.3. (Upstream
ignores `ENABLE_COMPAT_UPDATES=OFF` and fetches the list from obsproject.com on every load.)

**Why.** A launch opens no network connection (checked: 0 listening sockets, 0 UDP endpoints,
0 established connections on the idle app). The list is only advice shown to the user; it does
not make capture work or fail.

**Cost.** Notes for games released after 33.0.3 (for example "this game needs window capture")
are not shown until the bundled list is updated. Capture of those games is not affected by the
list itself.

**Maintenance strategy.**

1. When the pinned OBS Studio tag is updated, the bundled list moves with it; nothing else is
   needed.
2. Between updates, the list can be refreshed by building with a newer
   `plugins/win-capture/data/compatibility.json`, reviewed like any other data change. It is not
   fetched at run time.
3. A user-triggered "check for capture notes" action, which would ask first and fetch once, is a
   Stage 4 candidate. It is not planned for Stage 3.

## D3. Now playing: one shared reader; Tonearm reads on its own

**Decision.** The Music page and the Broadcast page's Now playing dock share one
`NowPlayingService`. Each view says when it is visible (`setWanted`), and the reader runs while at
least one view wants it, so two visible views do not poll twice.

Tonearm, when it is on air, reads Windows' media controls itself. It has no interface for sharing
its state, so while Tonearm is in a scene there are two readers. Both are event driven with a
slow safety refresh (5 s in Spindle Studio), so the duplicate cost is small; removing it needs a
Tonearm change, which is not made without the owner's approval.

## D4. Hidden panels stop polling; sources keep running

Pages and docks that poll (Audio console meters, mixer meters, Music, Now playing and Activity
docks, Assets) stop their timers when hidden and resume when shown. This only affects what the
interface reads. It never stops, hides or pauses a source, an output or a capture: a hidden Audio
page still sends audio to the stream and recording.

The performance strip keeps sampling once a second (every 2 s in low-impact mode) because overload
diagnostics need an unbroken series.

## D5. Process metrics: Spindle Studio and the processes it started

The CPU and memory figures in the performance strip cover Spindle Studio and its child processes
(browser-source helpers), and say how many processes that is ("CPU 0.6 % · 3 processes"). They do
not include OBS Studio, games, Spindle or other applications. The figures are not used to decide
anything automatically.

## D6. Overload diagnostics advise; they never act

The analyzer (`app/src/app/OverloadAnalyzer`) reads the engine's counters and names a cause:
render lag, encode lag, network drops, reconnecting, slow disk, low disk space, capture showing no
picture, or "unknown" when frames are lost and none of the counters explains it. Each finding has a
severity, the numbers behind it and a suggested fix.

It never changes quality, stops an output, closes an application or touches a source. The
mitigation text says so. See [ARCHITECTURE.md](ARCHITECTURE.md#overload-diagnostics) for the
thresholds.
