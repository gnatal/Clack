# Clack Database Schemas (Parts 1–10)

There are two SQLite databases. The **hub's** database is the source of truth.
Each **client** keeps a local cache, so history shows instantly at startup and
works offline.

Both are accessed only through prepared statements with bound parameters
(`sqlite3_prepare_v2` + `sqlite3_bind_*`). Neither builds SQL from strings.
Both files are created with mode 0600. Every row read back is validated
again (name alphabet, UTF-8, length limits), because a file on disk is
treated as untrusted input.

## 1. Hub: `server/storage/server_db.c` (`user_version = 1`)

```
┌──────────────────────┐        ┌──────────────────────────┐
│ users                │        │ channels                 │
├──────────────────────┤        ├──────────────────────────┤
│ id   PK AUTOINCREMENT│◀──┐    │ id   PK AUTOINCREMENT    │
│ name TEXT UNIQUE     │   ├────│ created_by → users.id    │
│ token_hash BLOB(32)  │   │    │ name TEXT UNIQUE         │
│ created_at_ms        │   │    │ created_at_ms            │
└──────────────────────┘   │    └──────────────────────────┘
          ▲                │                 ▲
          │   ┌────────────┴──────────────┐  │
          ├───│ channel_members           │──┤
          │   ├───────────────────────────┤  │
          │   │ channel_id → channels.id  │  │
          │   │ user_id    → users.id     │  │
          │   │ joined_at_ms              │  │
          │   │ PK (channel_id, user_id)  │  │
          │   └───────────────────────────┘  │
          │   ┌───────────────────────────┐  │
          └───│ messages                  │──┘
              ├───────────────────────────┤
              │ id   PK AUTOINCREMENT     │   ← the global message order
              │ channel_id → channels.id  │
              │ author_id  → users.id     │
              │ body TEXT (≤ 8192 bytes)  │
              │ sent_at_ms (hub clock)    │
              └───────────────────────────┘
              INDEX messages_by_channel (channel_id, id)
```

* **`AUTOINCREMENT`** guarantees that ids are never reused, even after the
  newest row is deleted. Clients rely on ids only ever increasing per channel.
* **`token_hash`** is `BLAKE2b-256` of the session token, keyed with
  `"clack-token-hash-v1"`. The token itself is never stored.
* **`messages_by_channel`** serves SYNC: `WHERE channel_id = ? AND id > ?
  ORDER BY id LIMIT ?` is one index range scan.
* `channels.created_by` may be NULL: the hub creates `#general` itself.

### Part 3 additions (`user_version = 2`)

```
messages + att_sha BLOB(32), att_size, att_kind, att_width, att_height,
           att_duration_ms, att_name          (all NULL for text-only messages)
INDEX messages_by_blob (att_sha) WHERE att_sha IS NOT NULL

┌───────────────────────┐      ┌─────────────────────────────┐
│ blobs                 │      │ blob_owners                 │
├───────────────────────┤      ├─────────────────────────────┤
│ sha BLOB(32) PK       │◀─────│ sha                         │
│ size                  │      │ user_id → users.id          │
│ created_at_ms         │      │ PK (sha, user_id)           │
└───────────────────────┘      └─────────────────────────────┘
```

* **`blob_owners`** records who has *uploaded* each blob. `SEND_ATTACHMENT`
  is accepted only for a blob the sender owns with exactly the announced
  size (proof of possession, [`protocol_v3.md`](protocol_v3.md)).
* **`messages_by_blob`** answers "may this user download this blob?": the
  user owns it, or a message carrying it is in a channel they belong to.
* The file bytes are not in SQLite: they live in the blob directory as
  `<hex digest>` ([`media_pipeline.md`](media_pipeline.md)).
* Attachment columns are re-validated on read (name rules, kind, size and
  dimension caps); an invalid row is skipped, not sent.
* The v1 → v2 migration adds the columns and tables in one transaction.

### Part 4 additions (`user_version = 3`)

```
emotes     id PK AUTOINCREMENT, name TEXT UNIQUE, sha → blobs(sha), size,
           creator_id → users(id), created_at_ms
           INDEX emotes_by_sha (sha)
reactions  message_id, user_id, name, channel_id, is_active, seq UNIQUE
           PK (message_id, user_id, name)  WITHOUT ROWID
           INDEX reactions_by_channel_seq (channel_id, seq)
```

* **One row per (message, user, name)**, holding the latest state. A
  removal keeps the row with `is_active = 0` and a new `seq`, so a client
  that syncs later learns about it.
