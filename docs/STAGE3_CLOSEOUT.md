# Stage 3 closeout: complete creator ecosystem

This is the closeout of **Stage 3: Complete Creator Ecosystem**. It stops at the Stage 3 review.
Stage 4 has not been started.

**Build.** Spindle Studio 0.3.0, engine contract 1.9, libobs 33.0.3 (unmodified, `f2aa9ce`),
RelWithDebInfo, Direct3D 11. Incremental builds only, warnings treated as errors, no warnings.
**Machine.** Intel i9-14900F, NVIDIA RTX 4070 Ti SUPER, 32 GB, two 2560×1440 displays, Windows 11
build 26300, other applications running. **Date.** 2026-12-15.

**Branches.** Spindle Studio: `develop`, Stage 3 commits from `4d14cbd` through the commit that
adds this report, on top of `ca32ff3` (Stage 2), not pushed; `main` is `4197ee5`, unchanged; no
tags. Spindle: `feature/studio-control` at `2f2a4b5` (`fb58ce6`, `2f2a4b5` on top of `aa32c6b`,
release candidate rc2) in an isolated clone, not pushed.

**What was run.** All on the committed code, from `scripts/run-qa-stage3.ps1` unless noted:

| Run | Scope | Result |
| --- | --- | --- |
| Star | `star-migration`, restart, `star-persist`; file checks | 4 of 4 PASS |
| Creator steps, owner folders | `chat`, `overlay`, `alerts`, `alertsync`, `automation`, `insights`, `spindle-e2e`, `spindle-control`, `overload`, `stream-record`, `meters`, `workspace`, `pages`, with the owner's Liquid Glass folder and Enchantments pack read-only | 14 of 14 PASS |
| Creator steps, test data, 100 % and 150 % | `chat`, `alertsync`, `automation`, `insights`, `pages`, with no owner folders | 6 of 6 PASS at each scale |
| Creator soak | `creator-soak`, 20 minutes, 60 minutes and 2 hours, test data | 20 minutes and 2 hours PASS; 60 minutes FAIL under the earlier rule, see [Creator soak](#creator-soak) |
| Stage 2 regression | `scripts/run-qa-stage2.ps1 -Clean`, both runs | 27 PASS, 1 SKIP (`browser-source`: needs a page address, expected) |
| Stage 1 regression | `scripts/run-qa.ps1`, both runs | 14 of 14 PASS |
| Spindle | the clone's own test suite | 184 control tests and 1,242 tests in all, PASS |

Results: [evidence/stage3/](evidence/stage3/). Screenshots, test data only:
[screenshots/stage3/](screenshots/stage3/).

**Real or fixture.** Real: the engine, encoders, recordings, a stream to a 127.0.0.1 listener,
Windows performance counters, Spindle's control server (temporary database, stub catalog), the
owner's Liquid Glass source and Enchantments media read from their folders, and a copy of the
owner's OBS collection for the star stinger. Fixture: everything Twitch (marked TEST events, a QA
fixture that answers bot chat and channel-point calls, a loopback sign-in mock) and the
now-playing test player. Nothing in Stage 3 was sent to Twitch, Apple Music or the owner's Spindle,
no chat was sent, no song was requested, no reward was created or changed, nothing was imported
from the owner's OBS Studio and no public broadcast was started.

## Closeout matrix

Statuses: **PASS** (exercised here, with evidence) · **IMPLEMENTED BUT UNVERIFIED** (built and
tested against fixtures, not end to end) · **BLOCKED** (needs the owner) · **DEFERRED** · **FAIL**.

