# Spindle control protocol, version 1

This document specifies the local interface Spindle Studio uses to ask Spindle,
the song-request companion, to change its request queue. Spindle Studio has
implemented the client side (`app/src/music/SpindleControl.*`), and a
protocol-faithful test owner (`app/src/music/SpindleFakeOwner.*`) exercises it in QA.

**Status.** No released Spindle version serves this interface yet. Spindle
0.7.x and 0.8 pre-releases have only a single-instance pipe and no control
API. Until Spindle adds the server side, Studio stays in its read-only mode:
it reads Spindle's database with SQLite read-only flags and changes nothing.
The Spindle-side change is a separate, owner-approved piece of work in
Spindle's own repository. This repository does not change Spindle.

## Principles

- **One owner.** Spindle stays the only process that owns the request queue,
  its database, the Twitch chat connection and delivery to the music player.
  Studio never writes Spindle's database, never runs a second chat bot, never
  reads Spindle's Twitch credential and never talks to the music player on
  Spindle's behalf.
- **Ask, don't do.** Every change is a request to Spindle, which applies its
  own rules (limits, duplicates, explicit policy, eligibility) and answers.
- **Honest outcomes.** When Studio cannot know whether a change happened, it
  says "uncertain" instead of guessing, and offers only safe follow-ups: a
  read-only re-check, or a repeat under the same idempotency key.
- **Local and private.** The interface is a named pipe on this PC, for this
  Windows account in this Windows session only.

## Transport and identity

- Pipe: `\\.\pipe\Vatari.Spindle.control.v1.<session id>`, where `<session id>`
  is the Windows session id (`ProcessIdToSessionId`).
- Server (Spindle): creates the pipe with a protected DACL that allows only
  the current user and denies network logons, rejects remote clients, and
  refuses to serve if the name already exists (first pipe instance only). It
  checks each client's session with `GetNamedPipeClientProcessId` and
  `ProcessIdToSessionId`.
- Client (Studio): before sending anything, it checks the server process with
  `GetNamedPipeServerProcessId`. That process must run in the same Windows
  session (`ProcessIdToSessionId`) and under the same user SID
  (`OpenProcessToken`, `TokenUser`, `EqualSid`). Studio closes a pipe that
  fails this check without reading from it and shows "Refused".
- No shared secret is used. Any same-user process could read such a secret,
  so the ACL and the session check are the real boundary.
- Opt-in: Spindle should serve the pipe only after the streamer turns it on
  in Spindle's own settings.

## Framing

- One JSON object per line: UTF-8, no BOM, terminated by `\n`.
- At most 64 KiB per message in either direction. A longer message is a
  protocol error, and the receiver drops the connection.
- Unknown fields are ignored. Strings are length-limited on receipt (titles
  and artists 300 characters, requesters 100).

## Requests

```json
{"version":1,
 "requestId":"3f0c9a1e2b7d4c55",
 "idempotencyKey":"0b7e5c61-6f4d-4f86-a1b3-2c0f5e2d9a44",
 "action":"request.cancel",
 "leaseId":"d2a1…",
 "expectedRevision":118,
 "payload":{"id":"r57"}}
```

| Field | Meaning |
|---|---|
| `version` | Protocol version. The server rejects versions it does not speak. |
| `requestId` | Unique per message. It is echoed in the reply. |
| `idempotencyKey` | Required for changes. A repeat with the same key is answered with the first answer (`"duplicate": true`) and never applied twice. Keys are remembered for at least the 256 most recent changes, for the lifetime of the Spindle process. |
| `action` | See the action table. |
| `leaseId` | Required for changes and lease actions. |
| `expectedRevision` | Optional. When present and not equal to the current queue revision, the server answers `conflict` and changes nothing. Studio sends it for changes the user made by looking at a specific queue state (cancel, remove, re-check, resolve, mark played). |
| `payload` | Action-specific fields. |

## Replies

```json
{"version":1,
 "requestId":"3f0c9a1e2b7d4c55",
 "result":"accepted",
 "revision":119,
 "reason":"",
 "duplicate":false,
 "payload":{},
 "snapshot":{ … }}
```

