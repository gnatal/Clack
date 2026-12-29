# `server/storage/` Notes

SQLite database, segment log, blob store, backups and retention.

## `backup.c`
- **File overview:** clack_server --backup / --verify-backup (Part 13).
- **File overview:** Layout of a backup directory: clack-server.db SQLite online-backup snapshot blobs/<64 hex> attachments, checked against their SHA-256 name segments/ch-*.seg message segment logs, copied up to their length when opened (the segment reader drops a torn tail) MANIFEST "clack-backup v1", then "<sha256> <bytes> <path>"
- `#include <errno.h>` — Order matters: the database is copied first, so every message it refers to is already in the segment files that are copied after it.
- `#include <errno.h>` — Only names this code generated are ever read back from MANIFEST: a hostile manifest cannot point outside the backup directory.
- `static bool backup_is_hex(const char *s, size_t len) {` — Names and paths
- `static bool backup_is_segment_name(const char *name) {` — "ch-" + 16 hex + "-" + 8 hex + ".seg" (segment_log.c's naming).
- `static ErrCode backup_make_empty_dir(const char *dir) {` — Creates `dir`, or accepts an existing empty one. Never mixes into old data.
- `ErrCode err = (plat_dir_next(d) != NULL) ? ERR_INVALID_ARG : ERR_OK;` — plat_dir_next skips "." and "..": any name at all means "not empty".
- `typedef struct {` — Copy & hash
- `static ErrCode backup_stream(int src_fd, int dst_fd, FileDigest *out) {` — Streams src (up to its size when opened) into dst_fd_or_neg (-1: hash only).
- `static uint8_t buf[BACKUP_COPY_CHUNK];` — Single-threaded operator tool.
- `err = ERR_IO;` — Shrunk while copying: segments only ever grow.
- `static ErrCode backup_manifest_add(FILE *manifest, const char *rel_path, const FileDigest *d) {` — Manifest
- `typedef struct {` — Backup
- `LOG_WARN("backup: blob %.16s... does not match its digest; skipped", name);` — A blob that does not match its name is corrupt: leave it out (and say so) instead of failing every future backup.
- `return plat_path_exists(src_dir) ? ERR_IO : ERR_OK;` — Missing: nothing stored yet.
- `int n = snprintf(out, HUB_MAX_PATH_BYTES, "%s-segments", db_path);` — Same default as hub_load.c.
- `err = ERR_IO;` — Read back differently from what was written.
- `static bool backup_parse_line(char *line, char **out_hex, uint64_t *out_bytes, char **out_pat...` — Verify
- `static bool backup_parse_line(char *line, char **out_hex, uint64_t *out_bytes, char **out_pat...` — "<64 hex> <decimal> <path>" with a path this module could have written.
- `return false;` — Over-long or unterminated.
- `err = (report->db_bytes == 0) ? sdb_check_integrity(path) : ERR_IO;` — Exactly one database.

## `blob_store.c`
- `static ErrCode blob_path(const BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],` — Paths
- `static ErrCode blob_tmp_path(const BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],` — A unique temp name: the digest alone is not enough when two users upload the same file at the same time.
- `static ErrCode blob_part_path(const BlobStore *store, uint64_t owner_id,` — Per-(owner, digest) partial file for resumable uploads (Part 18).
- `static void blob_store_sweep_tmp(const BlobStore *store) {` — Store
- `static void blob_store_sweep_tmp(const BlobStore *store) {` — Deletes leftovers from uploads interrupted by a crash.
- `if (len + 1u + 4u + ATTACH_HEX_CHARS + 1u + BLOB_TMP_RANDOM_BYTES * 2u + 1u > BLOB_PATH_BYTES) {` — Room for "/<64 hex>" or "/tmp-<hex>-<random>" after the directory.
- `plat_chmod_private_dir(dir);` — Attachments are private to the hub's account.
- `ErrCode blob_writer_begin(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],` — Writer
- `crypto_sha256_destroy(&w->hash);` — Unreadable partial file: restart cleanly from 0.
- `if (err == ERR_OK && plat_fsync(w->fd) < 0) {` — Durable before visible: a crash must never publish a torn file.
- `w->tmp_path[0] = '\0';` — Published: nothing to delete.
- `ErrCode blob_store_open_read(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],` — Reader
- `ErrCode blob_store_put(BlobStore *store, ByteSlice data, uint8_t out_sha256[ATTACH_SHA256_BYT...` — Whole blobs (Part 5: avatars made by the hub itself)
- `return ERR_OK;` — Content-addressed: same digest, same bytes.

## `blob_store.h`
- `typedef struct BlobStore BlobStore;` — The hub's attachment storage: one file per blob in a private directory, named by the lowercase hex SHA-256 of its contents. Names chosen by users never reach the filesystem, so there is no path traversal to defend against, and identical files are stored once.
- `typedef struct BlobStore BlobStore;` — Uploads are written to a temporary file, hashed as they arrive, and only renamed into place after the digest and size match. A crash leaves at most a "tmp-" file, which is deleted the next time the store is opened.
- `typedef struct BlobStore BlobStore;` — Used only by the hub thread.
- `ErrCode blob_store_open(const char *dir, BlobStore **out_store);` — Creates the directory (mode 0700) if needed and removes stale temp files.
- `ErrCode blob_store_stat(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],` — ERR_NOT_FOUND if the store does not hold the blob.
- `ErrCode blob_writer_begin(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],` — --- Upload ---
- `ErrCode blob_writer_begin_resumable(BlobStore *store, uint64_t owner_id,` — Part 18 (v16): resumable upload keyed by (owner_id, sha256). If a valid partial file already exists on disk (0 < written < size), hashes its prefix into the SHA-256 state, sets *out_resume_offset = written, and opens it for appending. Full SHA-256 is verified before commit in blob_writer_finish.
- `ErrCode blob_writer_append(BlobWriter *writer, uint64_t offset, ByteSlice data);` — Chunks must arrive in order (offset == bytes written so far) and stay within the declared size; anything else is ERR_INTEGRITY.
- `ErrCode blob_writer_finish(BlobWriter **writer);` — Verifies digest and size, then publishes the file. Frees the writer either way. ERR_INTEGRITY when the content does not match.
- `void blob_writer_suspend(BlobWriter **writer);` — Closes and frees a resumable writer while keeping its partial file on disk so a reconnecting client can resume from blob_writer_written(). NULL-safe.
- `void blob_writer_abort(BlobWriter **writer);` — Deletes the partial file and frees the writer. NULL-safe.
- `ErrCode blob_store_open_read(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],` — --- Download --- Opens a stored blob for reading. The caller owns *out_fd (close it).
- `ErrCode blob_store_read_at(int fd, uint64_t offset, uint8_t *buffer, size_t len, size_t *out_...` — Reads up to len bytes at offset. *out_read == 0 means end of file.
- `ErrCode blob_store_put(BlobStore *store, ByteSlice data, uint8_t out_sha256[ATTACH_SHA256_BYT...` — --- Whole blobs (Part 5) --- Stores bytes the hub produced itself (avatar renditions); writes their digest. Idempotent.
- `ErrCode blob_store_remove(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES]);` — Deletes a blob's file. A blob that is already gone is not an error.

## `db_blobs.c`
- **File overview:** Blob rows, ownership, visibility and garbage-collection queries. Owns its SQL as a `SdbStmtSql` list (`SDB_TABLE_BLOBS`) that server_db.c prepares at open. Every query is a prepared statement with bound parameters; rows read back are validated like any stored input before they reach the wire.
- `{SDB_STMT_BLOB_VISIBLE,` — Visible = you uploaded it, it is attached to a message in a channel you belong to, or it is a custom emote (emotes are hub-wide, like the user directory). Anything else gets the same "no such blob" answer.
- `static ErrCode sdb_query_sha_user(ServerDb *db, SdbStmt which, const uint8_t *sha256,` — Runs a single-row query bound to (sha, user); *out_found says if a row came back.
- `ErrCode sdb_record_channel_blob(ServerDb *db, uint64_t channel_id,` — Segment log support (Part 8)
- `ErrCode sdb_blob_is_referenced(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], bool...` — Blob cleanup (replaced avatars, consumed avatar sources)
- `{SDB_STMT_ORPHAN_BLOBS,` — A blob stays while anything can still show it: a message attachment, an emote, an avatar or a message waiting to be delivered.
- `continue;` — The schema CHECKs forbid it; skip rather than trust it.

## `db_blobs.h`
- `ErrCode sdb_record_blob(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,` — --- Blobs (Part 3) --- Records that the store holds `sha256` and that `owner_id` uploaded it (proof of possession). Idempotent.
- `ErrCode sdb_blob_owned(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t user...` — Whether user_id uploaded the blob, and its size if so.
- `ErrCode sdb_blob_visible(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t us...` — Whether user_id may download the blob: an owner, or a member of a channel where it was posted.
- `ErrCode sdb_blob_is_referenced(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], bool...` — Whether a message, emote or avatar still uses the blob.
- `ErrCode sdb_delete_blob(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES]);` — Forgets the blob and its owners (the caller removes the file).
- `ErrCode sdb_record_channel_blob(ServerDb *db, uint64_t channel_id,` — --- Segment log support (Part 8) --- Records that a blob was posted in a channel (for download visibility & GC without storing message rows in SQLite). Idempotent.
- `ErrCode sdb_load_user_blob_bytes(ServerDb *db, SdbUserBytesVisitor visit, void *userdata);` — Sums owned blob bytes per user for per-user storage quota initialization.
- `ErrCode sdb_blob_totals(ServerDb *db, uint64_t *out_files, uint64_t *out_bytes);` — Stored blobs and their total size (/metrics).
- `ErrCode sdb_channel_blob_shas(ServerDb *db, uint64_t channel_id, SdbBlobRef *out, size_t cap,...` — Every blob recorded as attached in the channel (up to cap).
- `ErrCode sdb_orphan_blobs(ServerDb *db, int64_t created_before_ms, SdbBlobRef *out, size_t cap...` — Blobs created before the cutoff that nothing references any more: no channel attachment, emote, avatar or scheduled message (up to cap).
- `ErrCode sdb_blob_owner_ids(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t...` — The users who uploaded a blob (up to cap).

## `db_migrate.c`
- `static const char *const SDB_SCHEMA_V17 =` — Bots are users with a flag, so messages, membership and names keep one id space. A webhook row holds only the hash of its secret.
- `static const char *const SDB_SCHEMA_V18 =` — Undelivered admin moderation warnings queued when the target user is offline (or mid-bootstrap), delivered during `BOOT_WARNINGS` and deleted once queued.
- **File overview:** Schema history as an ordered list (`SDB_MIGRATIONS[i]` takes the schema from v`i` to v`i+1`, and ends by setting `PRAGMA user_version`). `SDB_SCHEMA_VERSION` is the list's length, so adding a migration is appending one string. A database newer than the binary is refused.
- `#define SDB_SCHEMA_VERSION ((int)(sizeof(SDB_MIGRATIONS) / sizeof(SDB_MIGRATIONS[0])))` — The schema version is the number of migration steps: append a step when the schema changes; never edit an already-shipped step.
- `static const char *const SDB_SCHEMA_V2 =` — Part 3: attachments. A message may reference one blob; `blobs` lists what the blob store holds and `blob_owners` who has proven possession of each one by uploading it (only owners may post a blob to a channel).
- `static const char *const SDB_SCHEMA_V3 =` — Part 4: custom emotes and reactions. A reaction row is the latest state of one (message, user, name) triple; `seq` is a hub-wide counter bumped on every change, which lets a client catch up with "changes after seq N". Rows are never deleted (is_active = 0), so removals sync the same way.
- `static const char *const SDB_SCHEMA_V4 =` — Part 5: accounts and profiles. users.password_hash: Argon2id string; NULL for accounts created before passwords existed (claimed with their old token, see hub_auth.c). users.token_hash stays for those claims; new accounts get a random, unusable value there. Profile text and the two avatar renditions, with a revision counter bumped on every change (clients ignore stale updates). sessions: one row per signed-in device. The token's secret is stored hashed; deleting the row revokes the token. hub_meta: the hub's identity key pair and token-signing key.
- `static const char *const SDB_SCHEMA_V5 =` — Direct messages (protocol v6): a DM is a channel naming its two users, lower id first (equal for notes to self). The unique index makes "the DM between A and B" a single row however many times it is opened. Its name ("@dm-<lo>-<hi>") only satisfies the NOT NULL UNIQUE column: it is never shown and can never collide with a #channel name ('@' is not allowed there).
- `static const char *const SDB_SCHEMA_V6 =` — Password resets (v6): at most one live code per account, issued by the operator (clack_server --reset-code). Only its hash is kept; a code is deleted when used, when it expires, or when a newer one replaces it.
- `static const char *const SDB_SCHEMA_V7 =` — Part 8: message storage moves to append-only mmap segment logs. Keep a tiny channel_blobs table for attachment visibility/GC and drop reactions' FK onto SQLite messages(id) so reactions work against segment-stored messages.
- `static const char *const SDB_SCHEMA_V8 =` — Part 9: E2EE public key directory (signed Ed25519 + X25519 bundles per user).
- `static const char *const SDB_SCHEMA_V9 =` — Part 10: Sender Key distribution mailbox. Each row is one opaque, pairwise-sealed Sender Key addressed to one recipient; the hub never sees a chain key. Rows outlive a recipient's absence so an offline member can still decrypt the history of every epoch it was a member for.
- `static const char *const SDB_SCHEMA_V10 =` — Part 12 (protocol v11): minimal zero-knowledge metadata for threads, edits, and deletion tombstones. Stores only numeric IDs, counts, timestamps, and flags — never plaintext.
- `static const char *const SDB_SCHEMA_V11 =` — Part 13 (protocol v12): workspace invite codes. Only a domain-separated BLAKE2b hash of each code is stored (like reset codes): a leaked database yields no usable invites. creator_id 0 = the operator (CLI).
- `static const char *const SDB_SCHEMA_V12 =` — Part 14A (protocol v13): channel pins (capped per channel by the hub) and per-(user, channel) read cursors. Ids only: message bodies stay ciphertext in the segment log. Typing indicators are ephemeral and never stored.
- `static const char *const SDB_SCHEMA_V13 =` — Part 14B (protocol v13): scheduled E2EE message queue and per-user encrypted personal bookmark/reminder sync blob.
- `static const char *const SDB_SCHEMA_V14 =` — Part 15 (protocol v14): rich profile extras (stored in their validated wire form and re-checked on load), account deletion (the row and its name stay so ids and history remain consistent), user groups (members as big-endian u64 ids, at most 256), TOTP 2FA (recovery codes hashed, the last accepted step and the failure window persisted so a restart forgives nothing) and the opaque recovery-key identity backup.
- `static const char *const SDB_SCHEMA_V15 =` — Part 16 (protocol v15): channel kind (0 named, 1 DM, 2 group DM), visibility (existing channels were invite-only, so they become private; the server's own #general becomes public), topic, description, archive and delete marks (a deleted row keeps its id; its name is freed), the member epoch (bumped on every departure), guest accounts and guest invites, the per-channel E2EE document log and the sealed sidebar layout.
- `static const char *const SDB_SCHEMA_V16 =` — Part 21 (protocol v19): roles (0 member, 1 admin, 2 owner; guests keep guest_kind), admin bans (reversible, unlike the owner's own deletion), per-user quota overrides (0 = the hub default), the identity provider subject an SSO account signs in as, channel posting policy and managers, the append-only hash-chained audit log (triggers refuse UPDATE and DELETE), reported messages (the decrypted copy stays sealed to the admins' keys), retention rules (channel 0 = the workspace default) and information barriers between two user groups (lower group id first).
- `static ErrCode sdb_migrate_step(ServerDb *db, const char *sql) {` — One transaction per step so a crash cannot leave a half-migrated schema.

## `retention.c`
- `#define RETENTION_MAX_SURVIVORS   (1u << 20)` — Attachment mentions kept in memory per channel.
- `static bool retention_on_removed(const SegRecordView *rec, void *userdata) {` — Step 1: purge expired records
- `return ERR_OK;` — Keep forever (an out-of-range rule never deletes).
- `typedef struct {` — Step 2: attachment rows of records that are gone
- `bool is_truncated;` — Too many to hold: keep every row (safe side).
- `static bool sha_set_has(const ShaSet *set, const uint8_t sha[ATTACH_SHA256_BYTES]) {` — After sha_set_sort.
- `static bool retention_collect_survivor(const SegRecordView *rec, void *userdata) {` — Stored records are frames the hub encoded itself; they are decoded with the same strict decoder as wire input all the same.
- `static ErrCode retention_remove_blob(const RetentionJob *job, const SdbBlobRef *blob, Retenti...` — Step 3: orphaned blobs
- `err = sdb_delete_blob(job->db, blob->sha256);` — Rows first: a failed unlink leaves only a file.

## `retention.h`
- `#define RETENTION_DAY_MS        (24ll * 60 * 60 * 1000)` — Part 21: message retention and blob garbage collection.
- `#define RETENTION_DAY_MS        (24ll * 60 * 60 * 1000)` — 1. Each channel's rule (its own, else the workspace default) gives a cutoff; segment_log purges older records (whole segments deleted, mixed ones compacted). 2. In channels that lost records, attachment rows (channel_blobs) that no surviving record mentions any more are removed. 3. Blobs older than the grace period that nothing references any more (no attachment, emote, avatar or scheduled message) are deleted from disk and the database. Active references are never touched: the reference check is a single SQL query over every kind of reference.
- `#define RETENTION_DAY_MS        (24ll * 60 * 60 * 1000)` — The caller (hub thread, or a test) skips the whole run under legal hold.
- `#define RETENTION_BLOB_GRACE_MS RETENTION_DAY_MS` — Uploads not yet sent are kept a day.
- `uint32_t days;` — PROTO_RETENTION_KEEP_FOREVER: never expires.
- `uint32_t default_days;` — 0 = keep forever.
- `const RetentionRule *rules;` — Per-channel overrides (any order).
- `int64_t blob_grace_ms;` — 0 = RETENTION_BLOB_GRACE_MS.
- `void (*on_record_removed)(uint64_t author_id, uint64_t bytes, void *ctx);` — Quota bookkeeping (optional): a removed record's author and size; a removed blob's uploaders and size.
- `uint32_t retention_days_for(const RetentionJob *job, uint64_t channel_id);` — The effective rule for a channel (0 = keep forever).

## `segment_compact.c`
- **File overview:** Retention purge: copies the surviving records of a segment to `<name>.tmp`, fsyncs it, renames it over the original (so a crash leaves either the old or the new file), rebuilds the index, and deletes segments with no survivors.
- `static ErrCode seg_purge_scan(const SegFile *seg, uint64_t channel_id, int64_t cutoff_ms,` — Counts (and shows the visitor) the records older than the cutoff.
- `(void)on_removed(&rec, ctx);` — Every removed record is shown; no early stop.
- `static ErrCode seg_reindex(SegFile *seg, uint64_t channel_id) {` — Rebuilds a segment's counters and sparse index from its mapped bytes.
- `static ErrCode seg_write_survivors(const SegFile *seg, uint64_t channel_id, int64_t cutoff_ms...` — Writes the header and every surviving record of `seg` into a new file.
- `plat_unlink(tmp);` — A leftover from a crash mid-compaction.
- `seg_unmap(seg);` — The old file stays valid until the rename: a crash before it loses nothing.
- `(void)seg_remap(seg, (size_t)seg->valid_bytes);` — Keep serving the old file.
- `out_report->files_removed++;` — The next segment slid into slot s.

## `segment_format.c`
- **File overview:** The on-disk format: segment file names (channel id + sequence), the file header, CRC-checked record encoding/decoding, bounded `pwrite` loops and mmap mapping that grows in `SEGLOG_MAP_CHUNK` steps.
- `size_t seglog_record_size(size_t payload_len) {` — Low-level file & path helpers
- `void seg_encode_file_header(uint64_t channel_id, uint32_t seq,` — Header & record encoding / decoding
- `bool seg_decode_record(const uint8_t *base, uint64_t limit_bytes, uint64_t offset,` — Parses one record header + payload view directly from an mmap'd region. When `verify_crc` is true (boot recovery), verifies the trailing IEEE CRC-32.

## `segment_log.c`
- `size_t seg_find_channel_pos(const SegmentLog *log, uint64_t channel_id, bool *out_foun...` — Channel table (sorted by channel_id)
- `static ErrCode seg_create_new(SegmentLog *log, uint64_t channel_id, uint32_t seq,` — Segment creation, sealing & boot recovery
- `static ErrCode seg_lock_directory(SegmentLog *log) {` — Public lifecycle
- `static ErrCode seg_lock_directory(SegmentLog *log) {` — Part 22: only one process may own a segment directory. Two writers would interleave appends and truncate each other's "torn" tails on recovery, and an offline export racing a live hub would read half-written segments.
- `plat_close(log->lock_fd);` — Releases the directory lock.
- `static ErrCode seg_prepare_active(SegmentLog *log, SegChannel *ch, uint64_t rec_size,` — Append
- `if (active->record_count > 0 && active->valid_bytes + rec_size > log->max_segment_bytes) {` — Rotate when adding this record would exceed max_segment_bytes, as long as the current segment already holds at least one record.
- `static void seg_encode_record(uint8_t *buf, const SegRecordHead *head, ByteSlice payload) {` — Assemble header + opaque payload + CRC32 in one contiguous buffer so pwrite commits the whole record in a single syscall.
- `uint64_t seglog_max_message_id(const SegmentLog *log) {` — Accessors
- `size_t seglog_channel_ids(const SegmentLog *log, uint64_t *out, size_t cap) {` — Retention (Part 21): purge and compaction
- `size_t seglog_channel_ids(const SegmentLog *log, uint64_t *out, size_t cap) {` — Expired records are removed a whole segment at a time: a segment whose records have all expired is deleted; a segment holding both is rewritten with only the survivors (copied byte for byte, CRCs included) into a temp file that atomically replaces it. Message ids stay strictly increasing per channel, so readers and boot recovery are unaffected.
- `ErrCode seg_account_record(SegmentLog *log, SegChannel *ch, SegFile *seg, uint64_t message_id, uint64_t offset,` — Shared by append and recovery so a recovered segment has exactly the same index entries, id range and totals as one written live. It does not move `valid_bytes`; each caller does that once the record is known to be on disk.

## `segment_log.h`
- `#define SEGLOG_FILE_HEADER_BYTES   32u` — Append-only mmap binary segment log for channel message history (Part 8).
- `#define SEGLOG_FILE_HEADER_BYTES   32u` — Each channel stores its opaque binary frames sequentially in rolling segment files (`ch-<channel_id_hex16>-<seq_hex08>.seg`) paired with an in-memory sparse index (`message_id -> file_offset`, one entry per SEGLOG_INDEX_STRIDE records). Historical scrollback (`seglog_visit_after`) performs a binary search on the sparse index and yields zero-copy ByteSlice views straight out of the mmap'd segment without SQLite query overhead or heap allocations.
- `#define SEGLOG_FILE_HEADER_BYTES   32u` — Crash safety: every record ends with an IEEE CRC-32 over its header and payload. On boot (`seglog_open`), every segment is validated sequentially; any torn/corrupt tail record or preallocated zero padding is truncated cleanly without losing prior committed history.
- `#define SEGLOG_FILE_HEADER_BYTES   32u` — Content agnostic: the storage engine treats record payloads as opaque bytes and never inspects or parses message contents.
- `#define SEGLOG_FILE_HEADER_BYTES   32u` — Threading: single-threaded (owned exclusively by the hub thread).
- `const char *dir;` — Segment directory (created mode 0700 if absent).
- `uint64_t max_segment_bytes;` — 0 = SEGLOG_DEFAULT_MAX_BYTES; else >= SEGLOG_MIN_MAX_BYTES.
- `bool sync_on_append;` — true = fsync every append; false = page cache + fsync on rotate/close.
- `typedef struct {` — Zero-copy view of one persisted record directly inside an mmap'd segment. `payload.ptr` is valid for the duration of the visitor callback only.
- `typedef bool (*SegRecordVisitor)(const SegRecordView *record, void *userdata);` — Return false to stop scanning early.
- `typedef void (*SegBootVisitor)(uint64_t author_id, uint64_t record_bytes, void *userdata);` — Invoked once per valid record recovered during seglog_open so the caller (hub) can reconstruct per-user storage quota totals in the same boot pass.
- `ErrCode seglog_open(const SegLogConfig *config, SegBootVisitor on_boot_record, void *boot_ctx,` — Opens (or creates) the segment directory, validates every segment's CRC32, truncates torn tails, and rebuilds the in-memory sparse indexes.
- `void seglog_close(SegmentLog **log);` — Trims preallocated tail padding, fsyncs active segments, unmaps and frees.
- `size_t seglog_record_size(size_t payload_len);` — Exact on-disk byte size of a record carrying `payload_len` payload bytes. Used for per-user byte quota checks prior to disk append.
- `ErrCode seglog_append(SegmentLog *log, uint64_t channel_id, uint64_t message_id, uint64_t aut...` — Appends one opaque binary frame to `channel_id`'s active segment, rotating when max_segment_bytes is reached. `message_id` must be strictly greater than the channel's previous message_id.
- `ErrCode seglog_visit_after(const SegmentLog *log, uint64_t channel_id, uint64_t after_id,` — Visits up to `limit` records in `channel_id` with message_id > after_id, in ascending message_id order, reading directly from mmap via the sparse index.
- `bool seglog_has_message(const SegmentLog *log, uint64_t channel_id, uint64_t message_id);` — True if `message_id` exists in `channel_id` (O(log S + stride) mmap lookup).
- `typedef struct {` — --- Retention (Part 21) ---
- `ErrCode seglog_purge_before(SegmentLog *log, uint64_t channel_id, int64_t cutoff_ms, SegRecor...` — Removes every record of channel_id whose timestamp is before cutoff_ms: fully expired segments are deleted, mixed ones rewritten with only their survivors (atomic rename). on_removed (optional) sees each removed record first; its return value is ignored. Message ids keep increasing, so later appends are unaffected.
- `size_t seglog_channel_ids(const SegmentLog *log, uint64_t *out, size_t cap);` — The channels that hold at least one segment (up to cap); returns the count.

## `segment_log_internal.h`
- **File overview:** Private to the segment_*.c files: `struct SegmentLog`, the per-channel and per-file index types, format constants and the helpers the files share. Not part of the SegmentLog API (`segment_log.h`).
- `PlatFileMap mapping;` — Read-only view of the first mapped_bytes.
- `const uint8_t *map;` — == mapping.ptr
- `#define SEGLOG_NAME_LEN      32u` — "ch-" (3) + 16 hex + "-" (1) + 8 hex + ".seg" (4)
- `#define SEGLOG_RECORD_MAGIC  0x52454331u` — "1CER" / "REC1" in little-endian.
- `SegChannel *channels;` — Sorted by channel_id for binary search.
- `uint8_t *write_buf;` — Reusable scratch buffer for atomic single-pwrite appends (zero per-append malloc).
- `int lock_fd;` — Holds the directory's exclusive lock while open (-1 = none).

## `segment_read.c`
- **File overview:** The mmap reader: the sparse index (one entry every `SEGLOG_INDEX_STRIDE` records) finds where to start, then `seglog_visit_after` hands records to the caller straight out of the mapping (zero-copy scrollback).
- `static uint64_t seg_sparse_start_offset(const SegFile *seg, uint64_t target_id) {` — Sparse-index binary search & mmap range reads
- `static uint64_t seg_sparse_start_offset(const SegFile *seg, uint64_t target_id) {` — Returns the file offset of the last sparse index entry with message_id <= target, or SEGLOG_FILE_HEADER_BYTES if target precedes the first indexed entry.
- `static size_t seg_find_first_segment(const SegChannel *ch, uint64_t after_id) {` — First segment index whose max_msg_id > after_id (binary search).

## `segment_recover.c`
- **File overview:** Crash recovery at open: deletes leftover compaction `.tmp` files, replays every segment record by record, truncates (and fsyncs) each file after its last valid record, and drops segments left with no records.
- `static ErrCode seg_recover_one(SegmentLog *log, const DiscoveredSeg *disc,` — Scans one segment file sequentially on boot, verifying CRC32 on every record, rebuilding its sparse index, and truncating any torn tail or zero padding.
- `if (!seg_bytes_all_zero(seg->map + offset, (size_t)(file_size - offset))) {` — Distinguish clean preallocated zero-padding (abrupt SIGKILL between appends) from a torn/corrupted record tail.
- `seg_file_destroy(&seg, false);` — No valid records in this segment (e.g. crash before first append). Remove the empty file so every recovered segment has strictly increasing [min_msg_id, max_msg_id] ranges.
- `static void seg_remove_stale_tmp(const SegmentLog *log, const char *name) {` — A compaction interrupted by a crash leaves "<segment>.tmp"; the segment itself is intact, so the temp file is simply removed.

## `server_db.c`
- `static void sdb_make_private(const char *path) {` — The WAL holds recent rows and exists only once the database is in use. SQLite gives it the database's mode on POSIX but not its access list on Windows, so it is restricted here.
- **File overview:** Core of the ServerDb repository layer: open/close (WAL, foreign keys, migrations), the prepared-statement registry (`SDB_TABLES`: every repository's `SdbStmtSql` list is prepared into one cache; an id registered twice or never registered fails `sdb_open`), transactions, backup, integrity check and the shared bind/column helpers.
- `{SDB_STMT_META_GET,` — --- Part 5: accounts and profiles ---
- `ErrCode sdb_exec(ServerDb *db, const char *sql) {` — Open / migrate
- `char *message = NULL;` — Only ever called with the compile-time constant strings in this file.
- `if (path[0] != ':') {` — The file holds token hashes: keep it private to the server's user.
- `err = sdb_exec(db, "PRAGMA synchronous = NORMAL; PRAGMA foreign_keys = ON; PRAGMA busy_timeou...` — busy_timeout: `clack_server --reset-code` may write while the hub runs; either side waits briefly for the other's (tiny) write.
- `sqlite3_finalize(ctx->stmts[i]);` — NULL-safe.
- `sqlite3_stmt *sdb_stmt(ServerDb *db, SdbStmt which) {` — Helpers
- `ErrCode sdb_step_write(ServerDb *db, sqlite3_stmt *stmt, int bind_rc, uint64_t *out_id) {` — Runs a write statement whose parameters are already bound.
- `uint64_t sdb_column_u64(sqlite3_stmt *stmt, int column) {` — Reads
- `ErrCode sdb_meta_get(ServerDb *db, const char *key, uint8_t *out, size_t len, bool *out_found) {` — hub_meta
- `sqlite3_reset(stmt);` — Also drops SQLite's copy of the value.
- `ErrCode sdb_backup_to(ServerDb *db, const char *dest_path) {` — SQLite's online backup API copies a consistent snapshot page by page while the hub keeps writing (WAL readers never block the writer).
- `do {` — Small steps with short sleeps let a running hub keep writing; a database locked for over ~30 s fails the backup instead of hanging.
- `if (err == ERR_OK && sqlite3_exec(dest, "PRAGMA journal_mode=DELETE", NULL, NULL, NULL) != SQ...` — A self-contained file: no -wal/-shm companions, so it can be copied anywhere and verified read-only.
- `ErrCode sdb_check_integrity(const char *path) {` — Opened read-only: verifying a backup never modifies it.
- `ErrCode sdb_write_ids(ServerDb *db, SdbStmt which, uint64_t a, uint64_t b) {` — Two-id write (both must fit SQLite's signed integers).
- `bool sdb_copy_hash(sqlite3_stmt *stmt, int column, uint8_t out[SDB_AUDIT_HASH_BYTES]) {` — Audit log

## `server_db.h`
- `#define SDB_TOKEN_HASH_BYTES 32u` — The hub's authoritative store (schema in documentation/db_schema.md). Every query is a prepared statement with bound parameters. Used only by the hub thread.
- `#define SDB_TOKEN_HASH_BYTES 32u` — Message ids come from SQLite's AUTOINCREMENT rowid: strictly increasing and never reused, which is what gives every client the same message order.
- `#define SDB_PASSWORD_HASH_CHARS 128u` — Including the NUL (= AUTH_PASSWORD_HASH_CHARS).
- `const uint8_t *token_hash;` — SDB_TOKEN_HASH_BYTES
- `bool has_password;` — Part 5. Text is NOT validated here: the hub checks it like wire input.
- `AvatarPair avatar;` — has_avatar false when the columns are absent or malformed.
- `bool has_e2ee_key;` — Part 9: published signed E2EE identity bundle.
- `ByteSlice profile_extras;` — Part 15: profile extras in wire form (NOT validated here; may be empty) and whether the account was deleted.
- `uint8_t guest_kind;` — Part 16: ProtoGuestKind (NOT validated here).
- `uint64_t remote_global_id;` — Part 16: non-zero for a federated person.
- `uint64_t dm_user_ids[2];` — Direct messages only: the two users, lower id first. {0, 0} for a named channel. NOT validated here (the hub checks them on load).
- `uint64_t creator_id;` — 0: created by the server (#general). Part 10: may remove members.
- `uint8_t kind;` — Part 16. NOT validated here (the hub checks them on load).
- `uint8_t kind;` — 0 named, 1 DM, 2 group DM.
- `uint8_t visibility;` — 0 public, 1 private.
- `StrSlice body;` — May be empty when has_attachment.
- `Attachment attachment;` — Re-validated when read.
- `typedef void (*SdbUserVisitor)(const SdbUser *user, void *userdata);` — Slices are only valid during the callback. Rows arrive in ascending id order.
- `typedef bool (*SdbMessageVisitor)(const SdbMessage *msg, void *userdata);` — Return false to stop early.
- `typedef struct {` — --- Emotes and reactions (Part 4) ---
- `const uint8_t *sha256;` — ATTACH_SHA256_BYTES
- `ErrCode sdb_meta_get(ServerDb *db, const char *key, uint8_t *out, size_t len, bool *out_found);` — --- Accounts, sessions and profiles (Part 5) ---
- `ErrCode sdb_meta_get(ServerDb *db, const char *key, uint8_t *out, size_t len, bool *out_found);` — Small hub-wide secrets and settings (identity key, token key). out_found false when the key is absent; ERR_BUFFER_TOO_SMALL when the stored value is not exactly `len` bytes long.
- `#define SDB_MAX_SENDER_KEY_BYTES 512u` — --- Membership removal & Sender Key mailbox (Part 10) ---
- `#define SDB_MAX_SENDER_KEY_BYTES 512u` — Matches PROTO_MAX_SENDER_KEY_BYTES.
- `uint64_t row_id;` — Bootstrap cursor: strictly increasing per recipient.
- `typedef struct {` — --- Part 12 (protocol v11): zero-knowledge message metadata ---------------- Tracks ONLY numeric IDs, timestamps, counts, and flags — never plaintext.
- `uint8_t msg_kind;` — ProtoMsgKind: 0=POST, 1=EDIT, 2=DELETE
- `uint64_t parent_id;` — 0 = top-level; non-zero = thread reply
- `uint64_t target_message_id;` — non-zero for EDIT/DELETE
- `#define SDB_INVITE_HASH_BYTES 32u` — --- Part 13 (protocol v12): workspace invites ---------
- `uint64_t creator_id;` — 0 = operator (CLI).
- `int64_t expires_at_ms;` — 0 = never.
- `uint32_t max_uses;` — 0 = unlimited.
- `ErrCode sdb_ping(ServerDb *db);` — Health check (/healthz): the database answers a trivial query.
- `ErrCode sdb_begin(ServerDb *db);` — Groups several writes atomically (only compile-time constant SQL inside).
- `ErrCode sdb_backup_to(ServerDb *db, const char *dest_path);` — The underlying file path is needed by --backup; NULL for ":memory:". Online snapshot of the whole database into dest_path (SQLite backup API).
- `ErrCode sdb_check_integrity(const char *path);` — PRAGMA integrity_check on a database file, opened read-only.
- `typedef struct {` — --- Part 14A (protocol v13): pins & read cursors -------
- `uint64_t last_read_id;` — 0 = nothing read.
- `bool is_shared;` — Opted in to read receipts for this cursor.
- `#define SDB_MAX_E2EE_BYTES          16384u` — --- Part 14B (protocol v13): scheduled E2EE messages & personal bookmarks ---
- `#define SDB_MAX_E2EE_BYTES          16384u` — Matches PROTO_MAX_E2EE_BYTES.
- `#define SDB_MAX_BOOKMARK_BLOB_BYTES 32000u` — Matches PROTO_MAX_BOOKMARK_BLOB_BYTES.
- `#define SDB_TOTP_SECRET_BYTES     20u` — --- Part 15 (protocol v14): accounts, groups, 2FA, key backups ---
- `StrSlice name;` — NOT validated here.
- `ByteSlice member_ids;` — Big-endian u64s; NOT validated here.
- `uint8_t secret[SDB_TOTP_SECRET_BYTES];` — SECRET.
- `uint64_t last_step;` — Highest step accepted so far (replay guard).
- `uint32_t fail_count;` — Wrong codes in the current window.
- `int64_t fail_window_ms;` — Wall clock start of that window (0 = none).
- `#define SDB_MAX_DOC_OP_BYTES        16384u` — --- Part 16 (protocol v15): channels, documents, sidebar, guests ---
- `#define SDB_MAX_DOC_OP_BYTES        16384u` — Matches PROTO_MAX_DOC_OP_BYTES.
- `#define SDB_MAX_SIDEBAR_BLOB_BYTES  16000u` — Matches PROTO_MAX_SIDEBAR_BLOB_BYTES.
- `#define SDB_MAX_GUEST_CHANNELS      16u` — Matches PROTO_MAX_GUEST_CHANNELS.
- `uint8_t doc_kind;` — NOT validated when read.
- `ByteSlice ciphertext;` — Valid only during a visit.
- `typedef bool (*SdbDocOpVisitor)(const SdbDocOp *op, void *userdata);` — Return false to stop early. Rows arrive in ascending seq order.
- `#define SDB_AUDIT_HASH_BYTES        32u` — --- Part 21 (protocol v19): administration, moderation, retention ---
- `#define SDB_MAX_AUDIT_DETAIL_BYTES  200u` — Matches PROTO_MAX_AUDIT_DETAIL_BYTES.
- `#define SDB_MAX_REPORT_NOTE_BYTES   250u` — Matches PROTO_MAX_REPORT_NOTE_BYTES.
- `#define SDB_MAX_REPORT_SEALED_BYTES 16384u` — Matches PROTO_MAX_REPORT_SEALED_BYTES.
- `uint8_t role;` — NOT validated when read.
- `uint64_t quota_bytes;` — 0 = the hub default.
- `StrSlice sso_subject;` — Empty when the account has none. Valid during a visit.
- `StrSlice detail;` — Valid during a visit.
- `uint8_t reason;` — NOT validated when read.
- `StrSlice note;` — Valid during a visit only (empty in sdb_report_brief).
- `typedef bool (*SdbAuditVisitor)(const SdbAuditRow *row, void *userdata);` — Return false to stop early.
- `typedef bool (*SdbInviteVisitor)(const SdbInvite *invite, void *userdata);` — Return false to stop early. Rows arrive in ascending id order.
- `typedef bool (*SdbReactionVisitor)(const SdbReaction *reaction, void *userdata);` — Return false to stop early. Rows arrive in ascending seq order.

## `server_db_internal.h`
- **File overview:** Private to the ServerDb repositories (storage/ and every `db_*.c`): the `SdbStmt` id enum, the `SdbStmtSql`/`SdbStmtTable` registry types, each repository's `SDB_TABLE_*`, `sdb_migrate`, and shared bind/column helpers. Not part of the public ServerDb API.
- `SDB_STMT_META_GET,` — Part 5.
- `SDB_STMT_INSERT_CHANNEL_BLOB,` — Part 8: segment log integration (channel blob visibility + quota boot).
- `SDB_STMT_SET_USER_E2EE_KEY,` — Part 9: E2EE public identity key directory.
- `SDB_STMT_DELETE_MEMBER,` — Part 10: membership removal & Sender Key distribution mailbox.
- `SDB_STMT_INSERT_MSG_META,` — Part 12 (protocol v11): zero-knowledge thread & edit/delete metadata.
- `SDB_STMT_INSERT_INVITE,` — Part 13 (protocol v12): workspace invites & health.
- `SDB_STMT_COUNT_PINS,` — Part 14A (protocol v13): pins and read cursors.
- `SDB_STMT_COUNT_USER_SCHEDULED,` — Part 14B (protocol v13): scheduled E2EE messages and user bookmarks.
- `SDB_STMT_SET_PROFILE_EXTRAS,` — Part 15 (protocol v14): profile extras, deletion, groups, TOTP, key backups.
- `SDB_STMT_INSERT_GROUP_DM,` — Part 16 (protocol v15): channels, group DMs, documents, sidebar, guests.
- `sqlite3_stmt *sdb_stmt(ServerDb *db, SdbStmt which);` — Resets the statement and clears its bindings before handing it out.
- `ErrCode sdb_exec(ServerDb *db, const char *sql);` — Only ever called with compile-time constant SQL.
- `ErrCode sdb_step_write(ServerDb *db, sqlite3_stmt *stmt, int bind_rc, uint64_t *out_id);` — Runs a write whose parameters are bound (bind_rc: the last bind's result).
- `void sdb_read_user_profile(sqlite3_stmt *stmt, SdbUser *user);` — Fills the Part 5 fields of a LOAD_USERS row (columns 3..11).
- `int sdb_bind_blob_or_null(sqlite3_stmt *stmt, int index, ByteSlice bytes);` — Binds a blob, or NULL when empty.
- `void sdb_read_channel_v15(sqlite3_stmt *stmt, SdbChannel *channel);` — Fills the Part 16 fields of a LOAD_CHANNELS row (columns 5..12).
