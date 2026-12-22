#include <string.h>

#include "core/log.h"
#include "hub/hub_ctx.h"
#include "features/docs/docs_api.h"
#include "features/channels/channels_api.h"
#include "features/productivity/productivity_api.h"
#include "enterprise/moderation_api.h"
#include "features/messaging/db_messages.h"
#include "features/productivity/db_productivity.h"
#include "storage/db_blobs.h"
#include "features/messaging/messaging_api.h"

static const RateLimit HUB_READ_CURSOR_RATE = {
    .burst = HUB_READ_CURSOR_BURST,
    .per_second = HUB_READ_CURSOR_PER_SECOND,
};

void hub_productivity_init_conn(HubConn *conn, int64_t now_ms) {
    conn->last_typing_ms = 0;
    rate_bucket_init(&conn->read_cursor_bucket, &HUB_READ_CURSOR_RATE, now_ms);
}

static bool hub_conn_is_chat(const HubConn *conn) {
    return conn->user_index >= 0 && !conn->should_close && !conn->is_data;
}

static int32_t hub_member_channel(const Hub *hub, const HubConn *conn, uint64_t channel_id) {
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        return -1;
    }
    return ch;
}

static Packet hub_pin_packet(const SdbPin *pin, bool is_pinned) {
    Packet p = {0};
    p.type = PACKET_PIN_UPDATE;
    p.data.pin_update.channel_id = pin->channel_id;
    p.data.pin_update.message_id = pin->message_id;
    p.data.pin_update.pinned_by = pin->pinned_by;
    p.data.pin_update.pinned_at_ms = pin->pinned_at_ms;
    p.data.pin_update.is_pinned = is_pinned;
    return p;
}

static Packet hub_cursor_packet(const SdbReadCursor *cursor) {
    Packet p = {0};
    p.type = PACKET_READ_CURSOR;
    p.data.read_cursor.channel_id = cursor->channel_id;
    p.data.read_cursor.last_read_message_id = cursor->last_read_id;
    p.data.read_cursor.user_id = cursor->user_id;
    p.data.read_cursor.read_at_ms = cursor->read_at_ms;
    return p;
}

static ErrCode hub_message_is_pinnable(Hub *hub, uint64_t channel_id, uint64_t message_id, bool *out_ok) {
    *out_ok = false;
    if (!seglog_has_message(hub->seglog, channel_id, message_id)) {
        return ERR_OK;
    }
    bool found = false;
    SdbMessageMeta meta = {0};
    ErrCode err = sdb_get_message_meta(hub->db, message_id, &found, &meta);
    if (err != ERR_OK) {
        return err;
    }
    *out_ok = !found || (meta.channel_id == channel_id && !meta.deleted && meta.msg_kind == PROTO_MSG_POST);
    return ERR_OK;
}

static ErrCode hub_add_pin(Hub *hub, HubConn *conn, int32_t ch, const SdbPin *pin) {
    bool is_pinnable = false;
    ErrCode err = hub_message_is_pinnable(hub, pin->channel_id, pin->message_id, &is_pinnable);
    if (err != ERR_OK) {
        return err;
    }
    if (!is_pinnable) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, pin->channel_id);
        return ERR_OK;
    }
    uint32_t count = 0;
    err = sdb_count_pins(hub->db, pin->channel_id, &count);
    if (err != ERR_OK) {
        return err;
    }
    if (count >= HUB_MAX_PINS_PER_CHANNEL) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, pin->channel_id);
        return ERR_OK;
    }
    bool is_added = false;
    err = sdb_add_pin(hub->db, pin, &is_added);
    if (err == ERR_OK && is_added) {
        Packet update = hub_pin_packet(pin, true);
        hub_send_to_members(hub, ch, &update);
    }
    return err;
}