| `result` | Meaning |
|---|---|
| `accepted` | Spindle committed the change. For `request.add` this means "in Spindle's line", not "in the music player". |
| `rejected` | Spindle's rules said no. `reason` is a sentence suitable for the UI. |
| `unavailable` | Not possible right now: no lease, control turned off, Spindle closing, or an action this version does not offer. |
| `conflict` | `expectedRevision` did not match, or the lease is held by another client. Nothing changed. |
| `uncertain` | Set by the client, not the server. No reply arrived within 5 s (15 s for `request.add`, whose catalog search can take up to about 10 s), or the connection dropped with the request in flight. The change may or may not have happened. Repeating the same idempotency key is safe, and so is reading a snapshot. Sending the same intent under a new key is not safe. |

Most replies carry the current `snapshot`. The client treats every snapshot
as the new truth.

## Events

After `session.open` with `"subscribe": true`, the server pushes snapshots
as they change:

```json
{"version":1,"event":"snapshot","revision":120,"snapshot":{ … }}
```

## Snapshot

```json
{"revision":120,
 "sessionEpoch":"9f0c…",
 "requestsEnabled":true,
 "limits":{"perUser":3,"queueMax":25},
 "contentPolicy":"allow",
 "provider":"Apple Music",
 "items":[
   {"id":"r57","position":1,"title":"…","artist":"…","requester":"viewer_one",
    "state":"queued","explicit":false,"clean":false,"createdAt":"2026-12-15T01:02:03Z"}]}
```

- `sessionEpoch` changes every time Spindle starts. A new epoch tells Studio
  that Spindle restarted: revisions from different epochs are never
  compared, and requests that were in flight are reported as uncertain.
- `contentPolicy`: `allow`, `clean` (prefer clean versions) or `block`
  (refuse explicit songs).
- `contentPolicySupported` (optional, default `true`): `false` when the owner
  has no explicit-content setting. Studio then shows no control for it, and
  `content.setPolicy` is answered `unavailable`.
- `limits`: 0 means no limit.
- `limitRanges` (optional): `{"perUser":[min,max],"queueMax":[min,max]}`, the
  values the owner accepts. Without it, 0–50 and 0–200 with 0 meaning no
  limit. When a minimum is 1 or more there is no "no limit".
- `itemsTruncated` (optional): the owner left items out to keep the message
  under 64 KiB.
- Item `streamer` (optional): the streamer's own request.
- Item `notSent` (optional, `needs_look` only): the owner set the request
  aside before anything reached the player. There is nothing to re-check or
  resolve; it can be removed.
- Item `state`:

| State | Shown as | Meaning |
|---|---|---|
| `queued` | In line | Accepted by Spindle and waiting for its turn. |
| `placing` | Placing | Spindle is adding it to the player. |
| `confirming` | Confirming | Spindle is checking that the player shows it. |
| `in_player` | In Play Next | Confirmed in the player's Play Next. |
| `uncertain` | Not confirmed | The add may or may not have reached the player. Only a read-only re-check is offered; Spindle never adds it again. |
| `needs_look` | Needs a look | Spindle stopped checking and asks the streamer to look. |
| `played` | Played | Finished. |
| `cancelled` | Cancelled | Withdrawn before delivery. |
| `removed` | Removed | Taken off Spindle's list (it may still be in the player; see below). |

Active items (`queued` to `needs_look`) come first in queue order, followed
by recent finished items.

## Lease

- `session.open` → `accepted` with `{"leaseId", "sessionEpoch", "leaseSeconds"}`,
  or `conflict` when another client holds the lease. In that case the second
  client stays read-only: it sees snapshots, but its changes are not sent.
- `session.renew` every 10 s. The lease expires after 30 s without renewal.
- `session.close` releases the lease. Studio sends it when no visible view
  needs control any more.
- Spindle's own window and its chat commands never need the lease. Their
  changes reach Studio as new snapshots, or as a `conflict` on Studio's
  next stale change.

## Actions

