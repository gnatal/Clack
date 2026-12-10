# Wire Protocol v14 (`PROTO_VERSION = 14`): Presence, Profiles, @groups, Account Security & Multi-Device Keys

Protocol v14 is the wire half of Part 15. It adds:

- **Presence you choose:** `SET_PRESENCE` (online, away, do not disturb). The hub combines all of a user's devices into one presence.
- **Rich profiles:** an emoji status with an expiry, pronouns, title, time zone and admin-defined custom fields, carried on the existing `SET_PROFILE` / `PROFILE` packets.
- **@groups:** `USER_GROUP_SET` and `USER_GROUP`, named sets of users that an `@name` mention can reach.
- **Account security:**
  - `CHANGE_PASSWORD` and `DELETE_ACCOUNT`.
  - TOTP two-factor sign-in: `TOTP` and `TOTP_VERIFY`.
- **Multi-device E2EE:**
  - `KEY_BACKUP`, an opaque identity backup sealed under a recovery key.
  - `DEVICE_LINK`, short-authentication-string (SAS) pairing relayed between your own devices.

**Mentions add no wire field.** The roadmap considered a per-recipient `mention_hint`. It was rejected because it would tell the hub who is mentioned in an encrypted channel. Each client decides after decrypting (see `notifications.md`).

**The zero-knowledge invariant is unchanged.** The hub never sees:
- message text or mentions;
- identity secrets: the backup blob and the pairing payload are sealed before they leave the device;
- the recovery key.

Encoding rules are as before:
- The 24-byte frame header is little-endian; bodies are big-endian.
- Every decoder rejects:
  - truncated bodies and trailing bytes;
  - zero ids where an id is required;
  - booleans other than `0`/`1`;
  - unknown enum values;
  - timestamps above `INT64_MAX`.
- Encoders refuse anything their own decoder would reject.

`short_text` is `u8 len` followed by that many UTF-8 bytes, `text` is `u16 len` + bytes, and `name` is a `short_text` restricted to the user/channel name alphabet.

---

## 1. Changes to existing packets

| Packet | Change |
| --- | --- |
| `WELCOME` (hub → client) | Appends `u8 account_flags`. |
| `USER` (hub → client) | `presence` may now be `AWAY (2)` or `DND (3)`. After `presence`, a new `u8 flags` byte: `0x01 DEACTIVATED`. |
| `SET_PROFILE` (client → hub) | Appends the **profile extras** block (§1.1). |
| `PROFILE` (hub → client) | Appends the **profile extras** block. |
| `WORKSPACE_INFO` (hub → client) | Appends `u8 field_count` (≤ 8) and `field_count × short_text label`: the admin's custom profile field labels. |
| `HUB_HELLO` features | New bit `0x10 TOTP`: the hub can verify TOTP codes (it was built with OpenSSL). |

The `WELCOME` account flags are:

| Bit | Name | Meaning |
| --- | --- | --- |
| `0x01` | `HAS_IDENTITY` | An E2EE identity is already published. A new device must **link**, not create one. |
| `0x02` | `TOTP_ENABLED` | Two-factor sign-in is on. |
| `0x04` | `HAS_KEY_BACKUP` | A recovery-key backup is stored. |

Unknown flag bits are rejected.

### 1.1 Profile extras block

```
short_text status_emoji        ≤ 32 bytes, an emoji shortcode without colons ("palm_tree"); empty = none
u64        status_expires_at   wall-clock ms; 0 = never clears
short_text pronouns            ≤ 32
short_text title               ≤ 64
short_text timezone            ≤ 48, an IANA name or free text
u16        utc_offset_min      two's complement, −720 … +840
u8         field_count         ≤ 8
field_count × { u8 index (< 8, strictly increasing), short_text value (1 … 128 bytes) }
```

Every text is single-line UTF-8. `profile_extras_is_valid` is the single rule both ends apply.