ErrCode hub_handle_pin_set(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.pin_set.channel_id;
    int32_t ch = hub_member_channel(hub, conn, channel_id);
    if (ch < 0) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (hub_refuse_if_archived(hub, conn, ch) || !hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    SdbPin pin = {0};
    pin.channel_id = channel_id;
    pin.message_id = p->data.pin_set.message_id;
    pin.pinned_by = hub->users[conn->user_index].id;
    pin.pinned_at_ms = hub_wall_clock_ms();
    if (p->data.pin_set.is_pinned) {
        return hub_add_pin(hub, conn, ch, &pin);
    }
    bool is_removed = false;
    ErrCode err = sdb_remove_pin(hub->db, channel_id, pin.message_id, &is_removed);
    if (err == ERR_OK && is_removed) {
        Packet update = hub_pin_packet(&pin, false);
        hub_send_to_members(hub, ch, &update);
    }
    return err;
}

ErrCode hub_handle_typing(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.typing.channel_id;
    int32_t ch = hub_member_channel(hub, conn, channel_id);
    int64_t now = link_now_ms();
    if (ch < 0 || hub->channels[ch].is_archived ||
        (conn->last_typing_ms != 0 && now - conn->last_typing_ms < HUB_TYPING_INTERVAL_MS)) {
        return ERR_OK;
    }
    conn->last_typing_ms = now;
    Packet relay = {0};
    relay.type = PACKET_TYPING;
    relay.data.typing.channel_id = channel_id;
    relay.data.typing.user_id = hub->users[conn->user_index].id;
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *peer = hub->conns[i];
        if (hub_conn_is_chat(peer) && peer->user_index != conn->user_index &&
            hub_is_member(hub, peer->user_index, ch)) {
            hub_send(peer, &relay);
        }
    }
    return ERR_OK;
}

ErrCode hub_handle_read_cursor(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.read_cursor.channel_id;
    int32_t ch = hub_member_channel(hub, conn, channel_id);
    if (ch < 0 || p->data.read_cursor.last_read_message_id > hub->next_message_id) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (!rate_bucket_take(&conn->read_cursor_bucket, &HUB_READ_CURSOR_RATE, link_now_ms())) {
        return ERR_OK;
    }
    SdbReadCursor cursor = {0};
    cursor.channel_id = channel_id;
    cursor.user_id = hub->users[conn->user_index].id;
    cursor.last_read_id = p->data.read_cursor.last_read_message_id;
    cursor.read_at_ms = hub_wall_clock_ms();
    cursor.is_shared = p->data.read_cursor.share_receipt;
    ErrCode err = sdb_set_read_cursor(hub->db, &cursor);
    if (err != ERR_OK) {
        return err;
    }
    Packet update = hub_cursor_packet(&cursor);
    if (cursor.is_shared) {
        hub_send_to_members(hub, ch, &update);
    } else {
        hub_send_to_user(hub, conn->user_index, &update);
    }
    return ERR_OK;
}

static bool hub_boot_next_channel(Hub *hub, HubConn *conn) {
    conn->boot_i++;
    conn->boot_after_id = 0;
    return conn->boot_i >= hub->channel_count;
}

static bool hub_boot_pin_batch(Hub *hub, HubConn *conn) {
    uint64_t channel_id = hub->channels[conn->boot_i].id;
    SdbPin pins[HUB_BOOT_ROW_BATCH];
    uint32_t count = 0;
    ErrCode err = sdb_list_pins(hub->db, channel_id, conn->boot_after_id, pins, HUB_BOOT_ROW_BATCH, &count);
    if (err != ERR_OK) {
        LOG_WARN("pin bootstrap skipped a channel: %s", err_str(err));
    }
    for (uint32_t k = 0; k < count; k++) {
        Packet p = hub_pin_packet(&pins[k], true);
        hub_send(conn, &p);
        conn->boot_after_id = pins[k].message_id;
    }
    return count == HUB_BOOT_ROW_BATCH;
}

