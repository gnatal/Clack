# Group E2EE (Sender Keys) & Local Encrypted Search — Part 10

This document covers what Part 10 added on top of the pairwise DM encryption from
Part 9 ([e2ee_protocol.md](e2ee_protocol.md)):

1. **Sender Keys** for group channels: a per-sender symmetric hash ratchet, with
   keys handed out pairwise to each member.
2. **Rotation on eviction**: when a member leaves or is kicked, every remaining
   sender starts a new epoch that the removed member never receives.
3. **Local storage at rest**: the client's SQLite cache is encrypted page by page
   through a custom VFS, keyed from the OS keychain.
4. **Client-side search**: an FTS5 index that lives inside the encrypted cache
   and is never sent to the hub.

Code: `src/crypto/sender_keys.{h,c}`, `src/ui/app/channels/app_group.c`, `src/db/crypt_vfs.c`,
`src/db/db_secure.c`, `src/db/db_search.c`, `src/ui/app/channels/app_search.c`, `server/features/channels/hub_group.c`.

---

## 1. Primitives

All primitives come from libsodium. Nothing here is custom crypto.

| Purpose | Primitive |
| :--- | :--- |
| Ratchet KDF | `crypto_generichash` (BLAKE2b-256), keyed with the chain key |
| Message AEAD | XChaCha20-Poly1305-IETF (random 192-bit nonce) |
| Authenticity | Ed25519 detached signature (sender's identity key from Part 9) |
| Distribution | Part 9 pairwise X25519 DM key → BLAKE2b subkey → Part 9 DM envelope |

Domain-separation strings (ASCII, no NUL):

| Constant | Value |
| :--- | :--- |
| `SK_MSG_DOMAIN` | `clack-sk-msg-v1` |
| `SK_CHAIN_DOMAIN` | `clack-sk-chain-v1` |
| `SK_DIST_DOMAIN` | `clack-skdm-key-v1` |
| `SK_AAD_DOMAIN` | `clack-grp-v1` |
| `SK_SIG_DOMAIN` | `clack-grp-sig-v1` |

## 2. The ratchet

A sender chain is `{ epoch: u32 (random, non-zero), iteration: u32, chain_key: 32 bytes }`.

```
message_key[i]  = BLAKE2b-256(key = chain_key[i], msg = "clack-sk-msg-v1")
chain_key[i+1]  = BLAKE2b-256(key = chain_key[i], msg = "clack-sk-chain-v1")
```

`sk_chain_next_key` derives the message key, steps the chain and **wipes the old
chain key** (`sodium_memzero`) in the same call. A captured chain key therefore
gives you message keys from that point on, but no earlier ones (forward secrecy
within an epoch). A chain stops at `iteration == UINT32_MAX` (`ERR_LIMIT_REACHED`);
the sender rotates long before that in practice.

### State machine (per channel, on each client)

```
                 ┌─────────────── first send in channel / stale recipients ─────────────┐
                 v                                                                       │
  (no chain) ─► OWN CHAIN (epoch E, recipients R) ──send──► iteration++ (key wiped) ───┘
                 │   │
                 │   └─ member not in R joins ──► seal SKDM(E, current iteration) to them, add to R
                 │
                 └─ MEMBER_LEFT(peer) / we kicked someone ──► drop chain ──► next send: new epoch E'
```

* **Own chain.** Created lazily on the first group send (`app_group_send_text`).
  It carries the list of user ids that already got this epoch's key.
* **Distribution.** Before sending, every current member missing from the
  recipient list gets an SKDM carrying the chain *at the current iteration*, so a
  late joiner can never derive keys for messages sent before they joined.
* **Skipped members.** A member with no published key, or whose key changed and
  was not accepted, gets no SKDM and cannot read the message. The send still goes
  out. The channel and thread composers and the scheduled list name these members
  and say why. They are included in the first send after they publish a key or you
  accept the new one; messages sent before that stay unreadable to them.
  Forwarding into such a channel asks you to choose it twice. The "no key yet"
  notice can be dismissed per channel; it returns when another member without a
  key joins. The "key changed" notice cannot be dismissed, only resolved.
* **Rotation triggers.** A new random epoch replaces the old chain when:
  * a member leaves or is kicked (`NET_EVT_MEMBER_LEFT`);
  * a peer's identity key changes (`NET_EVT_IDENTITY_KEY`) and that peer was
    already a recipient of the active epoch, so once their new key is accepted
    the next send distributes a fresh epoch sealed to their new X25519 key;
  * the recipient list holds a user who is no longer a member (stale);
  * the chain is missing (first use, or after the cache was rebuilt).
* **Reconnect.** A disconnect clears only the recipient lists, so we
  re-distribute the *same* epoch once we are back. We do not rotate on every
  reconnect, which would churn epochs and overrun the hub's 32-epoch mailbox.
* **Self echo.** We also keep a receiver copy of our own chain, so the hub's
  echo of our own messages (and backfill on another session) decrypts.
* **Receivers.** For each `(channel, sender, epoch)` we hold an `SkReceiver`.
  Up to `APP_GROUP_KEEP_EPOCHS = 32` epochs per sender are kept, matching the
  hub mailbox, so history from before a rotation is still readable.
* **Late key acceptance.** SKDMs that arrive while the sender's key change is
  still unaccepted (or before their first identity key / while linking a new
  device) are buffered in memory (`APP_GROUP_MAX_PENDING_KEYS = 256`) rather
  than dropped, and undecrypted envelopes are buffered alongside their locked
  placeholders (`APP_E2EE_MAX_PENDING_MSGS = 256`, capped at 1 MiB). Clicking
  **Accept New Key** (in the DM warning banner, the user's profile panel, or a
  single-user group channel notice) installs the buffered SKDMs and replays
  locked posts, attachments, edits, and deletes in ascending order, replacing
  placeholders in both SQLite (updating FTS5) and `MessageWindow`. Across a
  restart or buffer overflow, a filtered channel `SYNC` recovers locked
  placeholders from the hub's segment log without touching already-decrypted
  history.

Epoch ids (never keys) are logged on create, rotate, receive and drop to help
debugging.

### Out-of-order window

Group messages can arrive out of order (backfill pages, reconnect), so a
receiver keeps the keys it skipped:

| Rule | Value |
| :--- | :--- |
| Skipped keys cached per receiver | `SK_SKIPPED_WINDOW = 64` (ring; oldest is wiped on overflow) |
| Lifetime of a skipped key | `SK_SKIPPED_TTL_MS = 24 h`, purged on each access |
| Maximum forward jump | `SK_MAX_FORWARD_SKIP = 2000` iterations (reject beyond) |
| Reuse | A skipped key is wiped the moment it is used, so a replay finds nothing |

`sk_group_open` runs the ratchet on a **copy** of the receiver and commits it
only after the signature *and* the AEAD tag check out. A forged or corrupted
envelope therefore cannot move the chain forward or push real keys out of the
window.

Skipped keys stay in memory only. The chain head (`epoch`, `iteration`,
`chain_key`) is written to the encrypted cache (`sender_keys` table), and only
ever moves forward (`db_save_sender_key` upserts only when the iteration grows).

## 3. Wire formats

### Group message envelope (`SK_ENVELOPE_VERSION = 0x10`)

All integers are little-endian.

| Offset | Size | Field |
| :--- | :--- | :--- |
| 0 | 1 | version `0x10` |
| 1 | 1 | reserved, must be 0 |
| 2 | 4 | epoch |
| 6 | 4 | iteration |
| 10 | 8 | sender message id (non-zero) |
| 18 | 8 | sender timestamp (ms) |
| 26 | 24 | XChaCha20 nonce |
| 50 | 64 | Ed25519 signature |
| 114 | n+16 | ciphertext + Poly1305 tag |

* **AAD** (52 bytes): `"clack-grp-v1" ‖ channel_id u64 ‖ sender_id u64 ‖ epoch u32 ‖ iteration u32 ‖ msg_id u64 ‖ ts u64`.
  `channel_id` and `sender_id` come from the **hub's routing fields**, not the
  envelope, so the hub cannot replay a message into another channel or pass it
  off as coming from another user.
* **Signature**: Ed25519 over `BLAKE2b-512("clack-grp-sig-v1" ‖ AAD ‖ nonce ‖ ciphertext)`.
  Holding a chain key lets you *read* a sender's messages, but not *forge* them.
  Verification happens before any ratchet work.
* Maximum size: `SK_MAX_ENVELOPE_BYTES = 130 + E2EE_MAX_INNER_PAYLOAD`. The inner
  plaintext is the same tagged payload used for DMs (text or attachment reference).

### Sender Key Distribution Message (SKDM)

Plaintext (41 bytes): `version 0x01 ‖ epoch u32 ‖ iteration u32 ‖ chain_key[32]`.

It is sealed with the Part 9 DM envelope (signed, channel and sender bound in
AAD) under a key specific to this purpose:

```
pair_key = e2ee_derive_dm_key(self, peer, channel_id)          # Part 9 derivation
dist_key = BLAKE2b-256(key = pair_key, msg = "clack-skdm-key-v1")
```

so an SKDM key can never decrypt a DM, and the reverse fails too. Sealed size is
`SK_DIST_SEALED_BYTES` (163 bytes). On open, the epoch inside must equal the
epoch the hub put in the outer packet.

### Protocol v10 packets

`PROTO_VERSION` is `10`. Group envelopes travel in the existing Part 9 packets
(`SEND_E2EE 0x15` / `E2EE_MESSAGE 0x55`). The client tells a group envelope
from a DM envelope by the channel type, and the version byte (`0x10`) guards
against confusing the two. New packets:

| Op | Direction | Payload |
| :--- | :--- | :--- |
| `LEAVE_CHANNEL 0x16` | C→S | channel_id |
| `KICK 0x17` | C→S | channel_id, user_id (creator only) |
| `SEND_SENDER_KEY 0x18` | C→S | channel_id, recipient_id, epoch, sealed SKDM (≤ 512 B) |
| `MEMBER_LEFT 0x56` | S→C | channel_id, user_id, by_user_id (0 = left on their own) |
| `SENDER_KEY 0x57` | S→C | channel_id, sender_id, epoch, sealed SKDM |

Leaving or kicking is refused for DMs and `#general`. SKDMs are rate-limited
on the hub (burst 512, 64/s).

## 4. Hub role (mailbox only)

The hub never sees a chain key. It keeps a `sender_key_dist` mailbox
(schema v9) keyed by `(channel, sender, recipient, epoch)`. It holds the last
`HUB_SENDER_KEY_KEEP_EPOCHS = 32` epochs per (channel, sender, recipient), and
only delivers to users who are still members.

On login the bootstrap order is **SENDER_KEYS → channels → backfill**
(`BOOT_SENDER_KEYS`). That way the keys are in place before any group message
reaches the client, and history decrypts on the first pass rather than staying
as "can't decrypt yet" placeholders.

### Plaintext refusal (hub & client)

The hub refuses unencrypted `SEND_TEXT` and `SEND_ATTACHMENT` from people
(`!is_bot`) in every channel (named channels, DMs, and group DMs) with
`PROTO_ERR_FORBIDDEN` before touching rate limits or the segment log. Only bot
accounts (`is_bot`) may post unencrypted messages or attachments, and only in
named channels ([bots.md](bots.md)).

As defense in depth against an outdated or hostile hub, the desktop client
(`app_on_message`) also drops any incoming unencrypted `PACKET_MESSAGE` unless
its author is a known bot in a named channel, and `app_media_send_staged` fails
closed instead of falling back to unencrypted `SEND_ATTACHMENT`. `clack_loadgen`
generates per-account E2EE identities, distributes Sender Keys, and posts
encrypted `SEND_E2EE` group envelopes.

Verified end to end by `tests/integration/test_no_plaintext.c` (hub refusal,
bot exception, and `clack_loadgen` decryption with zero plaintext on hub disk)
and `tests/integration/test_plain_client.c` (client refusal).

## 5. Eviction / rotation flow

```
 creator            hub                      remaining member B         removed member M
    │  KICK(ch, M)   │                              │                          │
    ├───────────────►│ delete membership, mailbox   │                          │
    │                │ rows addressed to M          │                          │
    │◄─ MEMBER_LEFT ─┼─────── MEMBER_LEFT ─────────►│───── MEMBER_LEFT ───────►│
    │ drop M's rx,   │                              │ drop M's rx, reset own   │ delete channel,
    │ reset own chain│                              │ chain                    │ keys, messages
    │                │                              │                          │ locally
    │ next send: new epoch E', SKDM to members only (M excluded)               │
    ├─ SEND_SENDER_KEY(B, E') ─►│── SENDER_KEY ────►│                          │
    ├─ SEND_TEXT(env@E') ──────►│── NEW_MESSAGE ───►│ decrypts                 │ never receives;
    │                           │                   │                          │ old chain at E
    │                           │                   │                          │ cannot open E'
```

The removed member's old chain key cannot open anything at the new epoch,
because E' is fresh randomness that was never sealed to them. The test
`tests/unit/test_sender_keys.c: test_removed_member_cannot_decrypt`
checks this at the crypto layer, and `tests/integration/test_part10.c` checks
it end to end (alice, bob and carol; carol is kicked; the hub stores no plaintext).

What rotation does **not** fix: messages M already received before removal stay
readable to M. That is inherent to any group scheme.

## 6. Local storage at rest (encrypting VFS)

`src/db/crypt_vfs.c` wraps the default SQLite VFS and seals each page.

* **Page format.** The page size is 4096 bytes. Each page reserves 40 bytes
  (`PRAGMA`/`FCNTL_RESERVE_BYTES`) for a 24-byte nonce and a 16-byte tag, sealed with
  XChaCha20-Poly1305 (via `page_cipher`, `src/crypto/page_cipher.c`). The `db/`
  module never links libsodium. It is handed a `DbCipher` of seal/open function
  pointers, which keeps the module dependency rules.
* **AAD.** `kind ‖ file offset u64`, where kind is `'D'` (main), `'W'` (WAL) or
  `'J'` (rollback journal). A page cannot be moved to another offset or another
  file without the tag failing.
* **WAL.** The 32-byte file header and the 24-byte frame headers stay plaintext,
  because SQLite needs them to recover. Frame page data is sealed. If a frame fails
  to decrypt during recovery, it reads as zeros, its checksum fails, and recovery
  stops at that frame, just as it would after a torn write.
* **Temp files** (sorters, temp tables) are kept on the heap, capped at 512 MiB, and
  never touch disk. Super-journals are refused.
* **Integrity.** A page that fails to authenticate returns `SQLITE_NOTADB`, which
  maps to `ERR_CRYPTO`. Page 1 is also checked after decryption: magic,
  page size 4096 and reserve 40.

### Key management

* A random 32-byte master key is stored in the OS keychain under service
  `app.clack.db`, account `user@host:port`. It is created on first use.
  `page_cipher_derive` turns it into the page key. The key is never logged and is
  wiped at shutdown after the store thread stops.
* `--no-keychain` uses a random key for that session only. The cache cannot be
  read on the next launch, so it is deleted and rebuilt from the hub.
* With a wrong or missing key, or a corrupted file, opening returns `ERR_CRYPTO`.
  The client deletes the cache (`db_delete_files`) and resyncs. The cache is
  disposable; the hub is the source of truth for ciphertext.
* **Migration.** A pre-Part-10 plaintext cache is copied with
  `VACUUM INTO 'file:<path>.enc-tmp?vfs=clack-crypt-…'` (after setting the
  reserve bytes on the source). The copy is then renamed over the original.

### Older copies of the file

Page encryption proves that a page is ours, not that it is recent. Putting back an
older copy of the file would undo message deletions, forget which DM envelopes were
already accepted, return to older sender chains and contact keys, and queue old unsent
messages again. So each start checks the file's age.

* **Two counters.** The `rollback_guard` table holds a generation number. The keychain
  holds the last recorded one under service `app.clack.db.generation`, account
  `user@host:port#<hash of the file path>`, so files opened with `--db` never affect each
  other.
* **When it rises.** On every open and every normal close, by `db_advance_generation`. The
  database is written first, with a full disk sync, and the keychain second. A crash or
  power loss in between leaves the file ahead of the keychain, which is accepted. It
  cannot leave the file behind, so an ordinary crash is not mistaken for a rollback.
* **The check.** A file whose generation is below the keychain's is an older copy. So is a
  plaintext file once a generation is recorded, because anyone could have written it.
  Copies made before this feature have generation 0 and are caught the same way.
* **What happens.** The older file is renamed to `<path>.older-copy` (one is kept, still
  encrypted), a new cache is filled from the hub, and a banner explains it. Drafts, unsent
  messages and other data kept only on the device are not restored. The pinned server and
  contact keys are learned again, as on a new device.
* **Keychain errors.** If the recorded generation cannot be read, the account does not
  open, as with the database key. If it cannot be written, the client logs a warning and
  goes on. With `--no-keychain` there is nothing to check: the cache starts empty.

### Known limitations

* WAL frame headers carry plaintext checksums and page numbers. The WAL exists only
  while the app runs and is checkpointed on close.
* Rollback detection does not cover a copy that is made and restored within one session
  that ended in a crash or a kill, before the next start: the counter did not change.
* Deleting the database is not reported: the client starts with an empty cache. Deleting
  the keychain entry turns off the check for the next start, and so does moving the file to
  another path. Someone who can restore both the file and the keychain is not detected.
* Plaintext blocks of a migrated legacy file are unlinked, not shredded.
* A malicious hub can replay old SKDMs or envelopes, or drop them. It cannot
  forge them (signatures) or read them. A replayed SKDM for an epoch we already
  hold is ignored, and a replayed message cannot reuse a consumed message key.

## 7. Client-side search

* **Index.** `messages_fts` is an external-content FTS5 table over
  `messages.body`. It uses `tokenize = 'unicode61 remove_diacritics 2'` and
  `prefix = '2 3'`, is kept in sync by INSERT/UPDATE/DELETE triggers, and is
  rebuilt once during the v8 migration. It holds **decrypted** text, so it sits
  inside the encrypted cache and is never sent anywhere.
* **Query building.** User input (≤ 256 bytes, UTF-8 validated) is split into
  words. Each word is quoted, with embedded `"` doubled, and the last word gets
  `*` for search-as-you-type. The result is bound as a parameter to
  `messages_fts MATCH ?`, so FTS syntax in user input is treated as literal text.
  Results are ordered newest first, at most 200 (`DB_SEARCH_MAX_RESULTS`).
* **Threading.** Queries run on the store thread as a page request (`store_request_search_ex`). The UI
  re-queries only when the text actually changes.
* **UI.** Press Cmd/Ctrl+F or use the header's *Search* button. Up and Down
  select a result; Enter or a click jumps to the message (the window is reloaded
  around its id).
* **Benchmark.** `tests/unit/test_bench_search.c` loads 100 000 messages and
  times prefix and multi-word queries. The roadmap budget is < 15 ms. Measured
  median ≈ 1 ms in a Debug build with ASan and UBSan on an Apple Silicon laptop.
