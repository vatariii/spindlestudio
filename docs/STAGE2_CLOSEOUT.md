# Stage 2 closeout: final refinement

This is the closeout of **Stage 2: Complete Broadcasting Studio** after the final refinement pass.
It stops at the Stage 2 review. Stage 3 has not been started.

**Build.** Spindle Studio 0.2.0, engine contract 1.6, libobs 33.0.3 (unmodified, `f2aa9ce`),
RelWithDebInfo, Direct3D 11. Incremental builds only; no pristine rebuild in this pass.
**Machine.** Intel i9-14900F, NVIDIA RTX 4070 Ti SUPER, 32 GB, two 2560×1440 displays, Windows 11
build 26300, other applications running. **Date.** 2026-12-15.

**What was run in this pass.** Focused steps of `scripts/run-qa-stage2.ps1` at 150 % display
scaling (`-Scale 1.5`): `workspace`, `meters`, `tonearm`, `spindle-control`, `pages`,
`overload`, `twitch-auth`, `twitch`, `stream-record`, `record`. Evidence from the earlier full
Stage 2 runs ([TEST_REPORT.md](TEST_REPORT.md)) was kept, not rerun. Results of this pass:
[evidence/stage2-final/](evidence/stage2-final/); screenshots:
[screenshots/stage2-final/](screenshots/stage2-final/).

Nothing in this pass was sent to Twitch, Apple Music, Spindle's queue or any other service. No
chat reply was sent, no song was requested or skipped, nothing was imported from the owner's OBS
Studio, and no public broadcast was started.

## Closeout matrix

