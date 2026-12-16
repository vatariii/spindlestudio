# Coverage: SPD (Spindle Python: spindle/ and app.py, plus the Studio control diff)
Reviewer: subagent (SPD), Repository and commit: spindle-review clone, branch review/studio-control-on-0.9.0, 4ff12cb976b6b0ed3b27405ca4108a27ae1e2e21, Date: 2026-12-16

The scope was larger than the brief's estimate: 86 files, 26,076 lines rather than about 15,000. Every file was read in full. Also read: `git diff --stat 9d66539..HEAD` (23 files, +5061/-55), the whole diff of every changed file under spindle/ plus docs/STUDIO_CONTROL.md (218 lines), and the client protocol document (`git -C spindle-studio show 47209a9:docs/SPINDLE_CONTROL_PROTOCOL.md`, 238 lines). I did not run, build or test anything. I opened no token, settings, database or service.json file and did not touch the production folder.

## Manifest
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

## Findings

### SPD-1 (P2, CONFIRMED): Studio `request.add` skips the queue, per-viewer and cooldown limits, unlike the client protocol document
- Where: spindle/control/service.py:171; spindle/queue_store.py:823-824 and 845-846; spindle/commands.py:180-187
- What: A Studio add runs as the broadcaster. For the broadcaster, `check_admission` and `add` return before any cap is checked. This skips queueMax, per-viewer, cooldown, the `RETAINED_ACTIVE_FACTOR` safety cap and the catalog search hold. The client document (SPINDLE_CONTROL_PROTOCOL.md:179) promises "Spindle's normal admission rules: ... queue and per-viewer limits". The exemption is written down only in the server's docs/STUDIO_CONTROL.md:134.
- Failure scenario: The streamer sets queueMax 25 from Studio (`limits.set`) and the queue already holds 25 requests. The 26th `request.add` from Studio returns `accepted`, although the client expects `rejected`. A looping or buggy client is held back only by the add rate limit (one every 2 s, burst 4). That is about 1,800 adds an hour, with no cap on active rows, because the "holding too many requests" guard is also skipped.
- Evidence:
  ```
  service.py:171  text = engine.handle('local', 'Streamer', f'!sr {query}', is_moderator=True, is_broadcaster=True)
  queue_store.py:823  if is_broadcaster:
  queue_store.py:824      return mine
  commands.py:180     if not is_broadcaster:   # check_admission + _search_hold only for viewers
  ```
- Suggested fix: Make the two sides agree. Either apply at least queueMax and the retained cap to control adds (a separate flag from `is_broadcaster`), or change the client document to say that Studio adds are the streamer's own and are exempt from the limits.

### SPD-2 (P2, CONFIRMED): A Spotify add that was only "accepted" is reported as `in_player` ("Confirmed in the player's Play Next"), and Spotify is not disabled
- Where: spindle/control/snapshot.py:18 (module table) and :88-89
- What: Every `queued` row maps to `in_player`, including a Spotify row in phase `accepted`. Spindle's own UI treats that phase as unproven: "accepted by Spotify" (gui/now.py:582-587, 21-34) and "not proof the song is in the queue" (gui/provider_health.py:55-56). The client document defines `in_player` as "Confirmed in the player's Play Next" (protocol doc :151) and says "Spotify stays disabled" (:200-201). In this build the server serves Spotify rows, and Settings offers Spotify to every user (gui/settings_page.py:205-206). The `provider` item field that marks them is not in the client document.
- Failure scenario: The streamer switches to Spotify and a request is acknowledged by Spotify's add endpoint (phase `accepted`). Studio shows it as "In Play Next", which per its document means confirmed in the player, and offers `markPlayed` and the remove path with `acknowledgePlayer`. The add may not have reached the queue. Spindle's own window says only "accepted".
- Evidence:
  ```
  snapshot.py:18   | queued / verified, accepted (any) | in_player | confirmed in Playing Next |
  snapshot.py:88   if status == 'queued':
  snapshot.py:89       return 'in_player', {}
  client doc:151   | `in_player` | In Play Next | Confirmed in the player's Play Next. |
  ```
