# Connecting Twitch (owner checklist)

Spindle Studio signs in to Twitch with the **device code flow** as a **public client**: it uses
your application's Client ID and never a client secret. Do these steps yourself; nothing here is
done automatically, and nothing reaches Twitch until you press *Sign in with Twitch*.

## 1. Register the application (once)

1. Sign in at the Twitch developer console (dev.twitch.tv → *Your Console* → *Applications*).
   Twitch asks for two-factor authentication on the account before it lets you register
   applications.
2. *Register Your Application*:
   - **Name:** any unique name, for example "Spindle Studio (your channel)".
   - **OAuth Redirect URLs:** `http://localhost`. The device flow does not use it, but the form
     requires one.
   - **Category:** *Broadcaster Suite*.
   - **Client Type:** **Public**. This is required for the device flow and means Twitch issues no
     client secret.
3. Save, then open *Manage* and copy the **Client ID**. It is not a secret. If a *New Secret*
   button is offered, the client type is not Public: change it rather than creating a secret.

## 2. Connect Spindle Studio

1. Settings › Connections: paste the Client ID.
2. *Sign in with Twitch*. Spindle Studio shows a code and the address `twitch.tv/activate`. Open
   it in your own browser, check that the application name is yours, and approve.
3. The panel says *Signed in as …* only after Twitch has validated the new token. Until then it
   shows *Checking the new sign-in…*.

Spindle Studio asks for these six read-only scopes, and no others:

| Scope | Used for |
| --- | --- |
| `user:read:chat` | Chat messages in Activity |
| `moderator:read:followers` | Follows in Activity |
| `channel:read:subscriptions` | Subscriptions and gifts in Activity |
| `bits:read` | Cheers in Activity |
| `channel:read:redemptions` | Channel-point redemptions in Activity (read only) |
| `channel:read:stream_key` | Fetching your stream key into the Credential Manager when you ask |

No scope that writes, edits, moderates, manages rewards or chats as a bot is requested in
Stage 2.

## 3. What is stored, and where

- The access and refresh tokens are kept only in the Windows Credential Manager, under
  `Vatari/Spindle Studio/twitch/oauth`, with your login and display name. They are never in
  settings files, logs, screenshots or overlay URLs.
- The token is checked at start-up and every hour, and renewed about five minutes before it
  expires. If Twitch refuses the renewal (for example after you disconnect the application on
  twitch.tv), the panel says *Your Twitch sign-in expired* and asks you to sign in again. It never
  shows *Signed in* with a token Twitch has not accepted.
- *Sign out* revokes the token at Twitch (best effort) and deletes the stored entry.

## 4. Checks after the first sign-in

- Activity shows a real follow or chat message only after it happens on your channel. Test events
  are marked as tests.
- Nothing is posted to chat, and no channel setting, title, category or reward is changed.
- Going live still needs the Go Live sheet and your confirmation of that broadcast.

## Undo

- In Spindle Studio: Settings › Connections › *Sign out*.
- At Twitch: Settings › Connections, *Disconnect* the application, or delete the application in
  the developer console.