* **`seq`** is hub-wide and strictly increasing; the hub keeps its maximum in
  memory. Backfill is a range scan on `reactions_by_channel_seq`.
* The 20-names cap is one query: `COUNT(DISTINCT name)` over active rows,
  plus whether the name is already among them.
* Blob visibility now also allows any blob registered as an emote
  (`EXISTS (SELECT 1 FROM emotes WHERE sha = ?)`).

### Part 5 additions (`user_version = 4`)

```
users      + password_hash TEXT (Argon2id string; NULL for a pre-v5 account
             not yet claimed), display_name, status, bio TEXT NOT NULL DEFAULT '',
             profile_rev INTEGER NOT NULL DEFAULT 1,
             avatar_small_sha / avatar_large_sha → blobs(sha), avatar_*_size
sessions   id PK AUTOINCREMENT, user_id → users(id), secret_hash BLOB(32),
           created_at_ms, expires_at_ms
           INDEX sessions_by_user (user_id, id)
hub_meta   key TEXT PK, value BLOB   WITHOUT ROWID  (identity key pair, token key)
```

* **`password_hash`** holds the whole `$argon2id$...` string (salt and cost
  included). **`token_hash`** is kept only so pre-v5 accounts can be claimed
  once (`auth_and_profiles.md` §3).
* **`sessions`** has one row per signed-in device. The token itself is
  never stored, only `BLAKE2b(secret)`. Deleting the row revokes the
  token. A user keeps their newest 20 rows. Expired rows are deleted at
  startup.
* **`hub_meta`** holds the hub's Ed25519 identity key pair and its token
  MAC key, generated on first start. This makes `hub.db` as sensitive as a
  TLS private key.
* **`profile_rev`** starts at 1 (empty profile) and grows with every
  change. The bootstrap only sends profiles with `profile_rev > 1`.
* Blob visibility now also allows avatar renditions. A blob is deleted
  (file and rows) when an avatar change leaves nothing referring to it:
  no message, emote or avatar.

### Direct messages (`user_version = 5`)

```
channels   + dm_user_lo, dm_user_hi INTEGER → users(id)   (NULL for named channels)
           UNIQUE INDEX channels_by_dm_pair (dm_user_lo, dm_user_hi)
             WHERE dm_user_lo IS NOT NULL
```

* A DM is a channel row with both pair columns set, `lo ≤ hi`; `lo == hi`
  is a user's notes to self. The partial unique index enforces one DM per
  pair.
* Its `name` is the internal placeholder `@dm-<lo>-<hi>`. It only exists to
  satisfy `name NOT NULL UNIQUE`, can never clash with a valid channel name
  (no `@` allowed), and is never sent to clients.
* `sdb_insert_dm_channel` inserts the channel row and both `members` rows
  (one for notes to self) in a single transaction.

### Password reset (`user_version = 6`)

```
password_resets  user_id INTEGER PK → users(id), code_hash BLOB (32 bytes),
                 created_at_ms, expires_at_ms
```

* One row per account: issuing a new code (`INSERT OR REPLACE`) replaces
  the old one. Only `BLAKE2b(code)` is stored.
* `sdb_take_reset_code` deletes the row when the code matches, and also
  when it has expired. A wrong code leaves the row in place.
* A successful reset also deletes every `sessions` row of the user.
  Token refresh updates `secret_hash` and `expires_at_ms` of an existing
  row (`sdb_refresh_session`).
* The hub sets `PRAGMA busy_timeout = 1000` so `clack_server --reset-code`
  can write while the hub runs.

### Part 8 (`user_version = 7`)

```
channel_blobs  (channel_id → channels, sha → blobs)  PK (channel_id, sha)
reactions      rebuilt WITHOUT ROWID, PK (message_id, user_id, name)
```

* `channel_blobs` records which channel each blob was posted in, so blob
  access can be checked per channel. It is backfilled from `messages.att_sha`.

### Part 9: E2EE key directory (`user_version = 8`)

```
users + e2ee_ed25519_pk BLOB, e2ee_x25519_pk BLOB, e2ee_bundle_sig BLOB
```

Signed public bundles only. The hub never holds a private key.

### Part 10: Sender Key mailbox (`user_version = 9`)