void hub_boot_pins(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->channel_count && hub_boot_has_room(conn)) {
        bool has_more = hub_is_member(hub, conn->user_index, (int32_t)conn->boot_i) &&
                        hub_boot_pin_batch(hub, conn);
        if (!has_more && hub_boot_next_channel(hub, conn)) {
            break;
        }
    }
    if (conn->boot_i >= hub->channel_count) {
        conn->boot_phase = BOOT_READ_CURSORS;
        conn->boot_i = 0;
        conn->boot_after_id = 0;
    }
}

static bool hub_boot_cursor_batch(Hub *hub, HubConn *conn) {
    uint64_t channel_id = hub->channels[conn->boot_i].id;
    uint64_t viewer_id = hub->users[conn->user_index].id;
    SdbReadCursor cursors[HUB_BOOT_ROW_BATCH];
    uint32_t count = 0;
    ErrCode err = sdb_list_read_cursors(hub->db, channel_id, viewer_id, conn->boot_after_id, cursors,
                                        HUB_BOOT_ROW_BATCH, &count);
    if (err != ERR_OK) {
        LOG_WARN("read cursor bootstrap skipped a channel: %s", err_str(err));
    }
    for (uint32_t k = 0; k < count; k++) {
        Packet p = hub_cursor_packet(&cursors[k]);
        hub_send(conn, &p);
        conn->boot_after_id = cursors[k].user_id;
    }
    return count == HUB_BOOT_ROW_BATCH;
}

void hub_boot_read_cursors(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->channel_count && hub_boot_has_room(conn)) {
        bool has_more = hub_is_member(hub, conn->user_index, (int32_t)conn->boot_i) &&
                        hub_boot_cursor_batch(hub, conn);
        if (!has_more && hub_boot_next_channel(hub, conn)) {
            break;
        }
    }
    if (conn->boot_i >= hub->channel_count) {
        conn->boot_phase = BOOT_BOOKMARKS;
        conn->boot_i = 0;
    }
}

void hub_boot_bookmarks(Hub *hub, HubConn *conn) {
    if (!hub_boot_has_room(conn)) {
        return;
    }
    uint64_t user_id = hub->users[conn->user_index].id;
    uint64_t version = 0;
    int64_t updated_at_ms = 0;
    size_t blob_len = 0;
    bool found = false;
    ErrCode err = sdb_get_user_bookmarks(hub->db, user_id, &version, &updated_at_ms,
                                         hub->scratch_blob_buf, PROTO_MAX_BOOKMARK_BLOB_BYTES,
                                         &blob_len, &found);
    if (err != ERR_OK) {
        LOG_WARN("bookmark bootstrap failed for user %llu: %s", (unsigned long long)user_id, err_str(err));
    } else if (found) {
        Packet p = {0};
        p.type = PACKET_BOOKMARK_SYNC;
        p.data.bookmark_sync.is_from_server = true;
        p.data.bookmark_sync.version = version;
        p.data.bookmark_sync.updated_at_ms = updated_at_ms;
        p.data.bookmark_sync.blob = bytes_make(hub->scratch_blob_buf, blob_len);
        hub_send(conn, &p);
    }
    hub_boot_sidebar(hub, conn);
    conn->boot_phase = BOOT_EMOTES;
    conn->boot_i = 0;
}

static Packet hub_scheduled_packet(uint64_t scheduled_id, uint64_t channel_id, int64_t deliver_at_ms,
                                    int64_t created_at_ms, ProtoScheduledStatus status) {
    Packet p = {0};
    p.type = PACKET_SCHEDULED_ITEM;
    p.data.scheduled_item.scheduled_id = scheduled_id;
    p.data.scheduled_item.channel_id = channel_id;
    p.data.scheduled_item.deliver_at_ms = deliver_at_ms;
    p.data.scheduled_item.created_at_ms = created_at_ms;
    p.data.scheduled_item.status = status;
    return p;
}

void hub_scheduled_refresh_next(Hub *hub) {
    int64_t next_due = 0;
    if (sdb_next_scheduled_due_ms(hub->db, &next_due) == ERR_OK) {
        hub->productivity.next_scheduled_wall_ms = next_due;
    } else {
        hub->productivity.next_scheduled_wall_ms = 0;
    }
}