- Suggested fix: Map `queued/accepted` to its own state (for example `accepted`, or `in_player` with `confirmed:false`) and document `provider` in the client document. Otherwise refuse or hide non-Apple rows while the document says Spotify is disabled.

### SPD-3 (P2, CONFIRMED on the server; the client effect follows the protocol document): one slow change blocks the whole connection, so replies miss the client's 5 s timeout
- Where: spindle/control/pipe.py:458-464 (serial handling per connection); spindle/control/server.py:292-351 and :353-358; spindle/control/service.py:171; spindle/catalog.py:257
- What: Each connection has a single reader thread, and it calls `handler.message()` synchronously. `request.add` runs the catalog search inline: `urlopen(timeout=10)`, where the timeout applies to each socket operation and DNS is not covered. A repeated idempotency key from a new connection can wait in `_first_answer` for up to DUPLICATE_WAIT = 30 s. Until that returns, nothing else from the connection is read: renew, snapshot, other reads. The client document (:98) marks a change `uncertain` when no reply arrives within 5 s. This is not F-10, which covers the client's lease and handshake timeouts.
- Failure scenario: iTunes search answers in 6 to 10 s, which is common when it is slow or throttling. Studio sends `request.add`, gets no reply in 5 s and shows "Not confirmed", although Spindle then accepts the add. A `session.renew` or snapshot read sent meanwhile also waits behind the add and misses its own 5 s timeout. That can make Studio treat the session as dropped and reconnect (how the client reacts is not traced). After a reconnect, a retry of the same key on the new connection blocks that connection for up to 30 s in `_first_answer`.
- Evidence:
  ```
  pipe.py:460-464  for message in messages: ... reply = self.handler.message(self, message); self.send(reply)
  server.py:36     DUPLICATE_WAIT = 30.0
  catalog.py:257   with urlopen(req, timeout=10) as r:
  client doc:98    `uncertain` ... No reply arrived within 5 s ...
  ```
- Suggested fix: Run changes on a worker, so session and read messages on the same connection are still answered, and reply to the change when it finishes. Alternatively, cap the add's catalog search below the client timeout, or raise and document the client's change timeout (for example 15 s for `request.add`). Keep renew independent of the reader.

### SPD-4 (P2, SUSPECTED): the foreground delivery path can activate Play Next twice (Invoke raised, then the Legacy default action runs)
- Where: spindle/native_queue.py:341-372 (called from 1220-1221)
- What: `_invoke` calls `InvokePattern.Invoke`. If that raises, it falls back to `LegacyIAccessible.DoDefaultAction` on the same element. An Invoke can raise after the provider has already queued or performed the action, for example on a UIA timeout while Apple Music's UI thread is busy. The fallback then performs the same menu action a second time.
- Failure scenario: Apple Music's UI thread stalls. `Invoke()` times out with a COMError, but the provider still runs the queued invoke later. `DoDefaultAction` on the still-live menu item runs as well. Play Next is applied twice and the song is in Up Next twice. Verification (`observed_increment`) may then fail or still succeed, and the duplicate is not reported.
- Evidence:
  ```
  native_queue.py:352-358  pattern = control.GetInvokePattern(); ... pattern.Invoke(waitTime=0); return
                           except Exception as exc: failures.append('Invoke:' + ...)
  native_queue.py:360-364  legacy = control.GetLegacyIAccessiblePattern(); ... legacy.DoDefaultAction(waitTime=0)
  ```
- Suggested fix: Use the Legacy fallback only when `GetInvokePattern()` returned None or raised before `Invoke()` was called. If `Invoke()` itself raises, stop and return uncertain.