The hub drops custom field values whose index is not one of the workspace's labels. When `status_expires_at` passes, the hub clears the status text and emoji and broadcasts the new `PROFILE`. Its poll timeout wakes it for the earliest expiry, so this happens even when nothing else is going on.

---

## 2. New packets

| Code | Name | Direction | Body |
| --- | --- | --- | --- |
| `0x23` | `SET_PRESENCE` | → hub | `u8 presence`: `ONLINE (1)`, `AWAY (2)` or `DND (3)`. `OFFLINE` is refused. |
| `0x24` | `USER_GROUP_SET` | → hub | `u64 group_id` (0 = create), `u8 is_delete`, `short_text name`, `u16 count`, `count × u64 user_id` |
| `0x5E` | `USER_GROUP` | → client | `u64 group_id`, `u64 creator_id`, `name`, `u8 is_deleted`, `u16 count`, `count × u64 user_id` |
| `0x25` | `CHANGE_PASSWORD` | both | → hub: `short_text old`, `short_text new`. → client: `token[32]` (the new session). |
| `0x26` | `DELETE_ACCOUNT` | both | → hub: `short_text password`. → client: empty (the hub closes the link next). |
| `0x27` | `TOTP` | both | See §4. |
| `0x28` | `TOTP_VERIFY` | both | See §4. |
| `0x29` | `KEY_BACKUP` | both | See §5. |
| `0x2A` | `DEVICE_LINK` | both | `u64 link_id` (≠ 0), `u8 step`, `u16 len`, `len` bytes (§6) |

Codes `0x25`–`0x2A` are valid in both directions. As in v13, each direction has its own body layout, so a body in the wrong layout fails to decode.

Frame header routing:
- `USER_GROUP*` carries the group id in `message_id`.
- `DEVICE_LINK` carries `link_id` in `message_id`.
- `KEY_BACKUP` and `DEVICE_LINK` set `PROTO_FLAG_E2EE`: the payload is opaque to the hub.

---

## 3. Presence and @groups (hub rules)

### Presence

- Each connection has its own presence (ONLINE at sign-in). The user's presence is the combination of their chat connections:
  - **DND** if any connection is DND;
  - otherwise **AWAY** if every connection is away;
  - otherwise **ONLINE**.
- With no connection, the user is **OFFLINE**. A deactivated account is always OFFLINE.
- A `SET_PRESENCE` that changes nothing is ignored, because clients re-send it after every reconnect. A real change is rate-limited by the user's general bucket and broadcast as `USER`.
- Clients set AWAY themselves after the idle timeout (see `notifications.md`). The hub never guesses.

### @groups

- **Names:** the channel-name alphabet. `here`, `channel` and `everyone` are refused, since those are broadcast mentions.
- **Members:**
  - 1 … 256 user ids, strictly increasing (so no duplicates);
  - every id must be an existing, active user;
  - deleted accounts are removed from every group.
- **Limits and names on the hub:**
  - at most `HUB_MAX_USER_GROUPS` (256) groups;
  - a name already in use by another group gets `ERROR(NAME_TAKEN)`.
- **Who can change what:**
  - any signed-in user may create a group;
  - the creator may update or delete it.
- Groups are sent to every session at bootstrap and on every change (`USER_GROUP`). They are public directory data, like channel names.
- They live in the hub table `user_groups(id, name UNIQUE, creator_id, created_at_ms, member_ids BLOB)` (hub schema v14).

---

## 4. Account security

### Change password

`CHANGE_PASSWORD{old, new}` re-verifies `old` with Argon2id on the worker pool, then stores the new hash. In the same transaction it:
- revokes **every** session token of the account;
- issues one new token, returned to this connection as `CHANGE_PASSWORD{token}`.

Every other connection of the account is closed and must sign in again. A wrong `old` gets `ERROR(AUTH_FAILED)` and counts as a failed login (the lockout backoff from Part 5 applies).