```
sender_key_dist  id PK AUTOINCREMENT, channel_id → channels, sender_id → users,
                 recipient_id → users, epoch (> 0), ciphertext BLOB (1..512 bytes),
                 created_at_ms, UNIQUE (channel_id, sender_id, recipient_id, epoch)
index sender_key_dist_by_recipient (recipient_id, id)
```

* Each row is one pairwise-sealed SKDM, opaque to the hub.
* The last 32 epochs per (channel, sender, recipient) are kept. Rows are
  delivered at login (before channels and backfill), and only while the
  recipient is still a member. Leaving or being kicked deletes the rows
  addressed to that user. See [sender_keys.md](sender_keys.md).

## 2. Client: `src/db/db.c` (`user_version = 17`)

```
┌──────────────────┐   ┌───────────────────────────────┐   ┌──────────────────────┐
│ users            │   │ channels                      │   │ session (one row)    │
├──────────────────┤   ├───────────────────────────────┤   ├──────────────────────┤
│ id   PK (hub id) │   │ id   PK (hub id)              │   │ id = 1               │
│ name TEXT        │   │ name TEXT                     │   │ server  "host:port"  │
└──────────────────┘   │ last_read_message_id DEFAULT 0│   │ user_name            │
         ▲             └───────────────────────────────┘   │ user_id              │
         │                     ▲                           │ token BLOB(32)  ⚠    │
         │  ┌──────────────────┴────────┐                  └──────────────────────┘
         ├──│ channel_members           │
         │  │ PK (channel_id, user_id)  │  WITHOUT ROWID
         │  └───────────────────────────┘
         │  ┌───────────────────────────┐
         └──│ messages                  │
            ├───────────────────────────┤
            │ id PK (= hub message id)  │  ← INSERT OR IGNORE: duplicates are no-ops
            │ channel_id, author_id     │
            │ body, sent_at_ms          │
            │ received_at_ms            │  (local clock)
            └───────────────────────────┘
            INDEX messages_by_channel (channel_id, id)

p2p_messages_v1   (Part 1 history, kept read-only after migration)
```

* **Ids are the hub's ids.** The primary key on `messages.id` makes backfill
  idempotent: storing the same message twice is a no-op.
* **Unread counts** are computed on startup, not stored:
  `COUNT(*) WHERE id > last_read_message_id AND author_id != self`.
  `last_read_message_id` only moves forward (the UPDATE has
  `WHERE last_read_message_id < ?`).
* **Paging** for the virtualized feed: `DB_PAGE_LATEST`, `DB_PAGE_BEFORE` and
  `DB_PAGE_AFTER` are index range scans on `messages_by_channel` (joined with
  `users` for author names) and always return rows in ascending id order.
* **One file per account per server.** `session.server` and
  `session.user_name` are checked at startup. Ids from two hubs would collide,
  so a mismatched `--db` is refused. The default file name is
  `clack-<name>@<host>-<port>.db` in the user data directory.
* ⚠ **`session.token`** is a secret stored in the file (mode 0600). Since
  Part 5 it only holds a **pre-v5** token, until it has been traded for the
  account's first password; then it is set to NULL. v5 session tokens live
  in the OS keychain, never in this file (`auth_and_profiles.md`).

### Migration from Part 1 (v1 → v2)

Each step runs in its own transaction and sets `user_version` at the end, so
an interrupted migration rolls back cleanly:

1. `ALTER TABLE messages RENAME TO p2p_messages_v1`. Part 1 history is kept,
   not converted: it has no hub ids and belongs to a different trust model.
2. Create the v2 tables and index; `PRAGMA user_version = 2`.

### Part 3 (v2 → v3)

`messages` gains the same seven `att_*` columns as the hub. A row's body may
be empty only when it has an attachment. Attachments are validated before
they are written and again when pages are read. The blob bytes live in the
media cache directory (`<db path>-media/<hex digest>`), never in SQLite.

### Part 4 (v3 → v4)

```
emotes     id PK (hub id), name, sha BLOB(32), size, creator_id
reactions  message_id, user_id, name, channel_id, is_active, seq
           PK (message_id, user_id, name)  WITHOUT ROWID
           INDEX reactions_by_channel (channel_id, message_id)
           INDEX reactions_by_seq (channel_id, seq)
```

* `db_apply_reaction` upserts with `WHERE excluded.seq > reactions.seq`, so
  an older copy (a backfill arriving after the live event) never undoes a
  newer change. Duplicates are no-ops.
* Each channel's reaction sync watermark is `MAX(seq)`, computed when
  channels load (`DbChannel.last_reaction_seq`). It is never stored
  separately, so it cannot drift from the rows.
