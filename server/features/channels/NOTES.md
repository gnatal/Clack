# `server/features/channels/` Notes

Channels, membership, DMs and sender keys.

## `channels_api.h`
- `ErrCode hub_handle_leave_channel(Hub *hub, HubConn *conn, const Packet *packet);` — --- Membership removal & Sender Keys (hub_group.c, Part 10) ---
- `void hub_boot_sender_keys(Hub *hub, HubConn *conn);` — Bootstrap phase BOOT_SENDER_KEYS.
- `Packet hub_channel_packet(const Hub *hub, const HubChannel *channel);` — --- Channels (hub_channels.c, Part 16) --- The CHANNEL packet announcing a channel (the topic and description borrow the channel's storage).
- `void hub_announce_channel(Hub *hub, int32_t channel_index);` — Sends CHANNEL to every member's connections (after a change).
- `void hub_introduce_channel(Hub *hub, int32_t channel_index, int32_t user_index);` — Gives a user (all their connections) the channel and its member list.
- `ErrCode hub_join_member(Hub *hub, int32_t channel_index, int32_t user_index);` — Adds and persists a member, introduces the channel to them and tells the other members (and reveals people to guests on either side).
- `void hub_pump_directory(Hub *hub, HubConn *conn);` — Streams the public directory while the transmit buffer has room.
- `bool hub_refuse_if_archived(Hub *hub, HubConn *conn, int32_t channel_index);` — True (and an ARCHIVED error sent) when the channel is read-only.
- `ErrCode hub_note_departure(Hub *hub, int32_t channel_index);` — A member left or was removed: bump and persist the member epoch, then re-announce the channel to the remaining members.
- `ErrCode hub_remove_member(Hub *hub, int32_t channel_index, int32_t user_index, uint64_t by_us...` — hub_group.c: removes a member (any kind), tells everyone, bumps the epoch.
- `ErrCode hub_channel_set_archived(Hub *hub, int32_t channel_index, bool is_archived);` — --- Channels, Part 21 additions (hub_channels.c) ---

## `db_channels.c`
- **File overview:** Channels, DMs, group DMs, membership and sender keys. Owns its SQL as a `SdbStmtSql` list (`SDB_TABLE_CHANNELS`) that server_db.c prepares at open. Every query is a prepared statement with bound parameters; rows read back are validated like any stored input before they reach the wire.
- `{SDB_STMT_DELETE_MEMBER,` — --- Part 10 ---
- `{SDB_STMT_PUT_SENDER_KEY,` — A re-sent epoch replaces the old row (and gets a new id, so it is delivered again on the next bootstrap).
- `{SDB_STMT_PRUNE_SENDER_KEYS,` — Keeps only the newest ?4 epochs per (channel, sender, recipient).
- `{SDB_STMT_INSERT_GROUP_DM,` — --- Part 16 (protocol v15) ---
- `sdb_read_channel_v15(stmt, &channel);` — Columns 5..12.
- `ErrCode sdb_insert_dm_channel(ServerDb *db, uint64_t lo, uint64_t hi, uint64_t creator_id, in...` — One transaction: a DM never exists without both of its members.
- `static bool sdb_read_sender_key(sqlite3_stmt *stmt, SdbSenderKey *out) {` — Copies one SELECT row; false when a column is out of range (corrupt file).
- `for (;;) {` — Skips (rather than stops at) a malformed row, so one corrupt row cannot hide every later key.
- `static ErrCode sdb_write_channel(ServerDb *db, SdbStmt which, uint64_t channel_id) {` — One-parameter write keyed by channel id.
- `void sdb_read_channel_v15(sqlite3_stmt *stmt, SdbChannel *channel) {` — Loading
- `static ErrCode sdb_insert_group_dm_row(ServerDb *db, StrSlice key_name, uint64_t creator_id,...` — Channel lifecycle
- `static ErrCode sdb_mark_channel_deleted(ServerDb *db, uint64_t channel_id, int64_t now_ms) {` — A deleted channel's name becomes "#deleted-<id>": unique, and impossible to create ('#' is not a channel name character), so the name is free.

## `db_channels.h`
- `ErrCode sdb_insert_channel(ServerDb *db, StrSlice name, uint64_t creator_id, uint8_t visibili...` — creator_id 0 = created by the server (e.g. #general). visibility: 0 public, 1 private (Part 16).
- `ErrCode sdb_insert_dm_channel(ServerDb *db, uint64_t lo, uint64_t hi, uint64_t creator_id, in...` — The DM between users lo <= hi (equal: notes to self), with its members. ERR_DB when that pair already has one (unique index).
- `ErrCode sdb_remove_member(ServerDb *db, uint64_t channel_id, uint64_t user_id);` — Removes the membership row and every Sender Key the user sent or received in that channel, atomically.
- `ErrCode sdb_put_sender_key(ServerDb *db, uint64_t channel_id, uint64_t sender_id, uint64_t re...` — Stores one opaque Sender Key for a recipient, keeping only the newest `keep_epochs` per (channel, sender, recipient).
- `ErrCode sdb_next_sender_key(ServerDb *db, uint64_t recipient_id, uint64_t after_row_id, bool...` — The recipient's next stored Sender Key after `after_row_id` (*out_found false at the end).
- `ErrCode sdb_insert_group_dm(ServerDb *db, StrSlice key_name, uint64_t creator_id, int64_t now...` — A group DM keyed by `key_name` (unique; derived from its member set) and its members (the creator included), in one transaction.
- `ErrCode sdb_set_channel_archived(ServerDb *db, uint64_t channel_id, int64_t archived_at_ms);` — archived_at_ms 0: unarchive.
- `ErrCode sdb_convert_group_dm(ServerDb *db, uint64_t channel_id, StrSlice name, uint64_t creat...` — Group DM -> private named channel created by creator_id.
- `ErrCode sdb_delete_channel(ServerDb *db, uint64_t channel_id, int64_t now_ms);` — Marks the channel deleted (its name is freed) and removes its members, pins, read cursors, Sender Keys and documents, in one transaction.

## `hub_channel_create.c`
- **File overview:** Creating channels, inviting members and opening DMs. Every operation checks the caller's membership and rights on the server before touching state.
- `static ErrCode hub_add_member(Hub *hub, int32_t channel_index, int32_t user_index) {` — Adds a membership in the database and in memory.
- `hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);` — Part 16: guests never create.
- `return err;` — Storage failure: drop the connection, keep serving others.
- `bool is_fixed = ch >= 0 && (hub->channels[ch].is_dm || hub->channels[ch].is_group_dm);` — "No such channel" and "not a member" get the same answer, so outsiders cannot probe which channel ids exist. A DM stays between its two users: inviting into one is refused alike. Part 16: group DMs keep their member set and guests never invite.
- `return ERR_OK;` — Idempotent.
- `hub_send_error(conn, PROTO_ERR_INFO_BARRIER, channel_id);` — Part 21.
- `ProtoGuestKind guest = hub->users[target].guest_kind;` — A single-channel guest stays in its one channel; a multi-channel guest may be added, but only by the channel's creator.
- `if (target < 0 || !hub_user_can_see(hub, conn->user_index, target)) {` — Part 16: a guest may only DM people it can see (and nobody can tell a hidden user from a missing one).
- `hub_send_error(conn, PROTO_ERR_INFO_BARRIER, 0);` — Part 21.
- `return err;` — Storage failure: drop the connection, keep serving others.
- `ErrCode hub_handle_open_dm(Hub *hub, HubConn *conn, const Packet *p) {` — Direct messages: any user may open one with any other user (or with themselves, for notes). The first OPEN_DM creates it and introduces it to both users; later ones only re-announce it to the asker, which is what lets their client switch to it.

## `hub_channels.c`
- **File overview:** Part 16 (protocol v15): public/private channels, the channel browser, topics and descriptions, rename / archive / delete, and group DMs.
- **File overview:** Security model: Every change is authorized here. Creator only: rename, visibility, archive, unarchive, delete (#general has creator 0: nobody). Part 21: the channel's managers may do the same except delete; workspace admins and owners may do all of it in any channel. Topic and description: any member who is not a guest. DMs and group DMs are never updated (a group DM is converted instead). Guests never browse, join, create or update channels. "No such channel", "private" and "not a member" get the same answer, so outsiders cannot probe which channel ids exist. An archived channel is read-only (hub_refuse_if_archived is checked by every handler that would add to it). A deleted channel keeps its slot (ids stay sorted) but has no members, no name and is never announced again.
- `Packet hub_channel_packet(const Hub *hub, const HubChannel *channel) {` — Packets and introductions
- `p.data.channel.flags |= (uint8_t)PROTO_CHANNEL_SHARED;` — Members bind crypto_id.
- `p.data.channel.posting_policy = channel->posting_policy;` — Part 21 (v19).
- `return err;` — Storage failure: drop the connection, keep serving others.
- `hub_guest_reveal_channel(hub, channel_index, user_index);` — Guests learn who they can now see before any MEMBER names them.
- `hub_fed_on_member(hub, channel_index, user_index, true);` — Part 16: the peer hub learns them.
- `ErrCode hub_handle_channel_list_public(Hub *hub, HubConn *conn) {` — Channel browser and self-join
- `conn->is_listing_directory = true;` — A new request restarts the listing (the client wants a fresh view).
- `static bool hub_directory_lists(const Hub *hub, const HubConn *conn, int32_t channel_index) {` — Public channels, plus private ones the asker belongs to (Part 21: every named channel for an admin's console listing).
- `hub_introduce_channel(hub, ch, conn->user_index);` — Idempotent: lets the client switch.
- `hub_send_error(conn, PROTO_ERR_INFO_BARRIER, channel_id);` — Part 21.
- `static bool hub_update_is_creator_only(ProtoChannelUpdateOp op) {` — CHANNEL_UPDATE
- `static int32_t hub_updatable_channel(Hub *hub, HubConn *conn, const Packet *p) {` — The channel this update may change, or -1 (an error has been sent).
- `return ERR_OK;` — Same name: nothing to do.
- `ErrCode hub_channel_delete(Hub *hub, int32_t ch, uint64_t by_user_id) {` — Members are told first (while they still are members), then everything in memory forgets the channel.
- `hub_announce_channel(hub, ch);` — Every member sees the new state (the asker included).
- `static bool hub_group_dm_members(const Hub *hub, int32_t self_index, ByteSlice others, uint64...` — Group DMs
- `static bool hub_group_dm_members(const Hub *hub, int32_t self_index, ByteSlice others, uint64...` — The full member set (asker included), ascending, or false when someone is unknown, deleted or hidden from the asker (all answered alike).
- `if (id == self_id || index < 0 || hub->users[index].is_deactivated || hub->users[index].is_re...` — Part 16: remote (federated) people only take part in their shared channel.
- `static void hub_group_dm_key(const uint64_t *ids, size_t count, char out[64]) {` — "@gdm-" + the first 16 bytes (hex) of SHA-256 over the member ids: a unique name column value no #channel can ever have ('@' is not allowed).
- `return err;` — Storage failure: drop the connection, keep serving others.
- `hub_send_error(conn, PROTO_ERR_INFO_BARRIER, 0);` — Part 21.
- `hub_send(conn, &channel);` — Lets the asker's client switch to it.
- `ErrCode hub_handle_convert_group_dm(Hub *hub, HubConn *conn, const Packet *p) {` — Any member may turn a group DM into a private #channel they then own. Its history, members and keys stay; from then on people can be invited.

## `hub_group.c`
- **File overview:** Part 10: leaving and removing channel members, and relaying Sender Keys.
- **File overview:** Security model: Membership changes are authorized here, on the hub: anyone may leave a #channel they belong to (except the default one), and only a channel's creator may remove someone else. DMs never change membership. Sender Keys are opaque ciphertext sealed pairwise between two members (documentation/sender_keys.md). The hub checks that sender and recipient are both members, stores the blob for offline recipients, and forwards it. It can never read a chain key. A removed member stops receiving fan-out and SYNC immediately (the membership bit is cleared before anyone is told), and every remaining member is told so their clients rotate their own Sender Keys.
- `ErrCode hub_remove_member(Hub *hub, int32_t channel_index, int32_t user_index, uint64_t by_us...` — Removes the membership in the database and memory, stops live delivery to the user's connections, and tells the remaining members and the user.
- `err = sdb_delete_member_cursor(hub->db, channel->id, user->id);` — Part 14A.
- `hub_send_to_members(hub, channel_index, &left);` — The remaining members.
- `hub_send_to_user(hub, user_index, &left);` — And the one who is gone.
- `hub_fed_on_member(hub, channel_index, user_index, false);` — Part 16: their hub stops relaying.
- `return hub_note_departure(hub, channel_index);` — Part 16: documents written from now on need a key the departed member never saw.
- `static int32_t hub_changeable_channel(Hub *hub, HubConn *conn, uint64_t channel_id) {` — The #channel the connection's user may change membership in, or -1 (an error has been sent). Unknown, not-a-member, DM, group DM (Part 16: a fixed set; convert it to change members) and #general look alike.
- `if (recipient < 0 || !hub_is_member(hub, recipient, ch)) {` — A key for someone who just left (or never was a member) is dropped quietly: the sender's view of the member list may lag by one event. Part 15: a key addressed to oneself reaches the account's other devices (they share the identity) and waits in the mailbox for a device linked later.
- `hub_fed_on_sender_key(hub, ch, conn->user_index, recipient, epoch, ct);` — Part 16: their hub keeps the mailbox and delivers it.
- `return err;` — Storage failure: drop the connection, keep serving others.