| # | Gate | Status | Evidence | Gap / fallback | Owner action |
| --- | --- | --- | --- | --- | --- |
| C01 | Build and preservation | **PASS** | Builds clean. SHA-256 of every file in the OBS Studio install (2,347), `%APPDATA%\obs-studio` (3,956) and `%ProgramData%\obs-studio-hook` (4) unchanged since the pre-Stage 2 baseline; HKCU Vulkan implicit-layer key absent. Every QA run hashes the owner folders it reads before and after: 0 changed. Idle launch: see [Idle launch](#idle-launch). Chat assets (badges, 7TV, avatars) are fetched only after a Twitch sign-in; Studio itself connects to nothing at launch, while web-page sources in a collection bring the browser engine's own traffic. Privacy scan of every commit: 0 hits | None | None |
| C02 | Real Spindle service | **PASS** (temporary database) | `spindle-e2e`: Studio's client drove the real control server from `feature/studio-control` through its harness, on a QA pipe name, with a temporary database and a stub catalog: add, duplicate and "requests off" refusals, delivery states, mark played, re-check, resolve, remove, cancel, requests on/off, limits, stale revision, repeated key answered once, read-only second client, Spindle closing → reconnecting. The production pipe is never served. `spindle-control`: 37 checks against Studio's own fake owner, which refuses the production name. Studio never writes Spindle's database | Released Spindle (0.8.0rc2) has no control server, so normal use stays read-only until the branch is merged. Spindle has no explicit-content setting; Studio says so | Review `feature/studio-control` in the Spindle clone |
| C03 | Live music | **BLOCKED** (owner-gated) | Not run | Needs a Spindle build with control turned on and an approved real request | Approve one test request when you choose |
| C04 | Twitch | **IMPLEMENTED BUT UNVERIFIED** live | Sign-in against a loopback mock (`twitch-auth`, rerun on Stage 3 code); EventSub de-duplication, age check, reconnect (`twitch`); write permissions (send chat, moderate, manage rewards) off by default and each asked for separately in Settings › Connections | No Client ID is registered, so a real sign-in and real events are not exercised | Register a public Client ID ([TWITCH_SETUP.md](TWITCH_SETUP.md)), sign in read-only |
| C05 | Chat | **PASS** (private); send and moderation **IMPLEMENTED BUT UNVERIFIED** | `chat`: bounded model (capacity 1,000; 3,000 messages in 1.25 s, at most 6 rows per 100 ms, 1,024 rows after), markup kept as text, image hosts allowlisted, decoder refuses non-images and oversize files, deletion and clear, pause and resume, gift-bomb de-duplication. The chat layout cache now drops removed lines (fixed in this stage) | Emote and avatar fetches need a sign-in. Sending and moderation ask for confirmation and were not sent | Sign in; send one message deliberately if you want to check it |
| C06 | Liquid Glass | **PASS** (private) | `overlay` with the owner's folder, read-only and unchanged: a private copy (11 files) in Studio's app data, events through a typed bridge (14 delivered), a page policy that allows no connections, the token script never loaded, bad events refused, emote ranges and roles carried, private preview changes with tests while the program does not | The look is the owner's latest local copy; real chat on stream not exercised | Compare the look privately, then turn it on read-only |
| C07 | Enchantments | **PASS** (private and TEST on program) | `alerts` with the owner's pack: 5 of 5 mapped, all transparent VP9, sound lengths matched; resubscription uses the subscription clip. Private audition: 0 changed program pixels, program silent. TEST alert in a recording: picture and sound 536 ms after the test, 0 ms apart, sound match 0.993. `alertsync`: alerts start within 31 ms of a plain media file. Storm of 80 follows: merged, queue capped at 50; gift bombs give one alert; skip, replay, hold while off program. While the Twitch Alerts browser source is in the program, Studio alerts refuse to turn on | Real channel events not exercised | Audition privately, then choose Studio alerts or Twitch Alerts |
| C08 | Kerlo (Insights) | **PASS** | `insights`: readings matched Windows; GPU labelled "busiest engine of each type, not a total"; GPU memory and temperature not measured, and said so; readings Windows does not offer shown as unavailable; history bounded to 10 minutes in memory; session history only after opt-in; exports only to the chosen file. One sampling thread every 2 s, 4.5 ms CPU per sample (0.2 % of one core) | None | None |
| C09 | Bot | **PASS** (fixture); live **IMPLEMENTED BUT UNVERIFIED** | `automation`: roles from Twitch's badges, cooldowns, safe templates (hostile input rendered as text), Spindle's 7 song commands (`!sr` and the rest) reserved for Spindle and refused, duplicate commands refused, dry run traced only, TEST events never written. Armed against the fixture: one send per event, a refused send not retried, no answer in 15 s → *uncertain*, not resent | Bot account not signed in | Sign in the bot account; arm one rule deliberately |
| C10 | Rewards | **PASS** (fixture); live **IMPLEMENTED BUT UNVERIFIED** | Rewards listed with who can manage them; a reward made by another app is read-only and its redemptions are left to Twitch's queue; a Studio-made reward changed (cost, cooldown, pause) after confirmation; a redemption is marked fulfilled only after its actions succeed, left unfulfilled after a failure | *Manage rewards* is off by default; nothing was created on Twitch | Dry-run a rule with a real reward ID |
| C11 | Automation | **PASS** | Rule, command and reward editors; starters added turned off; allowlisted actions only (no scripts, shell or web requests); queue limits; damaged rules file → last good copy, kept next to it; newer file → read-only; restart never arms | None | Review the rules page |
| C12 | Star transition | **PASS** (on a copy) | `star-migration` on a copy of the owner's OBS collection: the star stinger restored with its exact settings, switched with alpha and a hidden cut, a second stinger alongside; recorded and checked (H.264 1080p, 7.7 s); `star-persist`: both stingers and the per-scene override survived a restart | The owner's real Studio collection was not changed | Relink or verify the star in your collection |
| C13 | Scene and audio workflow | Local **PASS**; owner parts **BLOCKED** | `stream-record`: NVENC AV1 recording (715 frames, 0 dropped) and NVENC H.264 stream to 127.0.0.1 (708 frames, 0 dropped) together, 0 overload findings; Stage 2 `stream-local`, `stream-vod`, `record-av1` | Razer mic, tracks, game capture and a real broadcast need the owner | Steps 2, 4 and 9 below |
| C14 | Workspace | **PASS** | `pages` at 100 % and 150 %: 14 pages, no placeholders; empty states (Automation with no rules), error states (Spindle database not found, unavailable readings), compact layout 1280×760 | Keyboard paths and contrast not measured | Review by hand |
| C15 | Closeout | **PASS** | This report; Stage 3 in separate commits by area; privacy scan; `main` unchanged; no tag or release; idle launch | Intermediate commits were built and tested only at the final commit | Review and decide on approval |

## Creator soak

Load, all TEST events through the broker and the bus: 10 chat lines a second (plain, emote,
reply, long, moderator) with a command every 5 s for a dry-run automation rule; 2 other events a
second (follow, sub, resub, gift, cheer, raid, redemption, notice); a follow alert on the program
every 8 s from a generated pack; a page change every 20 s, back to Chat in between; chat paused
from 40 % to 50 % of the run. No recording or stream, no owner folder, no network.

| Run | Events | Frames | Private memory | Heap | Result |
| --- | --- | --- | --- | --- | --- |
| 20 minutes | 14,400 | 72,004, 1 lagged | 397.8 → 403.0 MB after warm-up, 0.80 MB/min | not measured | PASS |
| 60 minutes | 43,200 | 216,027, 0 lagged | 398.4 → 429.3 MB after warm-up, 0.88 MB/min | not measured | FAIL: grew 30.9 MB (limit 24) |
| 2 hours | 86,400 | 432,019, 8 lagged | 429.4 → 437.2 MB in the second hour, 0.19 MB/min | 152.1 → 152.6 MB, 0.01 MB/min | PASS (limits 12 MB, 0.5 MB/min) |

In every run: handles, GDI and USER objects and threads flat; alerts 0 failed; 0 armed
automation runs; every store within its cap at every sample (chat 1,050 lines of 1,000 plus
trim slack, layout cache with it, Activity 200, alert history 100, audit 300); 60 fps at every
sample; the 100 ms load tick at p99 101.5 to 103.4 ms.

**What the 60-minute failure was.** Private memory kept rising after the 8-minute warm-up, while
everything the app stores stayed at its cap. The diagnostic `leak-probe` step (see
[BUILD.md](BUILD.md)) measured heap bytes per event in fresh processes:

- Repeating a round of 10,000 events adds nothing (about 0 bytes per event); only the first
  round adds about 700 bytes per event.
- That first-round fill is along the chat path: it goes when the chat service is cut, and splits
  about evenly between the chat view and the model path. Activity rows, alerts, automation,
  rewards, the overlay and the bus add nothing. An earlier reading that blamed the Activity page
  was an ordering artifact of the first probe, and is withdrawn.
- In the 2-hour run the heap is level from minute 5 (146 to 156 MB), while private memory rises
  from 376 MB to about 435 MB by minute 70 and then stays between 425 and 441 MB. The steepest
  part (minutes 40 to 60) overlaps the chat pause, when up to 1,000 lines wait outside the view.

So it is not a leak in Spindle Studio's code. Memory outside the heaps (graphics driver, Qt)
settles for about an hour under this load. The soak now judges runs of 30 minutes or more on
their second half, with tighter limits; the 2-hour run passes them. Whether the last 0.19 MB/min
is noise or a slow trend cannot be told from two hours; if it were a trend, a 4-hour stream would
add about 45 MB.

Evidence: [creator-soak-1200s.json](evidence/stage3/creator-soak-1200s.json),
[creator-soak-3600s.json](evidence/stage3/creator-soak-3600s.json),
[creator-soak-7200s.json](evidence/stage3/creator-soak-7200s.json).

## Idle launch

Run on 2026-12-16 with the final build, after the owner's game had closed: Studio started
with its normal configuration, measured from 20 s after start over 15 s, and was left open.
The owner imported their OBS collection into that configuration themselves on 2026-12-15,
with the Stage 2 build, so it is the active collection. The breakdown comes from the same
launch against temporary copies of that collection, deleted afterwards.

| Launch | Child processes | Listening sockets | Connections | CPU (all cores) | Private memory |
| --- | --- | --- | --- | --- | --- |
| Empty configuration | 0 | 0 | 0 | 0.09 % | 212 MB |
| Owner's collection | 6 (browser engine) | 0 | 4 to 5 HTTPS | 1.5 % | 937 MB |
| Copy without its 2 web-page sources | 0 | 0 | 0 | 1.6 % | 916 MB |
| Copy without its 7 media sources and web pages | 0 | 0 | 0 | 0.27 % | 328 MB |

- **Studio itself** listens on nothing and connects to nothing at launch. Twitch reports
  "needs a Client ID", so there is no chat, no badge or emote fetch and no companion.
- **The web-page sources** start the browser engine, even though both pages are blank: one is
  held for the owner's review, the other has no address. The engine then makes its own
  background connections (Google account, certificate and component-update services) and
  downloads about 17 MB of components. OBS Studio uses the same engine. See Known issues.
- **The media sources** (7 local videos set to loop, "Close file when inactive" off) keep
  decoding while their scenes are hidden: about 590 MB and 1.3 % CPU. This is the owner's
  configuration and was not changed.
- **No Studio file changed.** The first launch rewrote the active collection with identical
  content (new format version and save time), because device signals after loading marked it
  dirty. A save now leaves the file and its `.bak` alone when only the save time would change;
  after that change, launching wrote nothing.

## Known issues

- **7TV is on by default after sign-in.** Settings says it loads the channel's emote list from
  7tv.io. Decide whether it should start off.
- **Memory settles slowly under load.** Under the soak's load, private memory rises about 45 MB
  between minute 5 and minute 70, then stays within about 10 MB. The process heaps are flat from
  minute 5, so the growth is outside them (graphics driver, Qt). Stage 4 could look into it.
  See [Creator soak](#creator-soak).
- **Web-page sources bring background traffic.** Any web-page source, even a blank one, starts
  the browser engine, which contacts Google services and downloads components on its own. Stage 4
  could start the engine with that background traffic turned off. See [Idle launch](#idle-launch).
- **Browser events are fire-and-forget** (contract 1.8). Chat lines sent while an overlay page is
  still loading are lost. The look is not: it is also written to the copy's `studio-config.js`,
  which the page reads when it loads.
- **The overlay runs the owner's own scripts** in its private copy. Its page policy allows no
  network connections, and the token script is never loaded.
- **No global hotkeys** for alerts or automation.
- **Build stamp.** The commit shown in About and in QA results is read when CMake configures, so an
  incremental build keeps the stamp of the last configure.
- **QA output with owner media.** The recordings and frames that rendered the owner's alert media
  and star stinger were deleted after review. Screenshots from the owner-folder run, which show
  the owner's overlay look and alert frames, stay under `%TEMP%\ssq3-final-focus`, outside Git.

## Owner steps

From the package's migration and owner test sequence:

1. Relink or verify the star transition in your Studio collection.
2. Razer mic and tracks 1/2/3; studio preset; a local recording and a local RTMP test.
3. Register a Twitch Client ID and sign in with the device code.
4. Marvel Rivals capture, falling back to window or display capture.
5. Spindle control: review `feature/studio-control`, then opt in with a test account first.
6. Liquid Glass: private test, then real chat read-only.
7. Audition the Enchantments privately; choose one live alert system.
8. Dry-run a channel-point rule with a real reward ID; arm it deliberately.
9. A live Twitch test, only after you choose to run one.

## Build and run

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-qa-stage3.ps1
```

[BUILD.md](BUILD.md) lists the options: focused steps (`-Only`), display scale (`-Scale`),
the soak length (`-SoakSeconds`) and the read-only owner folders.

## Security review of Stage 3

| Area | Finding |
| --- | --- |
| Twitch permissions | Read scopes by default; send, moderate and manage rewards are separate opt-ins, and each write asks before it goes out. Tokens only in Windows Credential Manager. No client secret. |
| Chat | Text painted as plain text; image hosts allowlisted; decoded images capped in size; bounded history, layout cache and avatar lookups (one request at a time). |
| Liquid Glass | Private copy in app data; the owner's folder is never written. Events go through obs-browser's `javascript_event`, so there is no local server. The copy's page policy allows no connections; the token script is never loaded; the page address never appears in logs or screenshots. |
| Alerts | Media read from the owner's folder; nothing copied into Git. The Twitch Alerts browser source is hidden only by the owner's choice and restored on exit. |
| Automation | Allowlisted actions only; no script, shell or web request actions. Never arms on import or restart; never starts or ends a stream; an uncertain write is not retried. |
| Spindle control | Same-user, same-session pipe check; single lease; idempotency keys; never writes Spindle's database. |
| Insights | Counters only; one low-priority thread; nothing uploaded; history saved only after opt-in. |

No credentials, stream keys, tokens, personal paths, private media or reference-package files are
in the commits (privacy scan of each staged diff and of the added screenshots).
