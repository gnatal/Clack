# Clack Wire Protocol v6 (direct messages)

v6 extends [`protocol_v5.md`](protocol_v5.md) with direct messages: private
two-person conversations, plus a "notes to self" conversation with yourself.
The handshake, framing, encryption, the data link and every other v5 packet
stay the same. The version byte is now `6`. Older peers are refused with
`ERR_UNSUPPORTED_VERSION`, so clients and hubs must be upgraded together.

The signed hello keeps its v5 domain string (`"clack-hello-v5"`). Only
the version byte inside the hello changes.

Implementation: `src/net/protocol.c`, `server/hub/hub_routes.c` (dispatch), `server/features/messaging/`
(`hub_handle_open_dm`), `server/hub/hub_state.c`, `server/features/channels/db_channels.c`.

## 1. Model

A DM is an ordinary hub channel with exactly two members, identified by its
**user pair** instead of a name. Messages, SYNC, attachments, reactions,
unread counts and backfill all work exactly as they do for named channels;
only creation and membership differ.

* There is at most one DM per unordered pair of users. The pair is stored
  as `(lo, hi)` with `lo ≤ hi`.
* `lo == hi` is a user's notes-to-self DM: one member.
* Nobody can be invited into a DM, and its members never change.

## 2. New and changed packets

### 2.1 Client → hub

| Type | Name | Body | Notes |
| ---- | ---- | ---- | ----- |
| `0x0F` | `OPEN_DM` | `id user` | Open the DM with `user` (may be yourself), creating it if needed |

The to-hub type range is now `0x01`–`0x0F`.

### 2.2 Hub → client: `CHANNEL` (`0x43`) gains a kind

```
id channel, u8 kind,
  kind 0 (named): channel_name
  kind 1 (DM):    id user_lo, id user_hi      (user_lo ≤ user_hi, both ≠ 0)
```

The decoder rejects:
* an unknown kind;
* a DM whose ids are zero or out of order;
* a named channel whose name fails the usual `channel_name` rules.

A client treats a DM's peer as "the id that isn't mine". If both ids are its
own, the DM is its notes to self.

## 3. Hub behaviour for `OPEN_DM`

| Situation | Answer |
| --------- | ------ |
| `user` does not exist | `ERROR NO_SUCH_USER` |
| A DM for the pair already exists | `CHANNEL` (kind 1) to the asking connection only |
| New pair, rate limit exceeded | the usual rate-limit handling (token bucket shared with other requests) |
| New pair, hub at `HUB_MAX_CHANNELS` (4096) | `ERROR LIMIT_REACHED` |
| New pair | stored in one transaction (channel row + both members). Each user then gets the channel introduction: `CHANNEL` and `MEMBER` rows, sent to every connection they have. Notes to self are introduced once. |
| Storage failure | the connection is dropped. Other clients are unaffected. |

Other changes:

* An `INVITE` naming a DM is refused with `ERROR FORBIDDEN`.
* A DM's channel row gets the internal name `@dm-<lo>-<hi>` only so that
  the hub's `name NOT NULL UNIQUE` column is satisfied. `@` can never
  appear in a valid `channel_name`, so it cannot collide with a named
  channel, and it never goes on the wire.

## 4. Password reset and token refresh

Both were added after v6 was first written, and neither changes the
version byte: a v6 peer without them never sends method 3 and simply never
receives a refreshed token.

### 4.1 `AUTH` method 3: `RESET` (chat link only)

| Method | Value | Body |
| ------ | ----: | ---- |
| `RESET` | 3 | `password` (the new one), `u8 code[20]` |

`code` is 20 symbols of Crockford base32 (`0-9 A-Z` without `I L O U`), in
canonical upper case: 100 random bits. The client normalizes what was typed
(case, `O`→`0`, `I`/`L`→`1`, dashes and spaces dropped) before sending; the
decoder rejects any byte outside the alphabet. A data link (`purpose = 1`)
with `RESET` is malformed, as for every non-token method.

Codes are issued by the hub operator (`clack_server --reset-code <name>`),
one per account, valid for one hour and for one use. The hub stores only
`BLAKE2b(code)`.

| Situation | Answer |
| --------- | ------ |
| Unknown account, or wrong, used or expired code | `ERROR AUTH_FAILED` (a wrong code counts toward the login lockout) |
| Account locked by the lockout | `ERROR RATE_LIMITED` |
| Valid code | The code is consumed, the new password is hashed (Argon2id on a worker), **every** session of the account is deleted and its other connections are closed. Then `WELCOME` with a new token. |

### 4.2 Sliding token refresh

When a chat link signs in with `TOKEN` and the session has less than half
its lifetime left (15 of 30 days by default), the hub gives the same
session row a new secret and a new expiry, and `WELCOME` carries the new
token (`has_token = 1`). The old token stops working at once. The client
stores the token it receives, replacing the old one in the keychain. A
session in daily use therefore never expires; an unused one still expires
30 days after its last refresh. If the refresh cannot be stored, the hub
logs a warning and accepts the old token, which stays valid.

## 5. Client behaviour

* Clicking a person in the member list, or using **New message** (sidebar
  `+` next to DIRECT MESSAGES, or Ctrl/Cmd+K), switches to an existing DM
  locally. If there is none, the client sends `OPEN_DM` and switches to the
  DM when its `CHANNEL` arrives.
* `ERROR NO_SUCH_USER` cancels the pending switch.
* DMs are listed separately from channels in the sidebar, under the peer's
  display name and avatar with a presence dot.
* The client caps its own list at `DIR_MAX_CHANNELS` (256) channels and
  DMs combined.