static ErrCode hub_scheduled_validate_refs(Hub *hub, uint64_t user_id, uint64_t channel_id,
                                           uint64_t parent_id, bool has_blob,
                                           const uint8_t blob_sha[PROTO_SHA256_BYTES],
                                           uint64_t blob_size, bool *out_ok, ProtoError *out_err) {
    *out_ok = false;
    *out_err = PROTO_ERR_FORBIDDEN;
    if (parent_id != 0) {
        bool found = false;
        SdbMessageMeta parent = {0};
        ErrCode err = sdb_get_message_meta(hub->db, parent_id, &found, &parent);
        if (err != ERR_OK) {
            return err;
        }
        if (!found || parent.channel_id != channel_id || parent.msg_kind != PROTO_MSG_POST ||
            parent.parent_id != 0 || parent.deleted) {
            return ERR_OK;
        }
    }
    if (has_blob) {
        bool is_owned = false;
        uint64_t actual_size = 0;
        ErrCode err = sdb_blob_owned(hub->db, blob_sha, user_id, &is_owned, &actual_size);
        if (err != ERR_OK) {
            return err;
        }
        if (!is_owned || actual_size != blob_size) {
            *out_err = PROTO_ERR_NO_SUCH_BLOB;
            return ERR_OK;
        }
    }
    *out_ok = true;
    return ERR_OK;
}

static bool hub_scheduled_create_allowed(Hub *hub, HubConn *conn, const Packet *p, int64_t now_wall) {
    uint64_t channel_id = p->data.scheduled_create.channel_id;
    int32_t ch = hub_member_channel(hub, conn, channel_id);
    if (ch < 0) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return false;
    }
    if (hub_refuse_if_archived(hub, conn, ch) ||
        hub_refuse_if_cannot_post(hub, conn, ch, p->data.scheduled_create.parent_id != 0) ||
        !hub_take_token(hub, conn, channel_id)) {
        return false;
    }
    int64_t deliver_at = p->data.scheduled_create.deliver_at_ms;
    if (deliver_at <= now_wall || (deliver_at - now_wall) > PROTO_MAX_SCHEDULED_AHEAD_MS) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return false;
    }
    return true;
}

static ErrCode hub_scheduled_create_fits(Hub *hub, HubConn *conn, const Packet *p, bool *out_fits) {
    *out_fits = false;
    uint64_t channel_id = p->data.scheduled_create.channel_id;
    uint64_t user_id = hub->users[conn->user_index].id;
    uint32_t existing = 0;
    ErrCode err = sdb_count_user_scheduled(hub->db, user_id, &existing);
    if (err != ERR_OK) {
        return err;
    }
    if (existing >= HUB_MAX_SCHEDULED_PER_USER) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, channel_id);
        return ERR_OK;
    }
    bool refs_ok = false;
    ProtoError ref_err = PROTO_ERR_FORBIDDEN;
    err = hub_scheduled_validate_refs(hub, user_id, channel_id, p->data.scheduled_create.parent_id,
                                      p->data.scheduled_create.has_blob, p->data.scheduled_create.blob_sha256,
                                      p->data.scheduled_create.blob_size, &refs_ok, &ref_err);
    if (err != ERR_OK) {
        return err;
    }
    if (!refs_ok) {
        hub_send_error(conn, ref_err, channel_id);
        return ERR_OK;
    }
    uint64_t estimate = (uint64_t)seglog_record_size(p->data.scheduled_create.ciphertext.len + 128u);
    if (!hub_quota_allows(hub, conn->user_index, estimate)) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, channel_id);
        return ERR_OK;
    }
    *out_fits = true;
    return ERR_OK;
}

