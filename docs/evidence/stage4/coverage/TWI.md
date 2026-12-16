# Coverage: TWI (Twitch client: auth, HTTP, Helix API, EventSub WebSocket, broker, scopes, self-test)
Reviewer: TWI subagent, Repository and commit: spindle-studio 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

All files read with `git show 47209a9:<path>`; Stage 4 changes read with `git diff 803e44e 47209a9 -- app/src/twitch`.
Helper semantics checked outside the bundle (read only the relevant functions): `secrets::wipe` (app/src/core/SecretStore.cpp:36-48, .hpp:31-35) and `log::registerSecret` / `g_secrets` (app/src/core/Log.cpp:93, 509-521).

## Manifest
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

## Findings

### TWI-1 (P2, CONFIRMED): Rejecting a bot sign-in that uses the broadcaster's account leaves the bot shown as "Connected / Signed in"
- Where: app/src/twitch/TwitchBroker.cpp:62-74; app/src/twitch/TwitchAuth.cpp:517-520 (and signOut 789-836)
- What: The broker rejects a bot account equal to the broadcaster inside its handler for `m_botAuth`'s `identityChanged`, by calling `m_botAuth->signOut(false)` and emitting `botStateChanged(Error, ...)`. That signal is emitted from inside `TwitchAuth::onValidateReply`. Once the handler returns, `onValidateReply` carries on and calls `setState(ConnectionState::Connected, connectedDetail())` on the auth object it just signed out. Its identity is now empty, so the detail is "Signed in". The broker forwards this to the UI as `botStateChanged(Connected, "Signed in")`, which overwrites the Error message.
- Failure scenario: The owner presses "Sign in bot" and approves with their own broadcaster account. The validate reply arrives with reason SignIn. The broker signs the bot out and shows the error, then right away receives Connected/"Signed in". `botState()` stays `Connected` with no token. No timer is left to correct it, because `signOut` stopped them. Sending as the bot then fails with "The bot account is not signed in." while the account panel says the bot is signed in. (`botReady()` checks `isValidated()`, so nothing is sent with a bad token.)
- Evidence:
  - TwitchAuth.cpp:517-518 `emit identityChanged(m_identity);` / `setState(ConnectionState::Connected, connectedDetail());`
  - TwitchBroker.cpp:67-70 `m_botAuth->signOut(false); emit botStateChanged(ConnectionState::Error, ...); return;`
- Suggested fix: Defer the rejection with `QTimer::singleShot(0, ...)` or a queued connection, so `signOut` runs after `onValidateReply` has finished. Alternatively, have `onValidateReply` re-check `m_accessToken == token` after emitting `identityChanged` and return early when the token is gone.

### TWI-2 (P2, CONFIRMED): A device sign-in that completes while a token refresh is in flight leaves `m_refreshing` true forever, so later refreshes and every 401 retry hang
- Where: app/src/twitch/TwitchAuth.cpp:584-589 (early return), 384-410 (`acceptTokenResponse` does not settle the refresh); app/src/twitch/TwitchApi.cpp:79-91; app/src/twitch/TwitchBroker.cpp:190-197 (`addPermissions` starts a device flow while signed in)
- What: The refresh reply handler returns early when `sentRefresh != m_refreshToken`, without calling `finishRefresh()`. `acceptTokenResponse()` (from the device flow) replaces both tokens through `setTokens()` but does not reset `m_refreshing` or notify `m_refreshWaiters`. `requireSignIn()` and `signOut()` do settle a running refresh; this path does not.
- Failure scenario: The owner is connected and uses "add permissions", which calls `startDeviceFlow` while the existing token stays in use. A refresh is in flight at that moment. It could come from the timer five minutes before expiry or from a Helix 401, and on a slow network it can wait up to the 15 s transfer timeout. The device-flow poll returns 200 first, and `setTokens(newAccess, newRefresh)` runs. When the old refresh reply arrives, the handler sees a different refresh token and returns, so `m_refreshing` stays true. From then on, `refreshNow()` returns at line 559 for the timer, for validate-401 and for Helix 401s, and the waiters it queues never run:
  - `TwitchApi::call`'s 401 retry never calls `done`, so chat sends, moderation and reward calls never report back.
  - An EventSub subscription result never arrives, so `m_subsInFlight` and `m_pendingSubs` never settle.
  - About four hours later the access token expires and is never renewed. The hourly validate gets a 401, calls `refreshNow()`, and nothing happens. The state stays "Connected" until the app restarts.
- Evidence:
  - TwitchAuth.cpp:586-587 `if (!m_refreshing || sentRefresh != m_refreshToken) return; // signed out or replaced meanwhile`
  - TwitchAuth.cpp:559-560 `if (m_refreshing) return;`
  - TwitchAuth.cpp:394-395 `stopTimers(); setTokens(access, refresh);` (no `finishRefresh`)
- Suggested fix: In the early-return branch, call `finishRefresh(true)` when the tokens were replaced and a token is held, otherwise `finishRefresh(false)`. Or call `finishRefresh(true)` in `acceptTokenResponse()` whenever `m_refreshing` is set.