### Delete account

`DELETE_ACCOUNT{password}` re-verifies the password, then deactivates the account:
- **Removed, in one transaction:**
  - tokens and memberships;
  - read cursors, scheduled messages and bookmarks;
  - stored sender keys;
  - TOTP, recovery codes and the key backup;
  - group memberships.
- **Reset:** the profile. Its revision is bumped so caches refresh.
- **Kept:** the user row, as `deactivated_at_ms`. The name stays reserved, so nobody can register it and impersonate the old account in history.

Every connection gets `DELETE_ACCOUNT{}` and is closed. Others receive `USER` with `DEACTIVATED` and `OFFLINE`. Password sign-in for the name fails from then on.

### TOTP two-factor authentication

Codes follow RFC 6238 over RFC 4226: HMAC-SHA1, 30-second steps, 6 digits, ±1 step of clock drift. The secret is 20 random bytes from the hub's CSPRNG.

**Body to the hub:**

```
u8 action          BEGIN (0) | CONFIRM (1) | DISABLE (2)
short_text password  BEGIN and DISABLE only
u32 code             CONFIRM and DISABLE only, ≤ 99 999 999
```

**Body to the client:**

```
u8 state           PENDING (0) | ENABLED (1) | DISABLED (2)
PENDING:  secret[20]                          shown once as a QR code
ENABLED:  u8 count (≤ 8), count × code[20]    one-time recovery codes, shown once
```

**Enrolment:**
1. `BEGIN` (password re-verified) stores a *pending* secret and returns it.
2. The client shows it as an `otpauth://` QR code (`core/qr.c`) and in base32.
3. `CONFIRM` with the first code from the authenticator turns 2FA on and returns 8 recovery codes. The hub keeps them only as hashes (`auth_reset_code_hash`).
4. `DISABLE` needs the password **and** a current code.

**Sign-in:**
1. A password sign-in (`AUTH` LOGIN) to an account with 2FA does not get `WELCOME`.
2. Instead the hub sends `TOTP_VERIFY{u8 is_retry}` and holds the connection, unauthenticated, for up to `HUB_TOTP_CHALLENGE_MS` (3 minutes).
3. The client answers with `TOTP_VERIFY{u8 is_recovery, then u32 code | recovery_code[20]}`.
4. A wrong answer gets another challenge with `is_retry = 1`; a right one gets `WELCOME`.
5. Token sign-ins are not challenged: the token was issued after a complete sign-in.

**Replay and guessing:**
- The hub stores the **last accepted step** and accepts only later steps, so no code works twice, even within its own 30 seconds.
- At most 5 wrong codes or recovery codes are allowed per 15 minutes per account. After that, every attempt is refused with `ERROR(RATE_LIMITED)` until the window ends.
- Wrong codes also count toward the per-user failed-login backoff.
- A recovery code is deleted when it is used.

The hub needs OpenSSL for HMAC-SHA1. A hub built without it clears the `TOTP` feature bit and answers `TOTP` with `ERROR(FORBIDDEN)`.

Hub tables (schema v14):
- `user_totp(user_id, secret, is_enabled, last_step, fail_count, fail_window_ms)`;
- `totp_recovery_codes(user_id, code_hash)`.

---

## 5. Key backup (recovery key)

```
→ hub:    u8 op = PUT (0) | GET (1) | DELETE (2); PUT: u16 len (1 … 1024), blob
→ client: u8 has_backup; if 1: u64 updated_at_ms, u16 len, blob
```

The hub stores one opaque blob per account (`key_backups(user_id, updated_at_ms, blob)`) and answers every operation with the current state.

The client builds the blob as `e2ee_identity_seal(identity, recovery_key, INTERACTIVE)`:
- the key is Argon2id-derived from the 32-character canonical recovery key;
- the identity secrets are sealed with XChaCha20-Poly1305;
- the result is 160 bytes.