| Action | Payload | Rules |
|---|---|---|
| `session.open` / `session.renew` / `session.close` | `{client, subscribe}` | See Lease. |
| `queue.snapshot` | — | Always allowed; no lease needed. |
| `request.add` | `{title, artist, requester, explicit?}` | Requests on, explicit policy, no duplicate active song. Adds made from Studio are the streamer's own: like the streamer's own `!sr`, Spindle 0.9.x does not apply the queue, per-viewer or cooldown limits to them, and they post nothing to chat. The control server's rate limit (one add every 2 s, a burst of 4) still applies. |
| `request.cancel` | `{id}` | Only while `queued` (not yet sent to the player). |
| `request.remove` | `{id, acknowledgePlayer?}` | For `in_player` items, `acknowledgePlayer: true` is required. The song stays in the player's Play Next; removing it only takes it off Spindle's list. Refused while `placing` or `confirming`. An owner may also refuse it for `uncertain` and `needs_look` items that may be in the player (Spindle does): resolve those instead. Set-aside items (`notSent`) can be removed. |
| `request.markPlayed` | `{id}` | Only for `in_player`. |
| `request.retry` | `{id}` | Only for a request that may already be in the player: `confirming`, `uncertain`, or `needs_look` without `notSent`. A read-only re-check of the player; never a second add. |
| `request.resolve` | `{id, outcome: "delivered" \| "not_delivered"}` | Only for `uncertain` / `needs_look` without `notSent`. The streamer's own answer after looking at the player; Spindle does not touch the player. Spindle has no "delivered" state: either answer takes the request off its list and is recorded. |
| `requests.setEnabled` | `{enabled}` | Same effect as the chat command that opens or closes requests. |
| `limits.set` | `{perUser, queueMax}` | Within `limitRanges` (default 0–50 and 0–200). Out of range → `rejected`. Spindle: 1–15 and 1–200. |
| `content.setPolicy` | `{policy: allow \| clean \| block}` | |

**Not offered**, on purpose: skipping, reordering, sending an uncertain add
again, changing delivery or focus modes, Twitch sign-in, and deleting
history. "Next" in Studio's Now playing card skips the song that is playing
now through Windows media controls. It is a different action from cancelling
a request, and it does not change Spindle's queue.

## Delivery safety that must not change

This interface does not change how Spindle delivers songs: one delivery
worker, one song at a time, confirmed delivery before a request counts as in
the player, uncertain adds only ever re-checked read-only, no keystroke
injection, no `SetForegroundWindow`, and no unsupported queue APIs.

Spotify: Spindle 0.9.x can deliver to Spotify when the streamer chooses it in
Spindle's Settings. Each item then carries `provider` (`apple_music` or
`spotify`). Spotify only acknowledges an add; Spindle reports such an item as
`in_player`, although nothing confirmed it in Spotify's queue. Studio names
the service on the row and offers the Apple Music re-check only for Apple
Music requests.

## Client behaviour in Studio

- Demand-counted: Studio connects while a visible view (the Music page)
  wants it, and releases the lease when the page is hidden.
- Reconnects with a back-off from 2 s to 60 s. After a dropped connection
  with the same `sessionEpoch`, the queue resumes. A new epoch is shown as
  "Spindle restarted".
- Before an irreversible change, Studio says what it will do. Removing a
  delivered song states that it stays in the player's Play Next.
- Every reply is shown: done, already done (repeat), not confirmed, or not
  done with Spindle's reason.

## Tests

`scripts/run-qa-stage2.ps1 -Only spindle-control` runs these checks against
the in-process test owner, over a real named pipe with the same identity
checks. The test owner refuses to listen on the production pipe name. The
step first probes the production pipe. If a real Spindle answered there, the
step would stop without sending anything.

- The production pipe falls back to read-only.
- Lease and identity check.
- A second client is read-only.
- Add → queued → placing → confirming → in Play Next.
- Unconfirmed → re-check → confirmed.
- Needs a look → resolved.
- A repeated idempotency key is answered once.
- A duplicate song is rejected.
- A stale revision gives a conflict.
- Cancel; remove with and without acknowledgement.
- Requests off; limits; explicit policy.
- No answer → uncertain, then a safe repeat.
- A dropped connection reconnects.
- An owner restart is detected while a change is in flight (→ uncertain) and the queue is preserved.

No real chat, music player or Spindle process is involved.
