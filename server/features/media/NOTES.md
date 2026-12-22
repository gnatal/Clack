# `server/features/media/` Notes

Blob uploads and downloads, custom emoji.

## `db_emoji.c`
- **File overview:** Custom emoji and reactions. Owns its SQL as a `SdbStmtSql` list (`SDB_TABLE_EMOJI`) that server_db.c prepares at open. Every query is a prepared statement with bound parameters; rows read back are validated like any stored input before they reach the wire.
- `ErrCode sdb_load_emotes(ServerDb *db, SdbEmoteVisitor visit, void *userdata) {` — Emotes and reactions (Part 4)
- `return sdb_step_write(db, stmt, rc, NULL);` — ERR_ALREADY_EXISTS: the name is taken.

## `db_emoji.h`
- `typedef bool (*SdbReactionVisitor)(const SdbReaction *reaction, void *userdata);` — Return false to stop early. Rows arrive in ascending seq order.
- `ErrCode sdb_insert_emote(ServerDb *db, StrSlice name, const uint8_t sha256[ATTACH_SHA256_BYTE...` — ERR_ALREADY_EXISTS when the name is taken.
- `ErrCode sdb_reaction_is_active(ServerDb *db, uint64_t message_id, uint64_t user_id, StrSlice...` — Whether user_id currently reacts to the message with `name`.
- `ErrCode sdb_reaction_names(ServerDb *db, uint64_t message_id, StrSlice name, uint32_t *out_di...` — Distinct reaction names active on a message, and whether `name` is one.
- `ErrCode sdb_set_reaction(ServerDb *db, uint64_t message_id, uint64_t user_id, StrSlice name,` — Stores a reaction change (insert or update) with its sequence number.
- `ErrCode sdb_visit_reactions_after(ServerDb *db, uint64_t channel_id, uint64_t after_seq, uint...` — Reaction changes in a channel with seq > after_seq, oldest first.

## `hub_blob.c`
- **File overview:** Attachments on the hub (Part 3): blob uploads and downloads on data connections, and SEND_ATTACHMENT on chat connections.
- **File overview:** Security model: Content addressing: a blob is stored under its SHA-256, which the hub recomputes while receiving. A blob whose bytes do not match is deleted. Proof of possession: a user may only post a blob they uploaded themselves (blob_owners). Knowing a digest is not enough, so a digest that leaks from one channel cannot be used to pull the file into another. Downloads are allowed only to owners and to members of a channel where the blob was posted. Everyone else gets NO_SUCH_BLOB, the same answer as for a digest that does not exist, so outsiders cannot probe for files. One upload and one download per data connection, at most HUB_MAX_DATA_CONNS_PER_USER data connections per user, sizes capped at ATTACH_MAX_BYTES before anything is written.
- `static void hub_send_blob_error(HubConn *conn, const uint8_t sha256[ATTACH_SHA256_BYTES],` — Helpers
- `static bool hub_blob_take_token(Hub *hub, HubConn *conn, const uint8_t *sha256) {` — Uploads share the user's token bucket with posts and invites, so a client cannot start uploads faster than it may post.
- `blob_writer_suspend(&conn->upload);` — Keep partial upload on disk so a reconnecting client can resume (Part 18).
- `static ErrCode hub_handle_blob_put(Hub *hub, HubConn *conn, const Packet *p) {` — Upload
- `uint64_t size = p->data.blob_put.size;` — 1..ATTACH_MAX_BYTES (decoder).
- `if (is_owned && owned_size == size && blob_store_stat(hub->blobs, sha, &stored_size) == ERR_O...` — Already proven by this user and still on disk: no need to resend.
- `if (!hub_quota_allows(hub, conn->user_index, size)) {` — Enforce per-user byte quota BEFORE opening/writing any temp file on disk.
- `uint64_t resume_offset = 0;` — Everyone else uploads the full bytes, even if the store already holds the same blob from another user: that is the proof of possession. Part 18 (v16): resume from verified partial file if this user started it before.
- `ErrCode err = blob_writer_finish(&conn->upload);` — Frees the writer either way.
- `return ERR_OK;` — Chunks still in flight after we refused or failed an upload: drop them. They cost nothing to ignore (no state, no allocation).
- `static ErrCode hub_handle_blob_get(Hub *hub, HubConn *conn, const Packet *p) {` — Download
- `static uint8_t chunk[PROTO_BLOB_CHUNK_BYTES];` — Hub thread only.
- `hub_end_download(conn);` — The file shrank or vanished underneath us.
- `return ERR_MALFORMED_PACKET;` — A data connection carries blob packets only.
- `ErrCode hub_handle_send_attachment(Hub *hub, HubConn *conn, const Packet *p) {` — SEND_ATTACHMENT (chat connection)

