# Clack End-to-End Encryption Protocol (Part 9 — Cryptographic Identity & 1:1 DM E2EE)

Part 9 introduces zero-knowledge end-to-end encryption for 1:1 Direct Messages and
encrypted file attachments so the hub server (`clack_server`) only ever handles
opaque ciphertext, 192-bit nonces, and routing metadata—never plaintext messages,
original filenames, media dimensions, or file contents.

All cryptographic primitives are implemented strictly through `libsodium` with
zero custom crypto (`src/crypto/e2ee.h`, `src/crypto/e2ee.c`).

> **Part 10:** group channels are now end-to-end encrypted too, using Sender
> Keys distributed over the pairwise keys described here, and the local cache is
> encrypted at rest. See [sender_keys.md](sender_keys.md). The DM format below
> is unchanged.

---

## 1. Key Hierarchy

| Key / Secret | Primitive | Size | Lifetime & Storage |
| :--- | :--- | ---: | :--- |
| **Identity Signing Key (`ed25519_sk`/`pk`)** | Ed25519 | 64 B / 32 B | Long-term per account. Encrypted at rest; public key published to hub & TOFU-pinned by peers. |
| **Key-Exchange Key (`x25519_sk`/`pk`)** | X25519 | 32 B / 32 B | Long-term per account. Signed by `ed25519_sk` inside the published public key bundle. |
| **At-Rest Wrapping Secret (`wrap`)** | OS CSPRNG | 32 B | Stored in OS keychain (`app.clack.e2ee.wrap`, `kSecAttrAccessibleWhenUnlockedThisDeviceOnly`). |
| **At-Rest Key Encryption Key (`KEK`)** | Argon2id v1.3 (`crypto_pwhash`) | 32 B | Derived ephemerally on unlock (`OPSLIMIT_INTERACTIVE`, `MEMLIMIT_INTERACTIVE`, 16-byte random salt); wiped immediately after sealing/opening. |
| **1:1 Pairwise DM Key (`dm_key`)** | X25519 + BLAKE2b-256 | 32 B | Derived per DM channel from `(self_x25519_sk, peer_x25519_pk)` and canonically ordered participant identities; wiped immediately after seal/open. |
| **Per-File Attachment Key (`file_key`)** | `crypto_secretstream_xchacha20poly1305_keygen` | 32 B | Fresh random 256-bit key per uploaded DM file. Travels **only** inside the E2EE DM message payload. |

### At-Rest Identity Sealing (`E2EE_SEALED_IDENTITY_BYTES = 154`)

Private keys (`ed25519_sk || x25519_sk`, 96 bytes) are never stored in plaintext
on disk or in SQLite. They are sealed with Argon2id + XChaCha20-Poly1305:

```text
Offset  Len  Field
------  ---  ---------------------------------------------------------------
0        1   version (1)
1        1   kdf_cost (0 = INTERACTIVE, 1 = MIN [tests only])
2       16   argon2id_salt (OS CSPRNG)
18      24   aead_nonce (192-bit OS CSPRNG)
42     112   XChaCha20-Poly1305(key=KEK, nonce=aead_nonce,
               aad=bytes[0..17], plain=ed25519_sk || x25519_sk)
```

The sealed 154-byte blob is stored in the OS keychain (`app.clack.e2ee.identity`)
with an encrypted copy persisted in local SQLite `session.e2ee_sealed_identity`.
When `--no-keychain` is passed or no OS keychain is available, the identity stays
in memory only and is wiped with `sodium_memzero` on shutdown.

---

## 2. Key Directory, Signed Bundles & TOFU Pinning

### Signed Public Key Bundle (`E2eePublicBundle`, 128 bytes)

Every client publishes its public keys via `PACKET_PUBLISH_IDENTITY (0x14)`:

```text
ed25519_pk (32 B) || x25519_pk (32 B) || signature (64 B)
```

where:

```text
signature = Ed25519_Sign(ed25519_sk, "clack-e2ee-id-v1" || ed25519_pk || x25519_pk)
```