* `db_load_reactions(channel, first_id, last_id, self)` aggregates active
  rows per (message, name): the count, whether the local user is among them,
  and names in the order first used (`MIN(seq)`). Every message page loads
  the reactions for its id range, and a reactions-only refresh re-reads the
  loaded window after a change.
* Emote and reaction names are validated again when read.

### Part 5 (v4 → v5)

```
users    + profile_rev INTEGER NOT NULL DEFAULT 0, display_name, status, bio,
           avatar_small_sha / avatar_large_sha BLOB, avatar_*_size
session  + hub_identity BLOB(32)   (the pinned hub key)
```

* `db_set_profile` updates only `WHERE profile_rev < ?`, so profiles move
  forward only. Revision 0 means no profile received yet. Profile texts
  and avatar references are validated again when read.
* `db_save_session` writes the legacy token as given, so saving without it
  clears it. It keeps `hub_identity` with `COALESCE`, so a save can never
  unpin the hub by accident. Only `db_forget_hub_identity`
  (`--forget-hub-key`) clears it.

### Direct messages (v5 → v6)

```
channels + dm_peer_id INTEGER NOT NULL DEFAULT 0   (0 = named channel)
```

* `dm_peer_id` is the other person in the DM: our own id for notes to
  self. DM rows have an empty `name`; only DM rows may.
* `db_upsert_dm` writes DM rows and `db_upsert_channel` named ones. The
  app routes each `CHANNEL` by its kind, and the Directory refuses to turn
  a DM into a named channel or back, so a hostile hub cannot relabel one.

### Part 9 (v6 → v7)

```
users    + e2ee_ed25519_pk, e2ee_x25519_pk, e2ee_sig, e2ee_pinned_ed25519_pk,
           e2ee_key_changed INTEGER DEFAULT 0          (TOFU pinning)
session  + e2ee_sealed_identity BLOB                    (identity sealed at rest)
messages + att_cipher_sha, att_cipher_size, att_file_key, att_file_header
```

### Part 10 (v7 → v8)

```
messages_fts  FTS5, external content = messages(body), content_rowid = id,
              tokenize 'unicode61 remove_diacritics 2', prefix '2 3'
              + insert / delete / update-of-body triggers; rebuilt once on migrate
sender_keys   (channel_id, sender_id, epoch) PK WITHOUT ROWID,
              iteration, chain_key BLOB(32), installed_at_ms
```

* `sender_keys` holds receiver chain heads (and our own chain). Updates only
  move a chain forward, and at most 32 epochs are kept per (channel, sender).
  Skipped message keys are never written to disk.
* `messages_fts` holds decrypted text. That is acceptable only because, from
  Part 10 on, **the whole client database is encrypted page by page**
  (`src/db/crypt_vfs.c`, key in the OS keychain). The file starts with random
  bytes, not `SQLite format 3`. A pre-Part-10 plaintext cache is migrated with
  `VACUUM INTO` the encrypting VFS. See
  [sender_keys.md §6](sender_keys.md#6-local-storage-at-rest-encrypting-vfs).

### DM replay record (v13 → v14)

```
dm_replay     replay_key INTEGER PRIMARY KEY, message_id INTEGER
```

* One row per DM envelope this device has accepted, with the hub message id it
  first came under. The same envelope under another id is a replay and is
  dropped. See [e2ee_protocol.md §4](e2ee_protocol.md#replay-protection).

### Dismissed key notice (v14 → v15)

`channel_members` gains `is_key_notice_dismissed INTEGER NOT NULL DEFAULT 0`.
Dismissing the "no encryption key yet" notice sets it for everyone in the
channel at that moment, so only a later member brings the notice back.

### Moderation warnings (v15 → v16)

```
moderation_warnings   id INTEGER PRIMARY KEY, channel_id, message_id,
                      by_user_id, received_at_ms, note TEXT
```

* Holds undismissed admin moderation warnings (capped at 16 rows) so a warning
  received before a restart stays visible in the top banner until the user
  explicitly dismisses it.

### Rollback guard (v16 → v17)

```
rollback_guard   id = 1, generation INTEGER
```

* `generation` rises on every open and normal close, and the OS keychain keeps the last
  value. A file with a lower one is an older copy: see
  [`sender_keys.md`](sender_keys.md#older-copies-of-the-file).

A database with a `user_version` newer than the client knows is refused.