static ErrCode hub_scheduled_store(Hub *hub, HubConn *conn, const Packet *p, int64_t now_wall) {
    uint64_t channel_id = p->data.scheduled_create.channel_id;
    int64_t deliver_at = p->data.scheduled_create.deliver_at_ms;
    SdbScheduledMeta meta = {
        .user_id = hub->users[conn->user_index].id,
        .channel_id = channel_id,
        .deliver_at_ms = deliver_at,
        .created_at_ms = now_wall,
        .parent_id = p->data.scheduled_create.parent_id,
        .broadcast_to_channel = p->data.scheduled_create.broadcast_to_channel,
        .has_blob = p->data.scheduled_create.has_blob,
        .blob_size = p->data.scheduled_create.blob_size,
    };
    if (meta.has_blob) {
        memcpy(meta.blob_sha256, p->data.scheduled_create.blob_sha256, ATTACH_SHA256_BYTES);
    }
    uint64_t scheduled_id = 0;
    ErrCode err = sdb_insert_scheduled(hub->db, &meta, p->data.scheduled_create.ciphertext, &scheduled_id);
    if (err != ERR_OK) {
        return err;
    }
    if (hub->productivity.next_scheduled_wall_ms == 0 || deliver_at < hub->productivity.next_scheduled_wall_ms) {
        hub->productivity.next_scheduled_wall_ms = deliver_at;
    }
    Packet item = hub_scheduled_packet(scheduled_id, channel_id, deliver_at, now_wall, PROTO_SCHED_PENDING);
    hub_send_to_user(hub, conn->user_index, &item);
    return ERR_OK;
}

ErrCode hub_handle_scheduled_create(Hub *hub, HubConn *conn, const Packet *p) {
    int64_t now_wall = hub_wall_clock_ms();
    if (!hub_scheduled_create_allowed(hub, conn, p, now_wall)) {
        return ERR_OK;
    }
    bool is_fitting = false;
    ErrCode err = hub_scheduled_create_fits(hub, conn, p, &is_fitting);
    if (err != ERR_OK || !is_fitting) {
        return err;
    }
    return hub_scheduled_store(hub, conn, p, now_wall);
}

ErrCode hub_handle_scheduled_cancel(Hub *hub, HubConn *conn, const Packet *p) {
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    uint64_t user_id = hub->users[conn->user_index].id;
    bool deleted = false;
    ErrCode err = sdb_delete_scheduled_own(hub->db, p->data.scheduled_cancel.scheduled_id, user_id, &deleted);
    if (err != ERR_OK) {
        return err;
    }
    if (!deleted) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);
        return ERR_OK;
    }
    hub_scheduled_refresh_next(hub);
    Packet item = hub_scheduled_packet(p->data.scheduled_cancel.scheduled_id, 1u, 1, 0, PROTO_SCHED_CANCELLED);
    hub_send_to_user(hub, conn->user_index, &item);
    return ERR_OK;
}

ErrCode hub_handle_scheduled_list(Hub *hub, HubConn *conn) {
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    SdbScheduledMeta rows[HUB_MAX_SCHEDULED_PER_USER];
    uint32_t count = 0;
    ErrCode err = sdb_list_user_scheduled(hub->db, hub->users[conn->user_index].id, rows,
                                          HUB_MAX_SCHEDULED_PER_USER, &count);
    if (err != ERR_OK) {
        return err;
    }
    for (uint32_t i = 0; i < count; i++) {
        Packet item = hub_scheduled_packet(rows[i].id, rows[i].channel_id, rows[i].deliver_at_ms,
                                           rows[i].created_at_ms, PROTO_SCHED_PENDING);
        hub_send(conn, &item);
    }
    Packet done = {0};
    done.type = PACKET_SCHEDULED_LIST_DONE;
    done.data.scheduled_list_done.count = count;
    hub_send(conn, &done);
    return ERR_OK;
}