Both the hub server (`hub_handle_publish_identity`) and every receiving client
(`e2ee_bundle_verify`) reject all-zero keys and invalid signatures before storing
or trusting a bundle. The hub streams all stored bundles during connection
bootstrap (`BOOT_IDENTITIES`) and broadcasts updates live via
`PACKET_IDENTITY_KEY (0x54)`.

### MITM Key-Substitution Mitigation (TOFU)

A compromised server could attempt to substitute a recipient's public key with an
attacker-controlled key. To prevent silent MITM:

1. **First Contact (TOFU):** The first valid `E2eePublicBundle` received for a
   user is pinned in local SQLite (`users.e2ee_pinned_ed25519_pk`).
2. **Change Detection:** If a later `PACKET_IDENTITY_KEY` carries a different
   `ed25519_pk`, the client sets `e2ee_key_changed = true` **without overwriting
   the pin**, blocks outgoing E2EE sends to that peer, refuses to silently trust
   incoming frames, and displays an unmistakable red security warning banner
   above the DM feed (`E2eeKeyWarningBanner`).
3. **Explicit Acceptance:** The user must explicitly click **Accept New Key** in
   the DM warning banner, the peer's profile panel, or a single-member group
   channel notice to update the TOFU pin. Buffered Sender Keys are installed,
   locked messages received while the key change was unaccepted are decrypted
   and replace their placeholders in local storage and the feed (re-syncing
   from the hub across restarts or buffer overflow), and queued sends are
   flushed.
4. **Blocked Sends Say Why:** Until then, the DM and thread composers show the
   reason and keep the draft. Scheduled messages show it next to **Send Now**,
   and the Forward and Snippet dialogs stay open with it as their error.

---

## 3. Comparable 60-Digit Safety Numbers

The crypto layer (`e2ee_safety_number`) computes a 60-digit comparable Safety
Number formatted as 12 groups of 5 decimal digits. It is not shown in the client
UI: DMs have no right-hand info pane.

Participants `(user_a, ed25519_a)` and `(user_b, ed25519_b)` are ordered
canonically by lexicographic comparison of `ed25519_pk` (with `user_id` as
tie-breaker) so both peers always compute the exact same digest:

```text
digest[60] = BLAKE2b-480(
    "clack-safety-number-v1" ||
    le64(lo_uid) || lo_ed25519_pk ||
    le64(hi_uid) || hi_ed25519_pk
)
```

Each 5-byte slice is interpreted as a 40-bit unsigned integer modulo `100000`
and rendered zero-padded (`%05u`).

---

## 4. Pairwise 1:1 DM Encryption & AAD Binding

### Pairwise Session Key Derivation (`e2ee_derive_dm_key`)

1. Verify `e2ee_bundle_verify(peer_bundle)`.
2. Compute raw X25519 shared secret `dh = X25519(self.x25519_sk, peer.x25519_pk)`
   (`crypto_scalarmult_curve25519`, rejecting low-order points).
3. Order `(lo, hi)` canonically by `(user_id, ed25519_pk)`.
4. Derive the 256-bit channel-bound DM key:

```text
dm_key = BLAKE2b-256(
    key = dh,
    msg = "clack-dm-key-v1" || le64(channel_id) ||
          le64(lo_uid) || lo_ed25519_pk || lo_x25519_pk ||
          le64(hi_uid) || hi_ed25519_pk || hi_x25519_pk
)
```

5. Immediately zero `dh` with `sodium_memzero`.

### AAD Binding Format (`E2EE_AAD_BYTES = 43`)

Every DM frame binds its routing and ordering context as Associated
Authenticated Data (AAD):

```text
Offset  Len  Field
------  ---  -----------------------------------
0       11   Domain separator "clack-dm-v1"
11       8   channel_id    (uint64 LE)
19       8   sender_id     (uint64 LE)
27       8   sender_msg_id (uint64 LE, non-zero)
35       8   sender_ts_ms  (int64 LE)
```

On receipt, `channel_id` and `sender_id` are taken from the server-delivered
frame routing fields (`PACKET_E2EE_MESSAGE`), so the server cannot transplant a
ciphertext into another channel or spoof its author without breaking both the
Ed25519 signature and the Poly1305 tag.

