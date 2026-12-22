# `server/features/account/` Notes

Presence, user groups and profiles.

## `account_api.h`
- `ErrCode hub_handle_set_presence(Hub *hub, HubConn *conn, const Packet *packet);` — --- Presence, groups and account security (hub_account.c, Part 15) ---
- `void hub_refresh_presence(Hub *hub, int32_t index, const HubConn *joining, const HubConn *lea...` — Recomputes a user's presence from their chat connections, counting `joining` (not yet signed in) and ignoring `leaving` (either may be NULL); broadcasts USER when it changed.
- `bool hub_user_group_name_taken(const Hub *hub, StrSlice name);` — A group with this name exists (user names and group names never collide).
- `void hub_account_tick(Hub *hub, int64_t now_mono_ms);` — Clears statuses whose time has come (maintenance tick) and frees links past their deadline.
- `void hub_note_status_expiry(Hub *hub, int64_t expires_at_ms);` — Recomputes hub->next_status_expiry_ms after a profile change.
- `void hub_user_groups_forget_user(Hub *hub, uint64_t user_id);` — A deleted account leaves every group; groups it created are deleted.
- `ErrCode hub_handle_set_profile(Hub *hub, HubConn *conn, const Packet *packet);` — --- Profiles (hub_profile.c) ---
- `ErrCode hub_profile_apply(Hub *hub, HubUser *user, const Packet *packet);` — Stores and broadcasts a SET_PROFILE-shaped change for `user` (no rate limit).

## `account_state.h`
- `uint64_t member_ids[PROTO_MAX_GROUP_MEMBERS];` — Strictly ascending.
- `char name[PROTO_MAX_NAME_BYTES + 1];` — Empty for a DM.
- `uint64_t creator_id;` — Part 10: who created the #channel (0 = the server, e.g. #general). Only the creator may remove other members.
- `uint32_t member_count;` — Kept by hub_set_membership.
- `HubUserGroup *user_groups;` — Part 15 (protocol v14).
- `HubUserGroup *user_groups;` — Sorted by id, HUB_MAX_USER_GROUPS capacity.
- `int64_t next_status_expiry_ms;` — Wall clock; 0 = no status expires.

## `hub_account.c`
- **File overview:** Part 15 (protocol v14): presence, user groups, device-link relaying and status expiry. Account security (passwords, deletion, 2FA, key backups) lives in hub_security.c.
- **File overview:** Presence is per connection and aggregated per user: DND wins (a person who asked not to be disturbed on one device is not available on another), then ONLINE, then AWAY (every device idle). OFFLINE means no chat connection.
- `#include <stdlib.h>` — Device links are relayed between two connections of ONE account and never stored: the hub sees only public keys and AEAD ciphertext (see src/crypto/device_link.h for why a relaying hub cannot pair itself in).
- `static bool hub_conn_counts_for(const HubConn *conn, int32_t index, const HubConn *joining,` — Presence
- `return PROTO_PRESENCE_ONLINE;` — Also while the last connections are closing.
- `return ERR_OK;` — Re-sent after every reconnect: nothing to tell anyone.
- `bool hub_user_group_name_taken(const Hub *hub, StrSlice name) {` — User groups
- `static Packet hub_user_group_packet(const HubUserGroup *g, bool is_deleted, uint8_t *wire) {` — `wire` must hold PROTO_MAX_GROUP_MEMBERS * 8 bytes; the packet points into it.
- `hub_broadcast_to_members_only(hub, &p);` — Part 16: guests never see groups.
- `conn->boot_i = hub->user_group_count;` — Part 16: guests never see groups.
- `static bool hub_check_group_members(const Hub *hub, ByteSlice ids, uint64_t *out, uint32_t *o...` — Only live accounts can be members; ids arrive strictly ascending.
- `static bool hub_group_name_is_free(const Hub *hub, StrSlice name, int32_t self_index) {` — A name may belong to one user OR one group, never both (the group being renamed may keep its own name).
- `HubUserGroup *g = &hub->user_groups[hub->user_group_count++];` — Ids only grow: stays sorted.
- `hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);` — Part 16.
- `hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);` — Unknown, or someone else's: same reply.
- `void hub_user_groups_forget_user(Hub *hub, uint64_t user_id) {` — A deleted account leaves every group; groups it created go with it.
- `i++;` — Logged by the db layer; keep going.
- `static HubDeviceLink *hub_find_device_link(Hub *hub, uint64_t link_id) {` — Device links
- `static void hub_send_link_to_others(Hub *hub, int32_t index, uint64_t except_a, uint64_t exce...` — Tells every chat connection of the account except `except` serial(s).
- `hub_send_error(conn, PROTO_ERR_PEER_OFFLINE, 0);` — No signed-in device to pair with.
- `static void hub_link_offer(Hub *hub, HubConn *conn, HubDeviceLink *link, const Packet *p) {` — The first device to OFFER becomes the responder; the others close their prompt.
- `hub_send_link_to_others(hub, link->user_index, from_serial, 0, &cancel);` — Every prompt.
- `return ERR_OK;` — Expired, finished, or not this account's: dropped quietly.
- `hub_link_free(link);` — Done: the new device has what it needs.
- `break;` — Handled above.
- `void hub_note_status_expiry(Hub *hub, int64_t expires_at_ms) {` — Status expiry
- `static void hub_expire_status(Hub *hub, HubUser *user) {` — Clears the status text and emoji, keeps everything else.
- `profile->status_expires_at_ms = 0;` — Do not retry every iteration.