static bool hub_scheduled_may_deliver(Hub *hub, const SdbScheduledMeta *row, int32_t *out_user,
                                      int32_t *out_ch) {
    int32_t user_idx = hub_find_user_by_id(hub, row->user_id);
    int32_t ch_idx = hub_find_channel_by_id(hub, row->channel_id);
    if (user_idx < 0 || ch_idx < 0 || !hub_is_member(hub, user_idx, ch_idx)) {
        return false;
    }
    bool refs_ok = false;
    ProtoError ignored_err = PROTO_ERR_FORBIDDEN;
    if (hub_scheduled_validate_refs(hub, row->user_id, row->channel_id, row->parent_id, row->has_blob,
                                    row->blob_sha256, row->blob_size, &refs_ok, &ignored_err) != ERR_OK ||
        !refs_ok) {
        return false;
    }
    *out_user = user_idx;
    *out_ch = ch_idx;
    return hub_user_may_post(hub, user_idx, ch_idx, row->parent_id != 0);
}

static Packet hub_scheduled_message(const Hub *hub, const SdbScheduledMeta *row, uint64_t message_id,
                                    int64_t now_wall) {
    Packet msg = {0};
    msg.type = PACKET_E2EE_MESSAGE;
    msg.data.e2ee_message.message_id = message_id;
    msg.data.e2ee_message.channel_id = row->channel_id;
    msg.data.e2ee_message.author_id = row->user_id;
    msg.data.e2ee_message.sent_at_ms = now_wall;
    msg.data.e2ee_message.msg_kind = PROTO_MSG_POST;
    msg.data.e2ee_message.parent_id = row->parent_id;
    msg.data.e2ee_message.broadcast_to_channel = row->broadcast_to_channel;
    msg.data.e2ee_message.has_blob = row->has_blob;
    if (row->has_blob) {
        memcpy(msg.data.e2ee_message.blob_sha256, row->blob_sha256, PROTO_SHA256_BYTES);
        msg.data.e2ee_message.blob_size = row->blob_size;
    }
    msg.data.e2ee_message.ciphertext = bytes_make(hub->scratch_ct_buf, row->ciphertext_len);
    return msg;
}

static bool hub_scheduled_record(Hub *hub, const SdbScheduledMeta *row, uint64_t message_id, int64_t now_wall,
                                 ByteSlice payload) {
    if (seglog_append(hub->seglog, row->channel_id, message_id, row->user_id, now_wall,
                      (uint8_t)PACKET_E2EE_MESSAGE, (uint8_t)PROTO_FLAG_E2EE, payload) != ERR_OK) {
        return false;
    }
    SdbMessageMeta meta = {
        .message_id = message_id,
        .channel_id = row->channel_id,
        .author_id = row->user_id,
        .msg_kind = (uint8_t)PROTO_MSG_POST,
        .parent_id = row->parent_id,
        .broadcast_to_channel = row->broadcast_to_channel,
    };
    if (sdb_record_message_meta(hub->db, &meta) != ERR_OK) {
        return false;
    }
    if (row->parent_id != 0 && sdb_bump_thread_reply(hub->db, row->parent_id, now_wall) != ERR_OK) {
        LOG_WARN("scheduled delivery: could not bump thread %llu", (unsigned long long)row->parent_id);
    }
    if (row->has_blob && sdb_record_channel_blob(hub->db, row->channel_id, row->blob_sha256) != ERR_OK) {
        LOG_WARN("scheduled delivery: could not record attachment for message %llu",
                 (unsigned long long)message_id);
    }
    return true;
}

