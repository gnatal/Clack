# `server/features/productivity/` Notes

Pins, scheduled messages, bookmarks and sidebar sync.

## `db_productivity.c`
- **File overview:** Pins, read cursors, scheduled messages and bookmarks. Owns its SQL as a `SdbStmtSql` list (`SDB_TABLE_PRODUCTIVITY`) that server_db.c prepares at open. Every query is a prepared statement with bound parameters; rows read back are validated like any stored input before they reach the wire.
- `[SDB_STMT_COUNT_USER_SCHEDULED] = "SELECT COUNT(*) FROM scheduled_messages WHERE user_id = ?1;",` — --- Part 14B (protocol v13): scheduled messages & user bookmarks ---
- `ErrCode sdb_count_user_scheduled(ServerDb *db, uint64_t user_id, uint32_t *out_count) {` — Part 14B: scheduled E2EE messages & encrypted personal bookmarks

## `db_productivity.h`
- `ErrCode sdb_add_pin(ServerDb *db, const SdbPin *pin, bool *out_added);` — out_added is false when the message was already pinned.
- `ErrCode sdb_remove_pin(ServerDb *db, uint64_t channel_id, uint64_t message_id, bool *out_remo...` — out_removed is false when the message was not pinned.
- `ErrCode sdb_list_pins(ServerDb *db, uint64_t channel_id, uint64_t after_message_id, SdbPin *out,` — Up to `cap` pins of a channel with message_id > after_message_id, ascending.
- `ErrCode sdb_list_read_cursors(ServerDb *db, uint64_t channel_id, uint64_t viewer_id, uint64_t...` — Cursors of a channel visible to `viewer_id` (their own, plus shared ones) with user_id > after_user_id, ascending by user id.
- `ErrCode sdb_delete_member_cursor(ServerDb *db, uint64_t channel_id, uint64_t user_id);` — A member left or was removed: their cursor goes with them.
- `ErrCode sdb_next_scheduled_due_ms(ServerDb *db, int64_t *out_due_ms);` — Returns 0 in *out_due_ms when there are no pending scheduled messages.
- `ErrCode sdb_next_due_scheduled(ServerDb *db, int64_t now_ms, SdbScheduledMeta *out_meta, uint...` — Fetches the earliest scheduled message with deliver_at_ms <= now_ms.

## `hub_productivity.c`
- **File overview:** Pins, typing indicators and read cursors (Part 14A, protocol v13).
- **File overview:** Security invariants: Every packet is checked against the sender's channel membership. Pins are capped per channel (HUB_MAX_PINS_PER_CHANNEL) and may only point at messages the segment log holds in that channel. TYPING is ephemeral: it is relayed to online members only, never written to the segment log or SQLite, and at most one per connection per HUB_TYPING_INTERVAL_MS is relayed; the rest are dropped silently. Read cursors never point past the highest message id issued.
- `static int32_t hub_member_channel(const Hub *hub, const HubConn *conn, uint64_t channel_id) {` — The channel index when the connection's user is a member, else -1.
- `static ErrCode hub_message_is_pinnable(Hub *hub, uint64_t channel_id, uint64_t message_id, bo...` — A message can be pinned when it lives in this channel and is not deleted.
- `ErrCode hub_handle_typing(Hub *hub, HubConn *conn, const Packet *p) {` — Ephemeral relay: other users' chat connections in the channel only.
- `if (ch < 0 || hub->channels[ch].is_archived ||` — Non-members and floods are dropped silently: typing is best-effort and an error reply would only amplify the traffic.
- `return ERR_OK;` — Clients coalesce cursors; a flood is just dropped.
- `hub_send_to_members(hub, ch, &update);` — Includes the user's own devices.
- `hub_send_to_user(hub, conn->user_index, &update);` — Private: own devices only.
- `static bool hub_boot_next_channel(Hub *hub, HubConn *conn) {` — Moves to the next member channel; true when every channel is done.
- `return count == HUB_BOOT_ROW_BATCH;` — A full batch: maybe more remain.
- `hub_boot_sidebar(hub, conn);` — Part 16: small, so it rides in the same step.
- `static Packet hub_scheduled_packet(uint64_t scheduled_id, uint64_t channel_id, int64_t delive...` — Part 14B: Scheduled E2EE messages & encrypted personal bookmark sync
- `if (user_idx < 0 || ch_idx < 0 || !hub_is_member(hub, user_idx, ch_idx)) {` — Security invariant: re-verify membership at delivery time. If the sender left or was kicked before deliver_at_ms, silently drop the message.
- `if (!hub_user_may_post(hub, user_idx, ch_idx, row->parent_id != 0)) {` — Part 21: the channel may have become announcement-only (or the author banned) since the message was scheduled.

## `productivity_api.h`
- `ErrCode hub_handle_pin_set(Hub *hub, HubConn *conn, const Packet *packet);` — --- Pins, typing, read cursors, scheduled messages & bookmarks (hub_productivity.c, Part 14) ---
- `void hub_boot_pins(Hub *hub, HubConn *conn);` — Bootstrap phases BOOT_PINS, BOOT_READ_CURSORS, and BOOT_BOOKMARKS.
- `void hub_scheduled_refresh_next(Hub *hub);` — Scheduled delivery timer tick & startup refresh.
- `void hub_productivity_init_conn(HubConn *conn, int64_t now_ms);` — Starts a connection's read-cursor bucket full.

## `productivity_state.h`
- `#define HUB_MAX_PINS_PER_CHANNEL   100u` — Messaging productivity (Part 14A). Pins per channel are capped so the bootstrap and the client's pin panel stay bounded. Typing indicators are ephemeral: at most one per connection per interval, extra ones are dropped silently (never an error, never stored). Read cursors get their own small per-connection bucket (clients coalesce them to about one a second).
- `#define HUB_BOOT_ROW_BATCH         32u` — Rows fetched per database call while bootstrapping pins / read cursors.
- `#define HUB_MAX_SCHEDULED_PER_USER 64u` — Messaging productivity (Part 14B): scheduled E2EE messages & personal sync.
- `int64_t next_scheduled_wall_ms;` — Messaging productivity (Part 14B).
- `int64_t next_scheduled_wall_ms;` — 0 when no scheduled messages are pending.