### DM Wire Envelope (`E2EE_ENVELOPE_OVERHEAD = 122 bytes`)

```text
Offset  Len  Field
------  ---  -----------------------------------------------------------------
0        1   envelope_version (1)
1        1   envelope_flags (0)
2        8   sender_msg_id (uint64 LE, non-zero)
10       8   sender_ts_ms  (int64 LE)
18      24   nonce         (192-bit OS CSPRNG random nonce — zero nonce reuse)
42      64   ed25519_sig   (Ed25519_Sign(sender.ed25519_sk,
                            BLAKE2b-512("clack-dm-sig-v1" || AAD || nonce || ct)))
106   N+16   ct            (XChaCha20-Poly1305-IETF ciphertext + 16-byte tag)
```

Decryption (`e2ee_dm_open`) verifies the Ed25519 detached signature **before**
calling `crypto_aead_xchacha20poly1305_ietf_decrypt`.

### Replay Protection

A signature proves who wrote an envelope, not that it is new: a hostile hub could
deliver an old, valid envelope again under a new message id. After a DM envelope
opens successfully, the client computes

```text
replay_key = first 63 bits of BLAKE2b-256(
    "clack-dm-replay-v1" || le64(channel_id) || le64(author_id) || nonce
)
```

and looks it up in the record of every DM envelope it has accepted:

| Known key? | Hub message id | Result |
| :--- | :--- | :--- |
| No | any | Accepted and recorded |
| Yes | same as recorded | Accepted: ordinary re-delivery |
| Yes | different | **Dropped** as a replay (logged, not shown) |

The nonce is random per message and covered by the signature, so the hub cannot
change it. The record never expires and is stored in the encrypted client
database (`dm_replay`), so age and restarts do not matter.