### SPD-5 (P3, CONFIRMED): a foreground request is marked uncertain ("may already be queued") when the game-safe focus check fails before anything was invoked
- Where: spindle/native_queue.py:1220-1221, 161-187, 346, 1328-1336; spindle/auto_queue.py:585-589
- What: `_queue_action_requested = True` is set before `_invoke()`, and the first statement of `_invoke` is `_assert_focus_safe()`. With game-safe mode on, focus can leave Apple Music between finding the menu item and the check. The check then raises ForegroundProtectionError, and so do the copies inside the Invoke and Legacy branches. Nothing has been invoked, but the outer handler sees the flag and returns `Delivery(uncertain=True)`. The foreground path then settles the claim as "sent, checking only".
- Failure scenario: Game-safe mode is on and the streamer alt-tabs back to the game while the More menu is open. The request is never sent, yet it goes to "Sent / Confirming", then "Needs a look". The streamer has to resolve it by hand, and Spindle never retries it automatically. Retrying here is exactly what game-safe mode promises ("will retry when Apple Music has focus").
- Evidence:
  ```
  native_queue.py:1220  self._queue_action_requested = True
  native_queue.py:1221  self._invoke(target)          # first line of _invoke: self._assert_focus_safe()
  native_queue.py:1329-1336 uncertain_action = (... stage == 'choose Play Next or Play Last' and _queue_action_requested) -> Delivery(False, message, uncertain=True)
  ```
- Suggested fix: Call `_assert_focus_safe()` before setting the flag, and set the flag immediately before `pattern.Invoke` and `legacy.DoDefaultAction`. Let a ForegroundProtectionError raised before any call propagate as a normal deferral.

### SPD-6 (P3, SUSPECTED): the Spotify sign-in callback server ignores cancel and its deadline while a connected client sends nothing
- Where: spindle/providers/spotify/callback.py:48-50, 88, 93-98
- What: `server.timeout = 0.25` bounds only the wait for a new connection. The handler has no `timeout` attribute (StreamRequestHandler defaults to None), so once a connection is accepted, `handle_request()` blocks reading the request line with no limit. The cancel and deadline checks run only between requests.
- Failure scenario: The browser opens a speculative or preconnect socket to `127.0.0.1:<port>` and leaves it idle, or any local process connects and stays silent. `handle_request()` blocks on that socket, and "Cancel sign-in" and the 180 s timeout have no effect until the peer closes it. Meanwhile the real redirect waits in the backlog, so sign-in appears to hang.
- Evidence:
  ```
  callback.py:48   class Handler(BaseHTTPRequestHandler):   # no `timeout` attribute
  callback.py:88   server.timeout = 0.25
  callback.py:98   server.handle_request()
  ```
- Suggested fix: Set `Handler.timeout = 2` (or similar) so an idle accepted connection is dropped, and keep checking cancel and the deadline in the loop.

### SPD-7 (P3, SUSPECTED): tooltips that show catalog or media-session titles are interpreted as rich text
- Where: spindle/gui/thread.py:91 (ToolTipRole = `spoken(v)`, 57-60); spindle/gui/modes.py:89, 823; spindle/gui/now.py:197
- What: Every label carefully sets PlainText (widgets.py:101-102, now.py:171), but tooltips pass through QToolTip with Qt's AutoText detection. A title or artist from the Apple or Spotify catalog, or the Windows media-session title of a local file, that begins with markup is rendered as HTML in these tooltips. Viewer chat text does not reach them: titles come from the catalog, and `detail` comes from internal reasons (gui/data.py:318-357). The impact is therefore limited to misrendering, including local `<img>` loads.
- Failure scenario: A local library track titled `<b>x</b><img src="file:///...">` is playing. Hovering the Now title (when it is elided) or a request row shows formatted HTML instead of the literal title.
- Evidence:
  ```
  thread.py:91  if role in (Qt.ItemDataRole.AccessibleTextRole, Qt.ItemDataRole.ToolTipRole): return spoken(v)
  now.py:197    self.setToolTip(full if shown != full else '')
  ```
- Suggested fix: Escape tooltip strings with `html.escape`, or wrap them as `<p>` + escaped text so they are always treated as rich text with the content escaped.

