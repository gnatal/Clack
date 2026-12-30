# Accounts, Sessions and Profiles (Part 5)

This document covers how a person proves who they are, where their session
lives on their computer, how the client knows it is talking to the right
hub, and how profile pictures are cached. Wire formats are in
[`protocol_v5.md`](protocol_v5.md). Table layouts are in
[`db_schema.md`](db_schema.md).

| Piece | Code |
| ----- | ---- |
| Hashing, tokens, identity signatures | `src/crypto/auth.c` (libsodium only) |
| OS keychain | `src/crypto/keychain_macos.c` (Security framework), `keychain_linux.c` (Secret Service), `keychain_win32.c` (Credential Manager), `keychain_none.c` (stub) |
| Client sign-in flow | `src/ui/app/account/app_auth.c` |
| Credentials on the wire, pinning | `src/net/transport.c`, `src/net/link.c` |
| Hub accounts and sessions | `server/features/auth/hub_auth.c`, `server/features/auth/db_sessions.c`, `server/features/account/db_users.c` |
| Hub password and image work | `server/hub/hub_worker.c` (2 threads) |
| Profiles and avatars | `server/features/account/hub_profile.c`, `src/ui/app/account/app_profile.c`, `src/media/avatar.c` |

## 1. Auth lifecycle

```
  start ──► last-account file? ──no──► welcome screen (server, name, password)
               │ yes                          │ Sign in / Create an account /
               ▼                              │ Forgot password? (reset code)
        token in keychain? ──no──► welcome screen, server and name filled in
               │ yes                          │
               ▼                              ▼ AUTH LOGIN / REGISTER / RESET
        chats open at once,          hub worker: Argon2id ──► WELCOME + token
        AUTH TOKEN in background              │
               │                              ▼
               ├──► WELCOME (+ refreshed token when past half its life)
               │         token ──► OS keychain ("app.clack.session", "user@host:port")
               │         account ──► last-account file
               │
   refused (AUTH_FAILED / SESSION_EXPIRED) ──► token deleted, welcome screen
   "Sign out" ──► hub deletes the session row, closes its connections;
                  client deletes the keychain item, welcome screen
```

### Welcome screen and the last account

* With no account to open, Clack starts on a full-window welcome screen
  (`src/ui/components/dialogs/welcome.c`): a presentation panel and a card with the
  server, user name and password, a **Forgot password?** link and a
  **Create an account** link. Nothing of the chat UI is built behind it.
* **Use single sign-on** signs in through the web browser, on servers set up
  for it (`src/ui/app/account/app_sso.c`, `src/net/sso_flow.c`); see
  `documentation/enterprise_self_hosting.md`, section 8.
* The account that last signed in is remembered in `last-account` in the
  user data directory (`src/ui/model/settings/account_file.c`): the user name and
  `host:port` on two lines. Neither is secret; the token stays in the
  keychain. The file is read as untrusted input, size-capped at 512 bytes
  and validated like `--name` and `--server`, and written to a temporary
  file that is then renamed.
* With that file and a stored token, the app opens straight into the chats
  (channels and DMs from the local history) and signs in in the background.
* Typing another server or name on the welcome screen opens that account's
  own local history file. If a first sign-in to it fails or is cancelled,
  the files it created are removed again, so mistyped names leave nothing
  behind.

### Keep, refresh, revoke

* **Keep**: the token lives in the OS keychain (below), never in a file.
* **Refresh**: a token past half its lifetime is renewed when used; the
  hub replaces the secret and expiry of the same session row and sends the
  new token in `WELCOME` (`protocol_v6.md` §4.2). The old token stops
  working immediately.
* **Revoke**: *Sign out* deletes the session on the hub, closes its
  connections and deletes the keychain item. A password reset revokes
  every session of the account.

### Password reset

There is no e-mail on a Clack hub, so codes come from its operator:

```sh
clack_server --db clack-server.db --reset-code alice
# Reset code for alice (valid 1 hour, single use): 7DRHS-RW4Y0-KWN3P-EG4Z8
```

