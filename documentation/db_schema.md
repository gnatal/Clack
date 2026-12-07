# Clack Database Schemas (Part 4)

There are two SQLite databases. The **hub's** database is the source of truth.
Each **client** keeps a local cache, so history shows instantly at startup and
works offline.

Both are accessed only through prepared statements with bound parameters
(`sqlite3_prepare_v2` + `sqlite3_bind_*`). Neither builds SQL from strings.
Both files are created with mode 0600. Every row read back is validated
again (name alphabet, UTF-8, length limits), because a file on disk is
treated as untrusted input.

## 1. Hub: `server/server_db.c` (`user_version = 1`)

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

## 2. Client: `src/db/db.c` (`user_version = 4`)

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
* ⚠ **`session.token`** is a secret stored in the file (mode 0600). Moving it
  to the OS keychain is Part 5 (`crypto/auth.c`). Until then, anyone who can
  read the file can sign in as that user.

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

A database with a `user_version` newer than the client knows is refused.
