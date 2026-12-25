# Clack Hub Server Architecture (Part 5)

`clack_server` is a small relay ("hub") written in C11. Clients no longer talk
to each other: every client keeps one encrypted connection to the hub, which
owns users, channels and memberships, stores every message, and fans each one
out to the channel's online members.

Code: `server/`, organized by feature (see [Code layout](#code-layout)). It shares `src/net/link.c` (framing and
encryption) and `src/net/protocol.c` (packet encoding) with the client. Wire format:
[`wire_protocol_v2.md`](wire_protocol_v2.md) (on top of [`protocol_v3.md`](protocol_v3.md) / [`protocol_v2.md`](protocol_v2.md)).
Append-only `mmap` message storage & zero-copy fan-out (Part 8): [`storage_engine.md`](storage_engine.md).
Control-plane SQLite tables: [`db_schema.md`](db_schema.md).

## Code layout

```text
server/
  main.c        CLI entry point
  hub/          event loop (hub_loop.c), create/destroy (hub_lifecycle.c), in-memory model
                (hub_state.c), startup load (hub_load.c), routing (hub_routes.c),
                send/broadcast helpers (hub_send.c), bootstrap streaming, worker thread,
                rate limiter, config
  storage/      ServerDb core and statement registry (server_db.c), migrations
                (db_migrate.c), blob rows, segment log, blob store, backup, retention
  features/     one folder per domain: auth/ account/ channels/ messaging/ calls/
                media/ docs/ productivity/ apps/
  enterprise/   roles, admin operations, moderation, SCIM, SSO, federation, audit log
  ops/          loopback admin listener, metrics, live reload, --status
  export/       offline Slack-compatible export (clack_export)
```

Each feature folder holds its packet handlers (`hub_*.c`), its database repository (`db_*.c` + `db_*.h`, owning its
own SQL), a `*_api.h` with its prototypes and, when it keeps state, a `*_state.h` with the struct `Hub` embeds
(`hub->call`, `hub->auth`, ...). `hub/hub_ctx.h` defines `struct Hub` and the core API every handler uses.

Patterns:

- **Route table + guard (Command).** `hub_handle_packet` looks up a const `HubRoute {access, handle}` indexed by the
  packet type and asks one guard, `hub_route_admits(access, hub_conn_phase(conn))`, whether this connection may send
  it. Server->client types are explicit `OUTBOUND` entries; `test_hub_routes` fails if a type has no entry.
- **Repository per feature.** One opaque `ServerDb`; each repository registers an `{id, sql}` list that `sdb_open`
  prepares into one statement cache, refusing an id that is missing or registered twice.
- **Migration table.** `SDB_MIGRATIONS[i]` upgrades schema v`i` to v`i+1` in one transaction; the schema version
  is the list's length.

Hostile-input coverage: the parsers that take bytes from outside the hub each have a fuzz target in `tests/fuzz/`.
`fuzz_server_config` covers the TOML config, `fuzz_scim` covers SCIM requests on a real in-memory hub, and
`fuzz_segment_log` covers segment files at boot. `fuzz_protocol` covers packets. `ctest` replays each target over
its seeds in `tests/fixtures/`, plus cut and bit-flipped variants, under ASan/UBSan, in full and server-only builds.
`test_seglog_crash` cuts segment files at every byte a crash during an append, a rotation or a compaction could
leave behind.

## 1. One thread, one poll loop

```
            ┌──────────────────────── hub thread ────────────────────────┐
 listener ─▶│ poll(listener, wake pipe, conn[0..N))                       │
 clients  ─▶│   readable → link_read → hub_on_packet → state + SQLite     │──▶ hub.db
            │   writable → link_flush                                     │
            │   end of iteration → sweep closed conns, presence updates   │
            └─────────────────────────────────────────────────────────────┘
 SIGINT/SIGTERM ─▶ hub_request_stop() writes one byte to the wake pipe
```

* **Single-threaded on purpose.** All state (users, channels, memberships,
  connections) is owned by one thread, so there are no locks and no data
  races. Message order is simply the order in which the hub processes
  `SEND_TEXT` packets.
* **Readiness backend.** The loop still builds a poll()-style fd array each
  iteration, but hands it to `platform/plat_pollset`, which diffs it against
  the kernel's interest set and waits on kqueue (macOS/BSD), epoll (Linux) or
  poll/WSAPoll (fallback). The backend is chosen by CMake at build time and is
  logged at startup. Each fd carries a key (the connection's serial) so a
  reused fd number is always re-registered. Kernel work per iteration is
  O(changes + ready) instead of O(connections).
* **SQLite writes are synchronous** on the hub thread, in WAL mode with
  `synchronous = NORMAL`. A message is stored, and gets its id, *before* it is
  fanned out, so a client never sees an id the hub could lose in a crash.
* **Signals** only set a flag and write to the wake pipe (async-signal-safe).
  The loop then exits and `hub_destroy` closes everything.
* **Worker threads (Part 5).** Argon2id (64 MiB per hash) and avatar
  decoding are too slow for the loop. `hub_worker.c` runs 2 threads with a
  64-job queue. A job carries a copy of its inputs and the connection's
  `serial`. The result comes back through a queue, and a byte on the wake
  pipe wakes the loop, which applies it on the hub thread. If the
  connection closed meanwhile, its serial no longer matches and the result
  is dropped (a failed login still counts toward the lockout). Workers
  never touch hub state or SQLite. A full queue answers `BUSY` instead of
  blocking.

## 2. State and limits

All tables are allocated once at startup at their full capacity. Nothing
grows at runtime, so a client cannot make the hub allocate memory.

| Table | Cap | Lookup | Notes |
| ----- | --- | ------ | ----- |
| Users | `HUB_MAX_USERS` = 16,384 | Binary search by id; linear by name (registration and invites only) | Each user has a `channel_bits` bitset of memberships |
| Channels | `HUB_MAX_CHANNELS` = 4,096 | Binary search by id | Ids come from SQLite `AUTOINCREMENT`, so they are append-only and stay sorted |
| Connections | `HUB_MAX_CONNS` = 1,000 | Index | Extra accepts are closed immediately |

Membership checks are a single bit test: `user.channel_bits[channel_index]`.
On startup the hub loads users, channels and memberships from SQLite,
validates every row (names, ids, token hash length), and creates `#general`
if it does not exist yet.

## 3. Connection lifecycle

```
accept ─▶ signed HELLO exchange (10 s deadline) ─▶ AUTH (must be first, exactly once)
       ─▶ [password job on a worker] ─▶ WELCOME
       ─▶ bootstrap: USER… PROFILE… CHANNEL… MEMBER… EMOTE… ─▶ normal operation
```

1. **Handshake:** `link_create` queues HELLO. If the key exchange has not
   finished within 10 s, the connection is dropped.
2. **AUTH:** the only packet accepted before authentication. A connection
   that sends anything else first, or sends AUTH twice, is closed.
3. **Bootstrap:** every user (with presence), the channels the user belongs
   to, and those channels' memberships are sent in phases. Each phase is
   pumped only while the TX buffer has more than `HUB_LIVE_RESERVE_BYTES`
   free, so a large directory never crowds out live traffic.
4. **Close:** errors only mark a connection `should_close`. It is swept at the
   end of the loop iteration, so a fan-out loop never sees a connection array
   that shifts under it. Presence changes (`USER is_online`) are broadcast at
   sweep time.

## 4. Authentication: passwords and signed sessions (Part 5)

Clients never send a user id. The hub works out who you are from your
connection's authenticated session only. The full lifecycle is in
[`auth_and_profiles.md`](auth_and_profiles.md).

| AUTH | Hub's answer |
| ---- | ------------ |
| `REGISTER` new name + password | Argon2id hash on a worker; creates the user, joins `#general`, WELCOME with a new token |
| `REGISTER` existing name | `NAME_TAKEN` (or, with the matching pre-v5 token and no password yet: sets the password, WELCOME) |
| `LOGIN` right password | WELCOME with a new token (a new session row) |
| `LOGIN` wrong password or unknown name | `AUTH_FAILED`; after 5 failures the account is locked (2 s, doubling, ≤ 15 min) |
| `TOKEN` valid | WELCOME (no new token) |
| `TOKEN` tampered, unknown, revoked | `AUTH_FAILED` |
| `TOKEN` past its expiry | `SESSION_EXPIRED` |

* **Identity.** On first start, the hub creates an Ed25519 key pair and a
  token MAC key in `hub_meta`. Every hello is signed with the identity key,
  and clients pin it.
* **Tokens** are 73 bytes: claims plus an HMAC (`crypto_auth`). They are
  checked against the MAC, then the expiry, then the `sessions` row, which
  stores only `BLAKE2b(secret)`. A stolen `hub.db` holds no usable token,
  but it does hold the MAC key: protect it like a private key.
* **Sign-out** (`SIGN_OUT`) deletes the session row and closes every
  connection that authenticated with it, chat and data.
* While a password job runs, the connection is not polled for input, and
  its auth deadline is suspended.
* Several connections may sign in as the same user (several windows or
  devices). The user is online while at least one is connected.

## 5. Authorization and validation

Every request is checked against the authenticated user, on the server:

| Request | Checks |
| ------- | ------ |
| `CREATE_CHANNEL` | Rate limit; name `[a-z0-9_-]{1,32}`; unique (`CHANNEL_EXISTS`); channel cap (`LIMIT_REACHED`). The creator joins automatically |
| `INVITE` | Rate limit; the inviter must be a member (`FORBIDDEN`); the invitee must exist (`NO_SUCH_USER`). Idempotent |
| `SEND_TEXT` | Rate limit; must be a member (`FORBIDDEN`); text is valid UTF-8, 1–8192 bytes (checked by the decoder) |
| `SYNC` | Must be a member (`FORBIDDEN`) |

"Not a member" and "no such channel" give the same `FORBIDDEN`, so channel
ids cannot be probed. Message timestamps come from the hub's clock; the
client never supplies them.

### Rate limiting

Each user has one token bucket (`server/hub/rate_limit.c`) shared by all of that
user's connections, so opening more connections does not buy more throughput.
Defaults: burst 20, refill 5 per second (`--rate-burst`, `--rate-per-sec`).
A refused request gets `ERROR RATE_LIMITED`. The bucket counts in
milli-tokens with clamped elapsed time, so there is no float drift or
overflow.

## 6. Ordering, fan-out and backfill

The two Part 2 guarantees are:

* every client sees each channel's messages in the same order, and
* a client that reconnects after a gap gets every message it missed exactly
  once.

Both come from one rule: **per channel, each connection receives strictly
increasing message ids.**

1. **Global order:** message ids are SQLite `AUTOINCREMENT` values assigned on
   the single hub thread. The id *is* the order.
2. **Sync gating:** each connection has a `synced_bits` bitset. Live messages
   for a channel are delivered only once that connection's `SYNC` for the
   channel has finished. Until then the backfill pages carry them instead.
3. **SYNC(channel, after_id):** clears the synced bit, then sends messages
   with `id > after_id`, ascending, up to `HUB_SYNC_PAGE_MESSAGES` (256) or
   `HUB_SYNC_PAGE_BYTES` (128 KiB), whichever comes first. It ends with
   `SYNC_DONE(up_to_id, has_more)`. With `has_more = 0` the synced bit is set
   and live delivery resumes. Because the hub is single-threaded, no message
   can slip in between the last page and the bit being set.
4. **Client side:** at most one SYNC per channel is in flight. Anything with
   `id <= last_message_id` is dropped as a duplicate, and the local
   `messages.id` primary key is a second safety net.

### Back-pressure and slow consumers

* Each connection has a fixed 256 KiB TX buffer. The hub reads a socket only
  while its TX buffer has room for the replies.
* Live fan-out must not block on one slow client. If a recipient's buffer is
  full, that connection is closed with `ERR_SLOW_CONSUMER`. When it
  reconnects, SYNC brings it up to date. The hub never keeps an unbounded
  queue per client.

## 7. Attachments (Part 3)

Each user may open up to 2 **data connections** besides the chat
connection (AUTH `purpose = DATA`, the chat connection's token required).
They carry only `BLOB_*` packets and do not count for presence. The same
single thread serves them:

* **Uploads** (`hub_blob.c` → `blob_store.c`). `BLOB_PUT` takes a rate-limit
  token and checks the 25 MiB cap.
  * Chunks must arrive in order. They are hashed incrementally and appended
    to `<blob-dir>/tmp-<hex>-<random>`, created with
    `O_CREAT | O_EXCL | O_NOFOLLOW` and mode 0600.
  * On the last byte the digest and size are verified. The file is then
    `fsync`ed and renamed to `<blob-dir>/<hex>`, the blob is recorded in
    `blobs`, and the uploader in `blob_owners`.
  * A mismatch deletes the temp file. Leftover temp files are swept when the
    hub starts.
  * The blob directory is created with mode 0700, and names are only ever
    hex digests.
* **Posting.** `SEND_ATTACHMENT` arrives on the chat connection. It checks
  membership and the rate limit, and that the sender owns the blob with
  exactly the announced size. The message is then stored and fanned out
  like text.
* **Downloads.** `BLOB_GET` is allowed only to the owner, or to a member of
  a channel where the blob was posted. Everyone else gets the same
  `NO_SUCH_BLOB` reply as for an unknown blob.
  * The file is opened with `O_NOFOLLOW` and must be a regular file of the
    recorded size.
  * `BLOB_DATA` is sent from `pread` only while the connection's TX buffer
    has room for a full packet, so a 25 MB download never sits in memory.
  * The poll timeout drops to 0 while a download can make progress.
* Each data connection allows one upload and one download at a time.
  Closing the connection aborts both.

Per-user storage quotas are described in [`storage_engine.md`](storage_engine.md),
and the cleanup of unreferenced blobs in
[`enterprise_self_hosting.md`](enterprise_self_hosting.md#5-retention-and-storage-cleanup).

## 8. Measured

All under ASan/UBSan, on loopback (`tests/integration/test_hub.c` and
`tools/loadgen.c`):

| Scenario | Result |
| -------- | ------ |
| 50 clients × 5 channels × 10 posts | All 50 clients have an identical per-channel order hash |
| 2,500 posts to 50 members each | 125,000 deliveries in ~0.18 s |
| Client offline for 60 s while 600 messages arrive | Backfilled in pages; no gaps, no duplicates |
| `clack_loadgen` 10 bots × 5,000 posts | 50,000 messages, 500,000 deliveries, 0 errors |

## 9. Running

```sh
./build/release/clack_server --port 7200 --db clack-server.db --blob-dir clack-server-blobs
# --local             bind 127.0.0.1 only
# --rate-burst N      token-bucket burst (default 20)
# --rate-per-sec N    refill rate (default 5)
# --register-burst N  hub-wide new accounts, burst (default 10)
# --register-per-sec N  hub-wide new accounts per second (default 2)
```

The database file is created with mode 0600.