## Checked and fine
- Pipe security: the DACL is protected and the SDDL denies network logons and grants only the user's SID (pipe.py:99-100, 629). FILE_FLAG_FIRST_PIPE_INSTANCE and PIPE_REJECT_REMOTE_CLIENTS prevent squatting and remote access (612-623). Clients are admitted by PID, session and token SID before any read (712-735, check at 291-313). There are at most 4 clients.
- Framing and input: LineFramer enforces the 64 KiB limit and drops oversized lines (protocol.py:101-121). The decoder rejects NaN, Infinity and deep nesting. Strings are cleaned and length-limited. Rate limits are token buckets per connection.
- Lease and idempotency: there is a single owner lease. Renewing someone else's lease gives `conflict`; a lapsed lease of our own is revived (server.py:268-290). The idempotency cache holds 512 entries, and claim, finish and abandon run in that order (protocol.py:211-238; server.py:314-351). The answer is stored before the snapshot refresh, so a change never runs twice.
- Writer coalescing and handle reuse (pipe.py:474-499, 547-553, 413-427, 520-544). The shutdown order is: stop accepting, cancel I/O, join (server.py:114-132, pipe.py:639-664).
- MainThreadInvoker is cancellable, has a 3 s timeout and never blocks the GUI on the pipe (qt_bridge.py:30-106). No Qt object is touched from the pipe threads outside it. Lock order has no cycle (intake_lock, then attempt_lock, then store.lock).
- Queue store: the owner's operations are compare-and-swap with `expect` (queue_store.py:622-668). Claim versus `sending` is consistent (auto_queue.py:367-386; queue_store.py:474-492). The store uses WAL with synchronous=FULL and BEGIN IMMEDIATE. The migration takes a backup and runs in a transaction (238-332). `admit_while` drops a Studio add when control stops during the search (commands.py:68-72, 202-207). The restore marker and backups are handled in restore.py.
- uia2 delivery: the guard runs before each write and the durable `add_in_flight` gate is committed before Invoke (backend.py:360-407). After the bridge's 45 s timeout, `release_unsubmitted` fails atomically once the gate has been committed, and a stale worker's gate fails on the old token (auto_queue.py:536-559; bridge.py:126-140). No request is duplicated or lost on that path. The stuck flag blocks new work (bridge.py:115-123).
- Twitch: EventSub badge and ID based permissions. The moderator-only `!sr on/off` (commands.py:157-161). The reconnect URL check, and token storage in the keyring (twitch.py:84-89, 224-258, 298-305). Chat replies are plain text.
- Spotify: PKCE, state compared with compare_digest, and the Host header checked (callback.py:60-76). Tokens live only in the keyring, and refresh is single-flight (tokens.py:113-200). The transport has an allow-list, no redirects, a 1 MB cap and trust_env False (transport.py:53-105). A write is sent at most once, with a retry only on 401 (api.py:125-184; provider.py:148-176). Switching provider and exclusive mode work (runtime.py:158-240).
- Viewer text and markup: chat text is painted with drawText or shown in PlainText labels (widgets.py:101-102; now.py:86-105; pages.py:59-79; studio.py ChatDelegate). Rich-text labels escape every value (studio.py:532, 883-884; modes.py:625, 636, 1030; now.py:255-256, 267; ui.py:689-691). Viewer text never reaches a shell, a file path or a URL. Catalog queries are URL-encoded (catalog.py:268-274; motion/remote.py:56-57).
- Animated artwork network: only HTTPS on apple.com and mzstatic.com, with no userinfo, port or control characters, and the same check on redirects (motion/hls.py:51-101, 156-163). Bodies are capped, with a deadline and a minimum rate (167-204). Cache paths are SHA-256 names, and `contains()` keeps index entries inside the cache (393-415; index.py:48-55). Stills accept numeric IDs only (stills.py:54-58). Remote lookups refuse redirects to other hosts and cap bodies (remote.py:60-100). Stale motion answers are dropped by serial number (artwork.py:391-393).
- Settings and prefs are saved atomically with a temp file and replace (settings.py:102-127; gui/prefs.py:69-73). History reads use a read-only connection with data_version (gui/data.py:460-583). The settings form keeps the user's pending edits on external sync (settings_form.py).

## Not reviewed
- Nothing in scope is unread: all 86 files under spindle/ and app.py were read in full.
- Out of scope and not reviewed: the test files and tools/studio_control_harness.py in the 9d66539..HEAD diff, experiments/, tools/ and docs/design. The client side of SPD-3 (how Studio reacts to a delayed renew or snapshot reply) is inferred from the protocol document, not traced in Studio's code.