Statuses: **PASS** (exercised here, with evidence) · **IMPLEMENTED BUT UNVERIFIED** (built and
reviewed, not exercised end to end) · **BLOCKED** (needs the owner, or another project's change) ·
**DEFERRED** (moved to a later stage) · **FAIL**.

| # | Gate | Status | Evidence | Root cause / fallback (if not PASS) | Owner action | Blocks approval |
| --- | --- | --- | --- | --- | --- | --- |
| R01 | Build, safety, idle, OBS hashes | **PASS** | Incremental builds clean. SHA-256 of every file in the OBS Studio install (2,347), `%APPDATA%\obs-studio` (3,956) and `%ProgramData%\obs-studio-hook` (4): unchanged since the pre-Stage 2 baseline. HKCU Vulkan implicit-layer key: absent. Idle launch of the primary build with the normal configuration: 15 s after start, 0 listening TCP sockets, 0 UDP endpoints, 0 established connections and no child processes; over the next 10 s, 0.41 % CPU (all cores); 217 MB working set. Security review below | — | None | No |
| R02 | Broadcast workspace | **PASS** | `workspace` at 2560×1392 and compact (1922×1172) at 150 %: header with scene and state; record and live controls with text state, duration and stop (`stream-record-active`); aspect-correct preview; scenes and sources on the left; inspector column that collapses (compact); Broadcast mixer; real transition selector and duration; Now playing and Activity tabs; layout buttons | Keyboard paths and contrast were not measured | Review the workspace by hand | No |
| R03 | Audio console | **PASS** | `meters` (6 checks): stereo peak hold for 1.5 s on the louder channel, clip latch at −0.5 dBFS on either channel, latch outlasts the hold, click clears it. `workspace`: console strips with faders, gain, peak, mute, monitor, filters and routes 1–6; inspector with input peak, gain, post-fader peak and average; track matrix 1–6. Device pickers start at *Off (no capture)*. Filters: `filters` step of the full run (kept) | Throttling (20 Hz console, 30 Hz mixer, 10 Hz low impact, stopped when hidden) is by code review, not timed by a step | None | No |
| R04 | Music workspace | **PASS** | `spindle-control` screenshot `music-control` and `tonearm` screenshot `music-tonearm` with an invented now-playing fixture and invented requesters. Tonearm studio: 10 presets × 4 layouts, isolated preview, *Add to scene*, *Apply to live*. Compact Now playing dock on Broadcast. Online animated artwork asks for consent every time it is switched on and names artwork.m8tec.top and itunes.apple.com | The online lookup itself was not exercised: it would send real artist and album names | Turn the lookup on only if you want it | No |
| R05 | Request ownership (control protocol) | **PASS** | `spindle-control`, 37 checks against a fake owner on a random pipe name: the production name is probed first and never served by the fake; single-owner lease (a second client is read-only); add → in player; uncertain → read-only retry → confirmed; needs-look resolved by the streamer; duplicate idempotency key answered once; same song under a new key refused; stale revision → conflict; cancel; remove needs an acknowledgement; requests on/off; per-user limit; explicit-content block; silent owner → uncertain, same-key resend is a duplicate; dropped connection reconnects in the same epoch; owner restart with an in-flight action → uncertain, queue kept. Protocol: [SPINDLE_CONTROL_PROTOCOL.md](SPINDLE_CONTROL_PROTOCOL.md). Skip is not a control action: "Next" goes through Windows media controls and never changes Spindle's queue | — | None | No |
| R06 | Spindle delivery through the control pipe | **BLOCKED** | The released Spindle (0.8.0rc1) does not offer the pipe; the production probe finds none and the Music page falls back to the read-only queue (`spindle-control` checks this) | Needs a change in the Spindle repository. A patch proposal (files, permissions, invariants, risks) was prepared outside this repository and not applied. Fallback: read-only queue, Spindle keeps working as today | Review the proposal; if approved, authorise work in an isolated Spindle worktree | No (read-only fallback in place) |
| R07 | Tonearm native source | **PASS** | `tonearm`: 40 of 40 preset × layout looks render at their expected size and show transparency over a checkerboard (contact sheet `tonearm-matrix`, long title and Japanese sample included); 3 Arcade variants; Frequency driven by a 220 Hz fixture tone animates (frame delta 4.6); hidden lifecycle releases and recreates the audition; apply boundary: live source stays "glass" while "neon" is pending and becomes "neon" only on *Apply to live*, keeping its own settings; 20 preview frames and a 251-frame output capture with 0 dropped. [tonearm-results.json](evidence/stage2-final/tonearm-results.json) | The transparency check is lenient (any visible checker pixels); the Frequency check proves animation and the audio tap, not band accuracy. The preview frames and the output video are kept locally, not committed | None | No |
| R08 | Twitch sign-in | **IMPLEMENTED BUT UNVERIFIED** against Twitch | `twitch-auth`, 11 checks against a loopback mock: no Client ID → asks for one and contacts nothing; non-loopback test endpoints refused; device flow shows the code, polls through *authorization_pending*, and reports *connected* only after validation succeeded (checked on every *connected* event); expired access token → refreshed and revalidated; revoked access → *expired*, tokens dropped; Twitch unreachable → *error*, retried, then connected; sign-out revokes and forgets; device code expiring before approval → *expired*. The mock run uses its own credential slot. `twitch`: offline self-tests, EventSub event sequence, de-duplication, age check, `session_reconnect`, revocation | A real sign-in needs a Client ID registered by the owner. Fallback: the app works without Twitch; Activity shows marked test events | Follow [TWITCH_SETUP.md](TWITCH_SETUP.md) when you choose | No |
| R09 | Real OBS import | **BLOCKED** (owner-gated) | The import of copies with rollback passes on the synthetic fixture (full run, kept) | Not run: importing the owner's collections needs the owner's go-ahead after reviewing the discovery report | Scenes › *Review OBS setup…*, then import copies if the report looks right | No |
| R10 | Marvel Rivals game capture | **BLOCKED** (owner-gated) | Capture counters are in place: game, window and device capture in the program scene with no picture is reported as a capture finding | Not run: needs the owner to launch the game. Its anti-cheat may refuse game-capture hooks; Spindle Studio does not bypass that. Fallback: window or display capture | Launch the game, add Game capture; if it stays black, use Window capture | No |
| R11 | Recording and streaming locally | **PASS** | `stream-record` with the studio preset: recording and a local stream at the same time for 12 s. Recording: NVENC AV1, 2560×1440 at 60 fps, `yuv420p`, BT.709, limited range, Hybrid MP4, three audio tracks, 12.1 s, 715 frames, 0 dropped. Stream: NVENC H.264 1920×1080 at 60 fps to a 127.0.0.1 listener with a throwaway key, 708 frames, 0 dropped. Both checked with ffprobe. Earlier (kept): `stream-local` reconnect, `stream-vod`, `record-av1` per-track tones | A real Twitch broadcast is not part of this gate and was not started | Approve a specific test broadcast if you want one | No |
| R12 | Overload diagnostics | **PASS** (injected counters) | `overload`, 14 scenarios on the production tuning: healthy minute → nothing; warm-up hides start-up lag; render lag (critical, not *unknown*); encode lag (warning); network drops only after the stream warm-up; reconnect blip ignored, outage raised; slow disk; encoder bottleneck not blamed on the disk; disk space warning then critical; capture stall explains low fps; *unknown* only when nothing else does; hysteresis, recovery and 60 s cooldown; counter reset → no false finding; every finding has evidence and says nothing is changed automatically. Live wiring: during `stream-record` the analyzer ran on real counters and raised nothing | A real overload was not induced, so each cause's response on real hardware is not exercised; the thresholds are from the injected tests | None | No |
| R13 | Twitch Enhanced Broadcasting | **PASS** (decision record) | One rendition. Feasibility and decision: [DECISIONS.md D1](DECISIONS.md#d1-twitch-enhanced-broadcasting-one-rendition-not-offered); stated in Settings › Stream and the Go Live sheet | Enhanced Broadcasting itself is not available to independent applications; Spindle Studio does not impersonate OBS Studio | None | No |
| R14 | Settings and Assets | **PASS** | `pages`: Settings with a left navigation, fields capped at a normal width, an explanation panel per section with its applied state ("Saved…", "Applied…"); Assets and Activity in the same design system. Assets: 55 self-tests (full run, kept) | The pending, locked-while-live and restart-needed messages are implemented but not asserted by a step | Change a setting without saving to see the pending note | No |
| R15 | Roadmap and repository | **PASS** | [ROADMAP.md](ROADMAP.md) uses the stage names; creator automation, Kerlo Bot, commands, channel points, Automation Studio, interactive experiences and analytics are in Stage 3, not Stage 4. `develop` updated by a fast-forward push; `main` unchanged; no tag, release or binary. Privacy scan of the diff before the commit | — | Review and decide on approval | No |

## Owner steps that remain

1. **Review** this pass in the running app (it was left open, idle) and decide on Stage 2 approval.
2. **Spindle control patch** (R06): review the proposal and decide whether to authorise an
   isolated Spindle worktree. Nothing in Spindle has been changed.
3. **Twitch** (R08): register a public Client ID and sign in ([TWITCH_SETUP.md](TWITCH_SETUP.md)).
4. **OBS import** (R09) and **Marvel Rivals capture** (R10), when you want to run them.
5. **Target profile on your real setup**: apply the studio preset and record (1440p60, NV12 709
   limited, NVENC AV1 CQP 18 P5, Hybrid MP4; stream NVENC H.264).
6. **Optional, separately approved:** a test broadcast to Twitch, a live Apple Music request
   through Spindle, and the online animated-artwork lookup.

## Security review of the changed code

| Area | Finding |
| --- | --- |
| Spindle control client (`music/SpindleControl`) | Connects only to the per-session pipe name; before sending anything it checks that the serving process is in the same Windows session and runs under the same user SID. Messages over 64 KiB close the connection; malformed or non-object JSON is dropped; a reply that does not arrive in 5 s becomes *uncertain* and is never resent under a new key. No write path to Spindle's database. |
| Fake owner (`music/SpindleFakeOwner`) | QA only. Refuses the production pipe name; the QA run uses a random name. |
| Twitch auth (`twitch/TwitchAuth`) | Test endpoints accept only HTTPS or HTTP on loopback, and switch storage to a separate credential slot, so a mock run never reads or overwrites a real sign-in. *Connected* is set only after a successful validation. |
| QA loopback mock (`qa/QaFinal.cpp`) | Listens on 127.0.0.1 with a random port only while the `twitch-auth` step runs; fake values only. The normal app opens no listener (R01). |
| Overload analyzer | Reads counters; no engine handle; no automatic action. |
| Tonearm studio | Edits a private audition that never reaches the program until *Apply to live*. Online artwork lookup is off by default and asks every time. |
| Now playing fixture | QA only: while set, real updates are held back and transport buttons do nothing, so screenshots never show the owner's media and no control reaches the player. |
| Paths on screen | The transport and the *Recording saved* notice show the home folder as `~`. |

No credentials, stream keys, tokens, personal paths, private media or reference-package files are
in the commit (privacy scan of the staged diff and the added screenshots).