## `hub_emoji.c`
- **File overview:** Custom emotes and message reactions on the hub (Part 4).
- **File overview:** Security model: Reactions are a closed vocabulary: the name must be a standard emoji shortcode (core/emoji_data) or a registered emote. Arbitrary Unicode never becomes a reaction key, so reactions cannot carry spoofing text, and each message holds at most HUB_MAX_REACTIONS_PER_MESSAGE names. Reacting needs channel membership, and the message must belong to that channel; anything else gets FORBIDDEN, like other channel operations. Emotes are registered only from blobs the user uploaded (proof of possession, as for attachments), at most EMOTE_MAX_BYTES each and EMOTE_MAX_COUNT in total. The hub cannot decode images; clients treat emote bytes as hostile and enforce EMOTE_MAX_SIDE / EMOTE_MAX_FRAMES when decoding. Every change takes a token from the user's rate-limit bucket. Part 21: the workspace emoji policy may restrict adding to admins; admins delete and rename emotes (announced as EMOTE with is_deleted, or the same id under its new name). Deleting frees the name; the image blob is reclaimed by the next retention run once nothing uses it.
- `#define HUB_SYNC_REACTION_ROWS 1024u` — REACTION packets per sync query (one extra row detects "more").
- `static int32_t hub_find_emote(const Hub *hub, StrSlice name) {` — Emote registry
- `static void hub_load_emote_row(const SdbEmote *row, void *userdata) {` — Rows from disk are validated like network input.
- `static void hub_broadcast_emote(Hub *hub, const HubEmote *e) {` — Emotes are hub-wide: every chat connection hears about a new one. A connection still in bootstrap may get it twice; clients dedupe by id.
- `static bool hub_emote_add_allowed(Hub *hub, HubConn *conn, const Packet *p) {` — Checks done before the database insert; sends the refusal itself.
- `hub_send_error(conn, PROTO_ERR_NO_SUCH_BLOB, 0);` — Same answer as for posts.
- `int32_t hub_find_emote_by_id(const Hub *hub, uint64_t emote_id) {` — Administration (Part 21)
- `hub_broadcast_emote(hub, e);` — Same id, new name: clients replace it.
- `static bool hub_reaction_name_known(const Hub *hub, StrSlice name) {` — Reactions
- `static ErrCode hub_react_check(Hub *hub, HubConn *conn, const Packet *p, int32_t *out_channel...` — Membership, message ownership, vocabulary. Sends the refusal itself.
- `static ErrCode hub_react_within_cap(Hub *hub, HubConn *conn, const Packet *p, bool *out_ok) {` — Adding a NEW name to a message that already has the maximum is refused.
- `return err;` — Already in that state: nothing to store or announce.
- `hub_fan_out_message(hub, ch, &out);` — Same delivery rule as messages: only to connections that finished syncing the channel; the rest pick it up from their next SYNC.
- `typedef struct {` — Sync
- `if (row->message_id == 0 || row->user_id == 0 || row->seq == 0 || !emoji_name_is_valid(row->n...` — Rows that fail validation (a tampered database) are skipped, never sent.

## `media_api.h`
- `ErrCode hub_load_emotes(Hub *hub);` — --- Emotes and reactions (hub_emoji.c) ---
- `void hub_boot_emotes(Hub *hub, HubConn *conn);` — Bootstrap phase BOOT_EMOTES.
- `ErrCode hub_sync_reactions(Hub *hub, HubConn *conn, uint64_t channel_id, uint64_t after_seq,...` — Sends reaction changes in a channel after `after_seq` within `budget` bytes. Returns the last seq sent (or after_seq) and whether more remain.
- `ErrCode hub_handle_blob_put(Hub *hub, HubConn *conn, const Packet *packet);` — Blobs (hub_blob.c): routed directly by hub_routes.c, only on a data connection.
- `void hub_pump_download(Hub *hub, HubConn *conn);` — Streams the active download while the transmit buffer has room.
- `void hub_conn_release_transfers(Hub *hub, HubConn *conn);` — Aborts any upload and closes any download (connection teardown).
- `int32_t hub_find_emote_by_id(const Hub *hub, uint64_t emote_id);` — --- Emotes, Part 21 additions (hub_emoji.c) ---
- `ErrCode hub_emote_rename(Hub *hub, int32_t emote_index, StrSlice name);` — ERR_ALREADY_EXISTS when the name is taken; ERR_INVALID_ARG when invalid.

## `media_state.h`
- `#define HUB_MAX_REACTIONS_PER_MESSAGE 20u` — Distinct reaction names on one message (Part 4). Bounds the reaction row a client draws under each message and the work an abusive user can cause.
- `HubEmote *emotes;` — Registration order, EMOTE_MAX_COUNT capacity.
- `uint64_t last_reaction_seq;` — Highest reaction seq handed out.
- `ProtoEmojiPolicy emoji_policy;` — Part 21 (protocol v19).
