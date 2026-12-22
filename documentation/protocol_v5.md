# Clack Wire Protocol v5 (accounts, signed hello, profiles)

v5 extends [`protocol_v4.md`](protocol_v4.md) with password accounts, signed
expiring session tokens, a signed hub hello (the hub's identity key), and
user profiles with avatars. Framing, encryption, the data link and the v4
packets do not change. The version byte is now `5`. Older peers are refused
with `ERR_UNSUPPORTED_VERSION`.

Implementation: `src/net/protocol.c`, `src/net/link.c` (hello signature),
`src/net/transport.c` (credentials, identity pinning), `src/crypto/auth.c`,
`server/features/auth/hub_auth.c`, `server/features/account/hub_profile.c`.

For the whole lifecycle (keychain, pinning, avatar caching), see
[`auth_and_profiles.md`](auth_and_profiles.md).

## 1. Handshake: the signed hub hello

| Hello | Bytes | Layout |
| ----- | ----: | ------ |
| Client | 37 | `"CLK1"`, `u8 version`, `kx_key[32]` |
| Hub | 133 | the same 37 bytes, then `identity[32]` (Ed25519 public key) and `signature[64]` |

* The hub signs `"clack-hello-v5" || kx_key` with its long-term identity
  key. A fresh X25519 `kx_key` is generated for every connection.
* The decoder accepts exactly 37 or 133 bytes. The client link **requires**
  a 133-byte hello with a valid signature, and drops the connection
  otherwise. It checks this before sending anything else.
* The transport compares `identity` with the pinned key, if there is one.
  Both the chat link and the data link are checked. A mismatch ends the
  connection with `ERR_IDENTITY_CHANGED` and stops reconnecting. No
  credential is ever sent to an unpinned key.

## 2. New field types

| Notation | Encoding | Rules |
| -------- | -------- | ----- |
| `short_text` | `u8 len` + bytes | UTF-8; display name ≤ 64 bytes, status ≤ 128; no control or bidi characters |
| `bio` | `u16 len` + bytes | UTF-8 ≤ 512 bytes; like `short_text` but `\n` allowed |
| `password` | `u8 len` + bytes | UTF-8, 8–128 bytes, no control characters |
| `token` | 73 bytes | opaque signed session token (see §4) |
| `avatar_ref` | `sha256[32]`, `u64 size` | `size` 1–327 680 (one rendition) |

## 3. New and changed packets

### 3.1 Client → hub (chat link)

| Type | Name | Body |
| ---: | ---- | ---- |
| `0x01` | `AUTH` | `name`, `u8 purpose` (0 chat, 1 data), `u8 method`, then the method's body |
| `0x0C` | `SET_PROFILE` | `short_text display_name`, `short_text status`, `bio` |
| `0x0D` | `SET_AVATAR` | `bool has_avatar`; if set: `sha256`, `u64 size` (1–2 MiB, an uploaded blob) |
| `0x0E` | `SIGN_OUT` | (empty) |

`AUTH` method bodies:

| Method | Value | Body | Purpose |
| ------ | ----: | ---- | ------- |
| `TOKEN` | 0 | `token` | chat or data |
| `LOGIN` | 1 | `password` | chat only |
| `REGISTER` | 2 | `password`, `bool has_legacy_token`, [`legacy_token[32]`] | chat only |

A data link (`purpose = 1`) with any method other than `TOKEN` is malformed.

### 3.2 Hub → client

| Type | Name | Body |
| ---: | ---- | ---- |
| `0x41` | `WELCOME` | `id user`, `bool has_token`, [`token`] (a new token after every LOGIN/REGISTER) |
| `0x4E` | `PROFILE` | `id user`, `u64 revision`, `short_text display_name`, `short_text status`, `bio`, `bool has_avatar`, [`avatar_ref small`, `avatar_ref large`] |

### 3.3 New error codes

| Code | Name | Client `ErrCode` | Meaning |
| ---: | ---- | ---------------- | ------- |
| 14 | `SESSION_EXPIRED` | `ERR_SESSION_EXPIRED` | Authentic token past its expiry |
| 15 | `BAD_IMAGE` | `ERR_UNSUPPORTED_FORMAT` | `SET_AVATAR` blob is not a picture the hub can decode |

Existing codes used by v5:

* `AUTH_FAILED`: wrong password, unknown account, or a bad, tampered or
  revoked token. All of these get the same answer.
* `NAME_TAKEN`: `REGISTER` for an existing name.
* `RATE_LIMITED`: the account is locked after repeated wrong passwords, or
  the hub-wide registration budget is used up.

A refused `AUTH` closes the connection. The transport does not retry.

## 4. Session tokens

```
version(1) | session_id(8) | user_id(8) | expires_ms(8) | secret(16) | mac(32)
```

* `mac` is HMAC-SHA-512/256 over the first 41 bytes, under a 32-byte key
  that only the hub knows (`crypto_auth`). Any changed bit fails before the
  database is touched.
* The hub stores `BLAKE2b(secret)` in its `sessions` row. Deleting the row
  (sign-out, or pruning when there are more than 20 sessions per user)
  revokes the token even though its mac is still valid.
* Tokens expire after 30 days (`HubConfig.session_ttl_ms`).
* The client treats tokens as opaque: it stores them in the OS keychain and
  sends them back unchanged.

## 5. Profiles

* `SET_PROFILE` replaces all three texts at once. The hub bumps the user's
  `revision` and sends `PROFILE` to every chat connection, the sender's
  included.
* `SET_AVATAR` (sent by the transport after the upload's `BLOB_PUT_DONE`)
  must name a blob the caller uploaded, with exactly that size: proof of
  possession. The hub decodes it on a worker thread, re-encodes 256 px and
  64 px PNGs, stores them as new blobs, bumps `revision` and broadcasts.
  `has_avatar = 0` removes the avatar.
* **Bootstrap**: after `USER` packets, the hub sends `PROFILE` for every
  user whose `revision > 1` (revision 1 is the empty profile of a new
  account). Then come channels, members and emotes.
* Clients apply a `PROFILE` only if its `revision` is newer than the one
  they hold, so a bootstrap copy never undoes a live change.
* Avatar blobs are visible to every authenticated user (`BLOB_GET`).

## 6. Limits summary

| Limit | Value |
| ----- | ----- |
| Password | 8–128 bytes UTF-8 |
| Display name / status / bio | 64 / 128 / 512 bytes |
| Avatar source upload | 2 MiB, 2048 px per side (checked before decoding) |
| Avatar renditions | 256 × 256 and 64 × 64 PNG, each ≤ 320 KiB |
| Session lifetime | 30 days |
| Sessions per user | 20 (oldest dropped) |
| Free wrong passwords | 5, then a lockout of 2 s that doubles, up to 15 min |
| New accounts, hub-wide | burst 10, then 2 per second |