Limits: messages received before client schema v14 are not in the record, so a
hub could replay each of those once. The hub can still withhold or delay messages.
Group channels do not use this record; their ratchet wipes each key after one use
([sender_keys.md §2](sender_keys.md#2-the-ratchet)).

### Inner Plaintext Payload (`E2eeDmPayload`)

```text
Offset  Len  Field
------  ---  ---------------------------------------------------------
0        1   payload_version (1)
1        1   payload_flags (bit 0 = has_encrypted_attachment)
2        2   text_len (uint16 LE, 0..8192)
4        L   UTF-8 message text
[if has_encrypted_attachment:]
  +0    32   file_key       (256-bit random symmetric key)
  +32   24   file_header    (192-bit secretstream header)
  +56   32   cipher_sha256  (SHA-256 of encrypted blob stored on hub)
  +88   32   plain_sha256   (SHA-256 of original plaintext file)
  +120   8   cipher_size    (uint64 LE)
  +128   8   plain_size     (uint64 LE)
  +136   1   kind           (AttachKind: FILE/IMAGE/AUDIO/VIDEO)
  +137   2   width          (uint16 LE)
  +139   2   height         (uint16 LE)
  +141   4   duration_ms    (uint32 LE)
  +145   1   name_len       (1..128)
  +146   M   original filename (UTF-8, never visible to server)
```

---

## 5. Encrypted File Attachment Lifecycle

1. **Client-Side Preparation (`src/media/worker.c`):**
   - Reads the local file, classifies media metadata (`kind`, `width`, `height`,
     `duration_ms`), computes `plain_sha256`, and caches the plaintext locally
     under `plain_sha256` so the sender views it immediately.
   - Generates a fresh 256-bit `file_key` and 24-byte `file_header` and encrypts
     the file in `64 KiB` chunks using `crypto_secretstream_xchacha20poly1305`
     with `TAG_FINAL` on the final chunk (rejecting truncation or trailing bytes).
   - Computes `cipher_sha256 = SHA-256(ciphertext_blob)`.
2. **Ciphertext Upload (`src/net/transfer.c`):**
   - Uploads the opaque encrypted blob over the dedicated data link under
     `cipher_sha256`. The hub verifies `cipher_sha256` and stores pure ciphertext.
   - Upon `PACKET_BLOB_PUT_DONE`, the client posts `PACKET_SEND_E2EE` carrying
     `has_blob = true`, `blob_sha256 = cipher_sha256`, `blob_size = cipher_size`,
     and the sealed `E2eeEnvelope` containing `file_key`, `file_header`,
     `plain_sha256`, and the real filename/metadata.
   - The hub checks `sdb_blob_owned` (proof of possession), records
     `channel_blobs(channel_id, cipher_sha256)` for peer download authorization,
     appends the opaque `PACKET_E2EE_MESSAGE` to its `SegmentLog` with
     `PROTO_FLAG_E2EE`, and fans out zero-copy.
3. **Receiver Download & Decryption:**
   - Recipient decrypts the DM envelope, verifying that the authenticated inner
     `cipher_sha256` / `cipher_size` match the outer blob reference.
   - Fetches `cipher_sha256` over the data link.
   - The media worker verifies `SHA-256(downloaded) == cipher_sha256`, decrypts
     using `(file_key, file_header)`, verifies `SHA-256(plaintext) == plain_sha256`,
     stores plaintext in the local `MediaCache` under `plain_sha256`, and renders
     inline thumbnails/playback transparently.

---

## 6. Wire Protocol v9 Additions

`PROTO_VERSION` is bumped to `9`:

| Opcode | Direction | Packet | Frame Flags |
| :---: | :---: | :--- | :--- |
| `0x14` | C → S | `PACKET_PUBLISH_IDENTITY` | `0x00` |
| `0x15` | C → S | `PACKET_SEND_E2EE` | `PROTO_FLAG_E2EE (0x01)` |
| `0x54` | S → C | `PACKET_IDENTITY_KEY` | `0x00` |
| `0x55` | S → C | `PACKET_E2EE_MESSAGE` | `PROTO_FLAG_E2EE (0x01)` |

---

### Wire Protocol v10 (Part 10)

`PROTO_VERSION` is `10`. It adds `LEAVE_CHANNEL 0x16`, `KICK 0x17`,
`SEND_SENDER_KEY 0x18`, `MEMBER_LEFT 0x56` and `SENDER_KEY 0x57`. Group
envelopes (version byte `0x10`) reuse `0x15` / `0x55`. Full details are in
[sender_keys.md §3](sender_keys.md#3-wire-formats).

---

## 7. Verification

- **Cryptographic Test Vectors (`tests/unit/test_e2ee.c`):**
  - RFC 7748 Section 6.1 X25519 key exchange & low-order point rejection.
  - RFC 9106 Argon2id v1.3 key stretching (cross-verified against OpenSSL 3).
  - IETF `draft-irtf-cfrg-xchacha` Section A.3.1 XChaCha20-Poly1305 AEAD vector.
- **Tamper Rejection (`tests/unit/test_e2ee.c`):**
  - Exhaustive single-bit flip across every bit of ciphertext, Poly1305 tag,
    192-bit nonce, AAD (`channel_id`, `sender_id`, `message_id`, `timestamp_ms`),
    and Ed25519 signature — 100% rejected.
- **Replay Rejection (`tests/integration/test_dm_replay.c`):**
  - Runs the client's real message handler: a replayed post or edit is dropped
    right away, after 100 other messages, and after a restart, while a normal
    re-delivery and a genuine message following a forgery still go through.
- **Zero-Knowledge Server Integration (`tests/integration/test_part9.c`):**
  - End-to-end 1:1 DM text + encrypted attachment exchange through a live `Hub`.
  - Binary scan of the hub's SQLite DB, WAL, append-only `.seg` files, and blob
    store confirming **zero occurrences** of plaintext message text, filenames,
    or file contents.
- **Plaintext Refusal (`tests/integration/test_no_plaintext.c`, `tests/integration/test_plain_client.c`):**
  - Hub refuses `PACKET_SEND_TEXT` and `PACKET_SEND_ATTACHMENT` from people in
    named channels, 1:1 DMs, and group DMs (`PROTO_ERR_FORBIDDEN`); only bot
    accounts may send unencrypted messages in named channels.
  - Desktop client drops incoming unencrypted `PACKET_MESSAGE` from non-bots or
    outside named channels.