## `hub_profile.c`
- **File overview:** Profiles and avatars (Part 5).
- **File overview:** A profile change bumps the user's revision and is broadcast as PROFILE to every connection (profiles are hub-wide, like the user directory). An avatar arrives as an uploaded blob; the worker decodes it, crops it and re-encodes the two renditions (which strips EXIF and every other kind of metadata). The uploaded original is then deleted, unless something else uses the same bytes, so the hub never keeps a photo's metadata around.
- `if (p->extras_len > 0) {` — Stored extras were validated when set (and again on load): decoding them cannot fail, and a failure would only mean "defaults".
- `void hub_boot_profiles(Hub *hub, HubConn *conn) {` — Revision 1 is the untouched default profile, which clients assume.
- `static ProfileExtras hub_profile_filter_fields(const Hub *hub, const ProfileExtras *in) {` — Custom fields the workspace no longer defines are dropped, so a profile never carries a value nobody can label.
- `static ErrCode hub_profile_store(Hub *hub, const HubUser *user, const Packet *p, const Profil...` — Encodes the extras (empty when everything is default) and stores text and extras in one transaction.
- `ProfileExtras extras = hub_profile_filter_fields(hub, &p->data.set_profile.extras);` — The decoder already validated every field.
- `static void hub_forget_blob_if_unused(Hub *hub, const uint8_t sha256[ATTACH_SHA256_BYTES]) {` — Avatars
- `static void hub_forget_blob_if_unused(Hub *hub, const uint8_t sha256[ATTACH_SHA256_BYTES]) {` — Deletes a blob nothing references any more (the file and its rows).
- `static ErrCode hub_read_blob(Hub *hub, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,` — Reads a stored blob into memory (at most AVATAR_MAX_SOURCE_BYTES).
- `ErrCode err = sdb_blob_owned(hub->db, p->data.set_avatar.sha256, user->id, &is_owned, &size);` — Proof of possession: only a blob this user uploaded.
- `return ERR_OK;` — Already none.
- `static ErrCode hub_store_rendition(Hub *hub, uint64_t user_id, const uint8_t *bytes, size_t l...` — Stores one rendition as a blob owned by the user.
- `hub_forget_blob_if_unused(hub, job->source_sha);` — The original upload is never kept (it may carry EXIF metadata).
- `ProtoError code = PROTO_ERR_LIMIT_REACHED;` — Storage trouble on our side.