### TWI-3 (P3, CONFIRMED): The F-14 "token wiping" never zeroes the access or refresh token; the log scrubber keeps a shared copy of the same buffer
- Where: app/src/twitch/TwitchAuth.cpp:712-732 (`setTokens` and `clearTokens`), 108-109 (destructor), 809-810 (signOut comment); app/src/core/Log.cpp:93, 509-515; app/src/core/SecretStore.cpp:36-41
- What: `secrets::wipe(QString&)` zeroes the buffer only when `value.isDetached()`. `setTokens()` first calls `log::registerSecret(access)` and `registerSecret(refresh)`, which insert the same implicitly shared `QString` into `QSet<QString> g_secrets` for the life of the process. It then assigns `m_accessToken = access`. The member therefore always shares its buffer with `g_secrets`, `isDetached()` is false, and every Stage 4 wipe of `m_accessToken` or `m_refreshToken` only drops a reference. The comment at signOut:809 ("so clearTokens() holds the only reference and can zero it") is wrong. Only the credential-store blob wipes (loadStored:752 and persist:858) actually zero anything.
- Failure scenario: The user signs out or the token is refreshed. The old access and refresh tokens stay in process memory as plaintext until exit, held by the scrubber. The new zeroing code was meant to remove them, but it has no effect.
- Evidence:
  - Log.cpp:514 `g_secrets.insert(secret);`
  - SecretStore.cpp:38 `if (!value.isEmpty() && value.isDetached()) SecureZeroMemory(...)`
  - TwitchAuth.cpp:714-721 `log::registerSecret(access); ... m_accessToken = access;`
- Suggested fix: Decide which behaviour is wanted. If tokens must not stay in memory, have the scrubber keep a deep copy and `forgetSecret` plus wipe it once a token is retired (accepting that very late log lines may then not be scrubbed), or keep only a non-reversible fingerprint for matching. Otherwise remove the zeroing claim and the misleading comment, so F-14 is not recorded as covering in-memory tokens.

## Checked and fine
- F-09 fix (EventSub pacing and requeue), EventSubClient.cpp:725-815:
  - At most 4 requests are in flight.
  - A rate-limited type is put back at the front of the queue and does not count as settled (`m_pendingSubs` is unchanged), with at most 3 retries per type, after which it counts as a transient failure.
  - The pause timer blocks new sends until it fires, and other results arriving during the pause do not send early.
  - `teardown()` (487-505) clears the queue, the in-flight count and the timer, and bumps the generation, so late results are ignored (772).
  - `call()` is always asynchronous (TwitchApi.cpp:45-50), so `sendNextSubscriptions` is never re-entered.
  - Residual note, not a defect: if every first-batch request gets a 429 with a reset more than 10 s away, Twitch closes the connection with 4003. The reconnect then starts without the remaining pause, because teardown stops the timer. The exponential backoff bounds this.
- 429 classification: TwitchHttp.hpp:65 and TwitchApi.cpp:177-188 and 215-221. A 429 with `Ratelimit-Remaining: 0` is treated as retryable. Any other 429 is treated as a quota and is not retried. `rateLimitResetMs` is clamped to 1-60 s (TwitchHttp.cpp:128-135). A Helix write that got a 429 is correctly not marked uncertain.
- F-14 issuing client ID: refresh (TwitchAuth.cpp:569-582) and revoke (792-798) use `apiClientId()`. That is `m_tokenClientId`, which is persisted (844) and restored (766) and survives into startup refresh. `signOut` captures it before clearing it (822).
- F-24 reply size cap: `guard()` (TwitchHttp.cpp:44-61) is attached right after every request (TwitchApi.cpp:75; TwitchAuth.cpp:194, 429, 532). It checks Content-Length on metaDataChanged and the received byte count on downloadProgress. `readReply` (137-148) reports the aborted reply as a networkError with status 0, so writes become "uncertain" and auth calls use the network-retry path. All lambdas use `reply` as context.
- F-24 repeated WebSocket headers: WebSocketClient.cpp:140-168. Repeated fields are joined, so a second Sec-WebSocket-Accept or a late empty Extensions header can no longer hide an earlier one. Upgrade and Connection are checked by token. The self-test covers this (TwitchSelfTest.cpp:222-234).
- Token leaks into logs: request URLs carry no tokens; tokens go in headers and form bodies only. Logged items are paths, HTTP codes, Twitch's `message` field and Qt error strings. Tokens and the device code are registered with the scrubber before use (TwitchAuth.cpp:268, 714-715; TwitchApi.cpp:144). No response body of a token endpoint is logged.
- WebSocket lifecycle:
  - Handshake size cap (16 KiB), connect timeout, and frame and message caps (FrameParser checks the header before buffering the payload).
  - Masked server frames, control-frame rules and UTF-8 validation.
  - Close echo with a 2-3 s close timer.
  - QPointer guards around `connected` and `textMessage` emits (WebSocketClient.cpp:542-547, 557-560).
  - `teardownSocket` disconnects, aborts and uses deleteLater.
- EventSub keepalive and session_reconnect:
  - The watchdog is re-armed on every message on the current socket (617-618) and when the old socket closes during a move (566-570).
  - On the Next welcome the sockets are swapped and the old one is closed, then deleted when its `closed` arrives (678-700).
  - If the Next socket fails, the client falls back to the current one or reconnects (545-556).
  - The reconnect URL must use the same scheme and a *.twitch.tv host (838-844).
  - Duplicate messages are dropped by an LRU of 1000 ids, messages older than 10 minutes are rejected, and the event queue is bounded at 500.
- QNetworkReply lifetime: every finished handler calls deleteLater. `stopDeviceFlow` aborts the reply, and its handler sees the bumped generation (TwitchAuth.cpp:363-368, 314-316). Revoke uses the reply itself as context. TwitchApi's 401 retry holds a QPointer to itself. The broker destructor deletes EventSub before the API and the API before auth.
- Scopes: write scopes are only in groups that are opt-in and off by default, and EventSub types are gated by the granted scopes. "manage redemptions" is treated as also granting read (TwitchScopes.cpp:145-171).

## Not reviewed
- None in scope. Outside the bundle, only the `wipe`, `registerSecret` and `g_secrets` definitions were read, to confirm TWI-3. The callers of `getRedemptions` and HelixResult `rateLimited` (rewards code) belong to other bundles.