This works while the hub is running (SQLite WAL, 1 s busy timeout). The
user chooses **Forgot password?**, types the code (case, dashes and spaces
do not matter) and a new password twice. The hub keeps only
`BLAKE2b(code)`, one code per account. A new code replaces the old one. A
wrong code counts toward the lockout. A correct one sets the password and
signs out every other device. Wire details: `protocol_v6.md` §4.1.

### Passwords

* The hub stores only Argon2id strings (`crypto_pwhash_str_alg`,
  `ARGON2ID13`, libsodium's "interactive" limits: 64 MiB, 2 passes). Each
  hash has its own random salt and carries its own cost parameters.
* Hashing and verifying run on the hub's worker threads, so a login never
  blocks the poll loop. While its job runs, the connection is not read from
  (no `POLLIN`), and the auth deadline does not apply to it.
* The answer for "no such account" is the same as for "wrong password"
  (`AUTH_FAILED`). It is not hidden from timing (an unknown name is refused
  without hashing), and `REGISTER` with a taken name answers `NAME_TAKEN`:
  user names are not secret. They show in every channel's member list.
* **Lockout**: 5 wrong passwords in a row are free. Each further one locks
  the account (whichever connection it comes from) for 2 s, doubling up to
  15 minutes. While locked, even the right password gets `RATE_LIMITED`. A
  successful sign-in resets the counter.
* **Registration** is throttled hub-wide (burst 10, 2 per second;
  `--register-burst` / `--register-per-sec`). Each Argon2id hash costs
  64 MiB.
* On the client, the typed password exists only in the dialog's text field,
  which is wiped when it is submitted, and in the transport's credentials.
  The transport wipes those after `WELCOME` or a refusal. It is never
  logged, never written to disk, and never put on the clipboard (copy and
  cut are disabled in the masked field).

### Session tokens

* A token is 73 bytes: version, session id, user id, expiry, a 16-byte
  secret, and an HMAC-SHA-512/256 under the hub's token key. Layout:
  `protocol_v5.md` §4.
* The hub checks the mac first (tampering is rejected without a database
  read), then the expiry (`SESSION_EXPIRED`), then that a `sessions` row
  exists whose `BLAKE2b(secret)` matches (`AUTH_FAILED` if it was revoked).
* Tokens last 30 days from their last refresh. A user keeps at most 20 sessions; signing in on a
  21st device drops the oldest. Expired rows are pruned when the hub starts.
* **Sign-out** deletes the session row and closes every connection, chat or
  data, that authenticated with it. Other sessions of the same user keep
  working.
* The hub's token key and identity key live in its own database
  (`hub_meta`), created on first start. Protect `hub.db` like a private
  key: anyone who holds it can mint tokens for that hub. It never holds
  passwords or usable tokens.

### Token storage on the client (OS keychain)

* On macOS the token is a generic-password item: service
  `app.clack.session`, account `user@host:port`, accessibility
  `kSecAttrAccessibleWhenUnlockedThisDeviceOnly`. So it is not included in
  backups or synced to other devices, and it cannot be read while the Mac
  is locked.
* The local SQLite file holds **no** session token. The `session` row keeps
  only the account name, server, user id, the pinned hub identity and,
  until it has been used once, a pre-v5 token (§3).
* On Linux it is stored through the Secret Service (libsecret), and on
  Windows in the Credential Manager.
* Without a keychain (no Secret Service, or `--no-keychain`), the token,
  local database key and E2EE identity stay in memory for the current run
  only. The password is asked for at every start, every launch starts with
  an empty local cache, and the welcome screen and Account settings say so.
  Secrets are never written to a config file in plaintext.

## 2. Hub identity pinning

The encrypted link (X25519 + ChaCha20-Poly1305) protects against
eavesdroppers. Without pinning, it does not protect against someone who
answers in the hub's place. v5 closes that gap:

1. Every hub has a long-term Ed25519 identity key. It signs each
   connection's ephemeral key-exchange key in its hello.
2. The client link verifies the signature before anything else. A
   man-in-the-middle cannot produce it for his own key-exchange key.
3. On the first contact, the transport reports the identity
   (`NET_EVT_SECURED.is_new_identity`), and the app pins it in the local
   database (trust on first use). The sign-in dialog shows its fingerprint:
   8 groups of 4 hex digits.
4. Later connections must present the same identity. On both the chat and
   the data link, a different key stops the transport with
   `ERR_IDENTITY_CHANGED` before any token or password is sent. The app
   does not retry. It says why on the sign-in screen or, when the chats are
   open, in a red banner above the centre pane that stays until the next
   connection attempt.
5. If the operator really reinstalled the hub, start the client once with
   `--forget-hub-key`. The next identity is pinned again.

Compare the fingerprint out of band (ask the operator) on first contact to
rule out a man-in-the-middle on that very first connection.

## 3. Accounts from before Part 5

Pre-v5 hubs gave each name a 32-byte random token and no password. Those
accounts carry over:

* The hub keeps the old `token_hash` of each such account. A `REGISTER`
  that names the account and carries the matching **legacy token** sets the
  account's first password and signs it in. The same user id, channels and
  history are kept.
* The client still has the legacy token in its local `session` row. If
  there is no keychain token, the dialog opens in "create" mode, and the
  legacy token is sent with the new password. After the first v5 `WELCOME`,
  the legacy token is cleared from the file.
* An account that already has a password cannot be claimed this way
  (`AUTH_FAILED`). A token-only `AUTH` with a 32-byte legacy token is no
  longer accepted.

## 4. Profiles

* **Fields**: display name (≤ 64 bytes), status (≤ 128) and bio (≤ 512,
  may contain newlines). All are UTF-8 with no control or bidirectional
  override characters (`core/profile.c`). The same check runs in the UI,
  in the encoder, in the decoder, on the hub and when rows are read back.
* The **user name** (`@alice`, ASCII) stays the identity. A display name is
  never used to identify anyone. The feed shows `@name` next to any display
  name, so "Alice" cannot pose as `@admin`.
* Every change bumps a per-user **revision**. Clients (in memory and in the
  local database) apply a profile only when its revision is newer, so a
  late bootstrap copy can never undo a live change.
* Edit with the profile dialog: click your name at the bottom of the
  sidebar, or press Cmd/Ctrl+, . It has name, status and bio fields (Tab
  moves between them), a 96 pt circular preview, "Upload photo...",
  "Remove photo" and "Sign out". "Save" sends only what changed.

## 5. Avatars

### Upload and normalization

```
client (worker)                       hub (worker)
 pick file (≤ 20 MB, ≤ 8192 px)        blob from the uploader only (proof of possession)
 sniff + probe dims before decode      ≤ 2 MiB, ≤ 2048 px, still images only
 preview ≤ 1024 px, user pans + zooms  decode → center crop → 256 px and 64 px
 Save: square crop, 512 px
 re-encode PNG "avatar.png"   ──────►  re-encode PNG (fresh pixels, nothing else)
 upload, dialog closes                 store both as blobs, bump revision, broadcast PROFILE
```

* **Metadata is stripped twice.** Both ends re-encode from decoded pixels.
  EXIF (GPS position, camera serial, ...), XMP, ICC profiles and text
  chunks never survive. `test_media_decode` splices an EXIF segment into a
  JPEG, and `test_hub` puts a text chunk into a PNG; both check that the
  renditions do not contain the bytes.
* One consequence: EXIF orientation is dropped too. A phone photo that
  relies on the orientation tag may come out rotated. Rotate it before
  uploading.
* **Crop editor.** After a photo is picked, the Profile tab shows it in a
  square with everything outside the avatar circle dimmed. Drag to pan;
  scroll over it, use the slider or press - / + to zoom from 1x to 4x.
  Nothing is cropped while editing: the GPU draws part of one preview
  texture. "Save" sends the picked bytes and the `AvatarCrop` to a worker
  and uploads when the crop is ready. The preview and the worker both use
  `core/avatar_crop`, so the uploaded square is the one shown.
* The hub never trusts the client's crop. It decodes the upload as hostile
  input (dimension caps before any pixel buffer, same FFmpeg sandbox as
  attachments). Anything that is not a still picture gets `BAD_IMAGE`.
* When an avatar is replaced or removed, the old renditions are deleted,
  and so is the uploaded source, unless a message, emote or another avatar
  still refers to the same blob.

### Caching and invalidation

The cache key is the content digest, never the user:

* `PROFILE` carries the SHA-256 and size of both renditions. The client
  keeps decoded textures in an `AvatarTable` keyed by digest
  (`ui/model/tables/avatar_table.c`). It keeps the PNG files in the media disk cache
  under their hex digest (`<db>-media/`), never under a name from the
  network.
* When an avatar is drawn (feed headers, member list, sidebar, dialog), the
  client looks up its digest: texture ready → draw it. Otherwise a
  `LOAD_AVATAR` job reads the disk cache. On a miss, it sends `FETCH_BLOB`,
  then a `STORE_AVATAR` job verifies the digest, caches the file and
  decodes it (cropped square, circle-masked).
* **Invalidation is automatic.** When A changes avatar, B receives a
  `PROFILE` with new digests. Every place that draws A, including past
  messages (headers look the author up at draw time) and the member list,
  asks for the new digest on the next frame. The old texture is no longer
  drawn and is eventually recycled.
* **No redundant downloads.** A profile change that keeps the picture
  (name or status only) carries the same digests, which are already
  cached. Two users with the same picture share one entry. Digests that
  have been downloaded once are read from disk on later runs.
* Until a picture loads, or for users without one, a colored circle shows
  the first letter of the `@name`. The color comes from the user id.

## 6. Command-line switches (client)

| Switch | Effect |
| ------ | ------ |
| (no `--name`) | Open the last account that signed in, or the welcome screen |
| `--name` / `--server` | Open this account (the welcome screen asks for the password if there is no token) |
| `--data-dir <dir>` | Where local histories and `last-account` live (default: the OS app-data folder) |
| `--no-keychain` | Do not use the OS keychain: keep session and keys in memory only (asks for password and starts with an empty local cache every launch) |
| `--forget-hub-key` | Forget the pinned hub identity once (after a confirmed reinstall) |

Hub: `--register-burst N`, `--register-per-sec N` (registration budget),
`--reset-code <name>` (print a one-time password reset code and exit).

## 7. Tests

| Property | Test |
| -------- | ---- |
| Argon2id round trip, salts differ, damaged hash fails closed | `test_auth` |
| Any flipped bit in a token is rejected; another hub's key rejects it; expiry is enforced and cannot be edited | `test_auth` |
| Hello signature binds the key-exchange key; fingerprints | `test_auth` |
| Register, duplicate name, wrong password = unknown account, fresh token per login, forged token | `test_hub` (`test_register_and_login`) |
| Lockout after repeated wrong passwords, then recovery | `test_hub` (`test_login_lockout`) |
| Tampered and expired tokens refused end to end | `test_hub` (`test_tokens_tampered_and_expired`) |
| Sign-out closes the session's connections and revokes the token, other sessions survive | `test_hub` (`test_sign_out_revokes_session`) |
| Refresh past half-life: new token, old one refused, new expiry outlives the old | `test_hub` (`test_token_refresh_slides_expiry`) |
| Reset code: unknown user, wrong code, single use, all sessions revoked, old password refused | `test_hub` (`test_password_reset_with_code`) |
| `RESET` encoding and decoder rejects; code normalization | `test_protocol`, `test_str` |
| `last-account` parsing, size cap, atomic save, history paths | `test_account_file` |
| Pinned identity: same hub accepted, impostor refused, no retry | `test_hub` (`test_hub_identity_is_pinned`) |
| Profiles reach everyone, live and in the bootstrap | `test_hub` (`test_profiles_reach_everyone`) |
| New avatar = new digests, unchanged avatar keeps its digests, old renditions deleted, junk refused, metadata stripped, 64/256 px | `test_hub` (`test_avatar_cache_invalidation`) |
| Same digest = same texture entry; LRU recycling | `test_avatar_table` |
| Revisions only move forward; change flags | `test_directory`, `test_db` |
| Keychain save / load / replace / delete | `test_keychain` (skipped without a keychain) |
| EXIF stripped, refusals, circle mask, crop region picks the right pixels | `test_media_decode` |
| Crop geometry: pan, zoom about the center, bad values stay inside the photo | `test_avatar_crop` |
| Crop editor: drag, wheel, slider, buttons, save, abandoned crop | `test_clicks` (`check_avatar_crop_editor`) |