static void hub_scheduled_deliver_one(Hub *hub, const SdbScheduledMeta *row, int64_t now_wall) {
    int32_t user_idx = -1;
    int32_t ch_idx = -1;
    if (!hub_scheduled_may_deliver(hub, row, &user_idx, &ch_idx)) {
        return;
    }
    uint64_t next_id = hub->next_message_id + 1u;
    Packet msg = hub_scheduled_message(hub, row, next_id, now_wall);
    size_t encoded_len = 0;
    if (proto_packet_encode(&msg, hub->fanout_buf, PROTO_MAX_PACKET_BYTES, &encoded_len) != ERR_OK) {
        return;
    }
    uint64_t rec_bytes = (uint64_t)seglog_record_size(encoded_len);
    ByteSlice payload = bytes_make(hub->fanout_buf, encoded_len);
    if (!hub_quota_allows(hub, user_idx, rec_bytes) || !hub_scheduled_record(hub, row, next_id, now_wall, payload)) {
        return;
    }
    hub->next_message_id = next_id;
    hub->users[user_idx].stored_bytes += rec_bytes;
    ProtoFrameHeader hdr = {
        .opcode = (uint8_t)PACKET_E2EE_MESSAGE,
        .flags = (uint8_t)PROTO_FLAG_E2EE,
        .channel_id = row->channel_id,
        .message_id = next_id,
    };
    hub_fan_out_raw(hub, ch_idx, &hdr, payload);
    Packet item = hub_scheduled_packet(row->id, row->channel_id, row->deliver_at_ms, row->created_at_ms,
                                       PROTO_SCHED_DELIVERED);
    hub_send_to_user(hub, user_idx, &item);
}

void hub_scheduled_tick(Hub *hub) {
    if (hub->productivity.next_scheduled_wall_ms == 0) {
        return;
    }
    int64_t now_wall = hub_wall_clock_ms();
    if (now_wall < hub->productivity.next_scheduled_wall_ms) {
        return;
    }
    for (uint32_t i = 0; i < HUB_SCHEDULED_TICK_BATCH; i++) {
        SdbScheduledMeta row = {0};
        bool found = false;
        ErrCode err = sdb_next_due_scheduled(hub->db, now_wall, &row, hub->scratch_ct_buf,
                                             PROTO_MAX_E2EE_BYTES, &found);
        if (err != ERR_OK || !found) {
            break;
        }
        if (sdb_delete_scheduled_by_id(hub->db, row.id) != ERR_OK) {
            break;
        }
        hub_scheduled_deliver_one(hub, &row, now_wall);
    }
    hub_scheduled_refresh_next(hub);
}

ErrCode hub_handle_bookmark_sync(Hub *hub, HubConn *conn, const Packet *p) {
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    uint64_t user_id = hub->users[conn->user_index].id;
    uint64_t stored_ver = 0;
    int64_t stored_updated = 0;
    size_t stored_len = 0;
    bool found = false;
    ErrCode err = sdb_get_user_bookmarks(hub->db, user_id, &stored_ver, &stored_updated,
                                         hub->scratch_blob_buf, PROTO_MAX_BOOKMARK_BLOB_BYTES,
                                         &stored_len, &found);
    if (err != ERR_OK) {
        return err;
    }
    if (found && p->data.bookmark_sync.version <= stored_ver) {
        Packet reply = {0};
        reply.type = PACKET_BOOKMARK_SYNC;
        reply.data.bookmark_sync.is_from_server = true;
        reply.data.bookmark_sync.version = stored_ver;
        reply.data.bookmark_sync.updated_at_ms = stored_updated;
        reply.data.bookmark_sync.blob = bytes_make(hub->scratch_blob_buf, stored_len);
        hub_send(conn, &reply);
        return ERR_OK;
    }
    int64_t now_wall = hub_wall_clock_ms();
    err = sdb_set_user_bookmarks(hub->db, user_id, p->data.bookmark_sync.version, now_wall,
                                 p->data.bookmark_sync.blob);
    if (err != ERR_OK) {
        return err;
    }
    Packet relay = {0};
    relay.type = PACKET_BOOKMARK_SYNC;
    relay.data.bookmark_sync.is_from_server = true;
    relay.data.bookmark_sync.version = p->data.bookmark_sync.version;
    relay.data.bookmark_sync.updated_at_ms = now_wall;
    relay.data.bookmark_sync.blob = p->data.bookmark_sync.blob;
    hub_send_to_user(hub, conn->user_index, &relay);
    return ERR_OK;
}