**The recovery key:**
- 20 bytes from the OS CSPRNG (160 bits), written as base32 in 8 groups of 4, for example `ABCD-EFGH-…`;
- shown once, never stored by Clack, never sent anywhere;
- at 160 bits, an offline guess against the blob is infeasible even without Argon2id, which only adds cost.

---

## 6. Device linking (SAS pairing)

Every device of an account holds the **same identity key pair**. Peers, DM keys and Sender Keys therefore need no changes when you add a device. A new device learns that it must link when `WELCOME` says `HAS_IDENTITY` and the published `IDENTITY_KEY` differs from the one it would create.

The hub relays steps between the connections of **one account**, and only while the link is live (5 minutes, `HUB_DEVICE_LINK_TTL_MS`):

| Step | From | Data | Hub |
| --- | --- | --- | --- |
| `REQUEST (1)` | new device | `commitment = BLAKE2b("clack-link-commit-v1" ‖ pk_new)` (32) | Needs a second signed-in device (else `ERROR(PEER_OFFLINE)`). Sent to every other device. |
| `OFFER (2)` | a signed-in device | `pk_existing` (32) | The first to offer becomes the responder. The others get `CANCEL`. |
| `REVEAL (3)` | new device | `pk_new` (32) | Relayed to the responder only. |
| `PAYLOAD (4)` | responder | `nonce(24) ‖ XChaCha20-Poly1305_K(ed25519_sk ‖ x25519_sk)`, 136 bytes | Relayed to the requester. The link ends. |
| `CANCEL (5)` | either | empty | Relayed; the link ends. |

Both devices then compute:
- `K ‖ rest = BLAKE2b-512("clack-link-session-v1" ‖ X25519(sk, pk_peer) ‖ pk_new ‖ pk_existing ‖ link_id_be)`, where K is the first 32 bytes;
- the SAS, `be32(rest[0..4]) mod 10⁶`, shown as `123 456`.

The person compares the two screens. Only when they confirm a match does the signed-in device send `PAYLOAD`. The AEAD's associated data is `"clack-link-payload-v1" ‖ link_id_be`.

The **commitment** is what makes the SAS meaningful:
- The new device commits to its key before it sees the other side's key.
- A relay that substitutes its own keys must therefore pick them before knowing what the SAS will be.
- So it gets two independent 6-digit codes, which match with probability 10⁻⁶.
- A `REVEAL` that does not match the commitment is refused.

Links from other accounts are dropped without an answer. So are steps from connections that are not part of the link.

After a successful link (or a backup restore), the new device:
- stores the identity in the OS keychain and its session record;
- publishes the (identical) key.

Sender Keys then reach it as follows:
- For each epoch, a device seals the key **to its own user id** as well. The hub hands that to every session of the account, and keeps it in the mailbox for devices linked later.
- A device accepts a key from its own user id only if it is signed by the identity it holds.

---

## 7. Errors

| Situation | Answer |
| --- | --- |
| Wrong password (change, delete, TOTP begin/disable) | `ERROR(AUTH_FAILED)` |
| TOTP locked out | `ERROR(RATE_LIMITED)` |
| TOTP not available, or `BEGIN` while enabled | `ERROR(FORBIDDEN)` |
| Group name taken | `ERROR(NAME_TAKEN)` |
| Group change by someone other than its creator | `ERROR(FORBIDDEN)` |
| Too many groups | `ERROR(LIMIT_REACHED)` |
| A group member id that is not an active user | `ERROR(NO_SUCH_USER)` |
| Link `REQUEST` with no other device online | `ERROR(PEER_OFFLINE)` |
| Link id already in use, or no free link slot | `ERROR(BUSY)` |

Client-side tests:
- `tests/unit/test_protocol.c` (`test_v14_*`) covers encoding and decoding.
- `tests/integration/test_part15.c` exercises every hub rule above against a live hub.
