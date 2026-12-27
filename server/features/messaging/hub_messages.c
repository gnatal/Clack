#include <string.h>
#include <time.h>

#include "crypto/crypto.h"
#include "hub/hub_ctx.h"
#include "features/apps/apps_api.h"
#include "features/channels/channels_api.h"
#include "enterprise/fed_api.h"
#include "enterprise/moderation_api.h"
#include "features/messaging/db_messages.h"
#include "storage/db_blobs.h"
#include "features/messaging/messaging_api.h"

static ErrCode hub_validate_e2ee_action(Hub *hub, HubConn *conn, const Packet *p, uint64_t author_id,
                                        bool *out_allowed) {
    *out_allowed = false;
    uint64_t channel_id = p->data.send_e2ee.channel_id;
    switch (p->data.send_e2ee.msg_kind) {
    case PROTO_MSG_POST:
        if (p->data.send_e2ee.parent_id != 0) {
            bool found = false;
            SdbMessageMeta parent = {0};
            ErrCode err = sdb_get_message_meta(hub->db, p->data.send_e2ee.parent_id, &found, &parent);
            if (err != ERR_OK) {
                return err;
            }
            if (!found || parent.channel_id != channel_id || parent.msg_kind != PROTO_MSG_POST ||
                parent.parent_id != 0 || parent.deleted) {
                hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
                return ERR_OK;
            }
        }
        *out_allowed = true;
        return ERR_OK;
    case PROTO_MSG_EDIT:
    case PROTO_MSG_DELETE: {
        bool found = false;
        SdbMessageMeta target = {0};
        ErrCode err = sdb_get_message_meta(hub->db, p->data.send_e2ee.target_message_id, &found, &target);
        if (err != ERR_OK) {
            return err;
        }
        bool is_edit = (p->data.send_e2ee.msg_kind == PROTO_MSG_EDIT);
        if (!found || target.channel_id != channel_id || target.msg_kind != PROTO_MSG_POST ||
            target.author_id != author_id || (is_edit && target.deleted)) {
            hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
            return ERR_OK;
        }
        *out_allowed = true;
        return ERR_OK;
    }
    }
    hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
    return ERR_OK;
}

static size_t e2ee_blob_count(const Packet *p) {
    return p->data.send_e2ee.has_blob ? 1u + (size_t)p->data.send_e2ee.extra_blob_count : 0u;
}

static const uint8_t *e2ee_blob_sha(const Packet *p, size_t i) {
    return (i == 0) ? p->data.send_e2ee.blob_sha256 : p->data.send_e2ee.extra_blob_sha256[i - 1u];
}

static uint64_t e2ee_blob_size(const Packet *p, size_t i) {
    return (i == 0) ? p->data.send_e2ee.blob_size : p->data.send_e2ee.extra_blob_size[i - 1u];
}

static ErrCode hub_e2ee_check_blobs(Hub *hub, HubConn *conn, const Packet *p, uint64_t author_id,
                                    bool *out_allowed) {
    *out_allowed = false;
    for (size_t i = 0; i < e2ee_blob_count(p); i++) {
        bool is_owned = false;
        uint64_t size = 0;
        ErrCode err = sdb_blob_owned(hub->db, e2ee_blob_sha(p, i), author_id, &is_owned, &size);
        if (err != ERR_OK) {
            return err;
        }
        if (!is_owned || size != e2ee_blob_size(p, i)) {
            hub_send_error(conn, PROTO_ERR_NO_SUCH_BLOB, p->data.send_e2ee.channel_id);
            return ERR_OK;
        }
    }
    *out_allowed = true;
    return ERR_OK;
}

static ErrCode hub_e2ee_admit(Hub *hub, HubConn *conn, const Packet *p, int32_t *out_ch, bool *out_allowed) {
    *out_allowed = false;
    uint64_t channel_id = p->data.send_e2ee.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    bool is_post = p->data.send_e2ee.msg_kind == PROTO_MSG_POST;
    if (hub_refuse_if_archived(hub, conn, ch) ||
        (is_post && hub_refuse_if_cannot_post(hub, conn, ch, p->data.send_e2ee.parent_id != 0)) ||
        !hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    uint64_t author_id = hub->users[conn->user_index].id;
    bool is_valid = false;
    ErrCode err = hub_validate_e2ee_action(hub, conn, p, author_id, &is_valid);
    if (err != ERR_OK || !is_valid) {
        return err;
    }
    *out_ch = ch;
    return hub_e2ee_check_blobs(hub, conn, p, author_id, out_allowed);
}

static Packet hub_e2ee_message(const Packet *p, uint64_t message_id, uint64_t author_id, int64_t sent_at) {
    Packet msg = {0};
    msg.type = PACKET_E2EE_MESSAGE;
    msg.data.e2ee_message.message_id = message_id;
    msg.data.e2ee_message.channel_id = p->data.send_e2ee.channel_id;
    msg.data.e2ee_message.author_id = author_id;
    msg.data.e2ee_message.sent_at_ms = sent_at;
    msg.data.e2ee_message.msg_kind = p->data.send_e2ee.msg_kind;
    msg.data.e2ee_message.parent_id = p->data.send_e2ee.parent_id;
    msg.data.e2ee_message.target_message_id = p->data.send_e2ee.target_message_id;
    msg.data.e2ee_message.broadcast_to_channel = p->data.send_e2ee.broadcast_to_channel;
    msg.data.e2ee_message.has_blob = p->data.send_e2ee.has_blob;
    if (p->data.send_e2ee.has_blob) {
        memcpy(msg.data.e2ee_message.blob_sha256, p->data.send_e2ee.blob_sha256, PROTO_SHA256_BYTES);
        msg.data.e2ee_message.blob_size = p->data.send_e2ee.blob_size;
        msg.data.e2ee_message.extra_blob_count = p->data.send_e2ee.extra_blob_count;
        for (uint8_t i = 0; i < p->data.send_e2ee.extra_blob_count; i++) {
            memcpy(msg.data.e2ee_message.extra_blob_sha256[i], p->data.send_e2ee.extra_blob_sha256[i],
                   PROTO_SHA256_BYTES);
            msg.data.e2ee_message.extra_blob_size[i] = p->data.send_e2ee.extra_blob_size[i];
        }
    }
    msg.data.e2ee_message.ciphertext = p->data.send_e2ee.ciphertext;
    return msg;
}

static ErrCode hub_e2ee_record_meta(Hub *hub, const Packet *p, uint64_t message_id, uint64_t author_id,
                                    int64_t sent_at) {
    SdbMessageMeta meta = {
        .message_id = message_id,
        .channel_id = p->data.send_e2ee.channel_id,
        .author_id = author_id,
        .msg_kind = (uint8_t)p->data.send_e2ee.msg_kind,
        .parent_id = p->data.send_e2ee.parent_id,
        .target_message_id = p->data.send_e2ee.target_message_id,
        .broadcast_to_channel = p->data.send_e2ee.broadcast_to_channel,
    };
    ErrCode err = sdb_record_message_meta(hub->db, &meta);
    if (err != ERR_OK) {
        return err;
    }
    ProtoMsgKind kind = p->data.send_e2ee.msg_kind;
    if (kind == PROTO_MSG_POST && p->data.send_e2ee.parent_id != 0) {
        return sdb_bump_thread_reply(hub->db, p->data.send_e2ee.parent_id, sent_at);
    }
    if (kind == PROTO_MSG_EDIT) {
        return sdb_mark_message_edited(hub->db, p->data.send_e2ee.target_message_id, sent_at);
    }
    if (kind == PROTO_MSG_DELETE) {
        return sdb_mark_message_deleted(hub->db, p->data.send_e2ee.target_message_id);
    }
    return ERR_OK;
}

static ErrCode hub_e2ee_record_blobs(Hub *hub, const Packet *p) {
    for (size_t i = 0; i < e2ee_blob_count(p); i++) {
        ErrCode err = sdb_record_channel_blob(hub->db, p->data.send_e2ee.channel_id, e2ee_blob_sha(p, i));
        if (err != ERR_OK) {
            return err;
        }
    }
    return ERR_OK;
}

static ErrCode hub_e2ee_store(Hub *hub, HubConn *conn, const Packet *p, uint64_t message_id, int64_t sent_at,
                              ByteSlice *out_payload, bool *out_stored) {
    *out_stored = false;
    uint64_t channel_id = p->data.send_e2ee.channel_id;
    uint64_t author_id = hub->users[conn->user_index].id;
    Packet msg = hub_e2ee_message(p, message_id, author_id, sent_at);
    size_t encoded_len = 0;
    ErrCode err = proto_packet_encode(&msg, hub->fanout_buf, PROTO_MAX_PACKET_BYTES, &encoded_len);
    if (err != ERR_OK) {
        return err;
    }
    uint64_t rec_bytes = (uint64_t)seglog_record_size(encoded_len);
    if (!hub_quota_allows(hub, conn->user_index, rec_bytes)) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, channel_id);
        return ERR_OK;
    }
    *out_payload = bytes_make(hub->fanout_buf, encoded_len);
    err = seglog_append(hub->seglog, channel_id, message_id, author_id, sent_at, (uint8_t)PACKET_E2EE_MESSAGE,
                        (uint8_t)PROTO_FLAG_E2EE, *out_payload);
    if (err == ERR_OK) {
        err = hub_e2ee_record_meta(hub, p, message_id, author_id, sent_at);
    }
    if (err != ERR_OK) {
        return err;
    }
    hub->next_message_id = message_id;
    hub->users[conn->user_index].stored_bytes += rec_bytes;
    *out_stored = true;
    return hub_e2ee_record_blobs(hub, p);
}

static void hub_e2ee_ack(HubConn *conn, const Packet *p, uint64_t message_id, int64_t sent_at) {
    if (p->data.send_e2ee.client_nonce == 0u) {
        return;
    }
    Packet ack = {0};
    ack.type = PACKET_MESSAGE_ACK;
    ack.data.message_ack.channel_id = p->data.send_e2ee.channel_id;
    ack.data.message_ack.client_nonce = p->data.send_e2ee.client_nonce;
    ack.data.message_ack.message_id = message_id;
    ack.data.message_ack.sent_at_ms = sent_at;
    hub_send(conn, &ack);
}

static void hub_e2ee_federate(Hub *hub, int32_t ch, const HubConn *conn, const Packet *p, uint64_t message_id) {
    if (!hub->channels[ch].is_shared) {
        return;
    }
    ByteSlice ciphertext = p->data.send_e2ee.ciphertext;
    switch (p->data.send_e2ee.msg_kind) {
    case PROTO_MSG_POST:
        if (p->data.send_e2ee.parent_id != 0) {
            hub_fed_on_thread_reply(hub, ch, conn->user_index, message_id, p->data.send_e2ee.parent_id, ciphertext);
        } else if (p->data.send_e2ee.has_blob) {
            hub_fed_on_attachment(hub, ch, conn->user_index, message_id, p->data.send_e2ee.blob_sha256,
                                  p->data.send_e2ee.blob_size, ciphertext);
        } else {
            hub_fed_on_message(hub, ch, conn->user_index, message_id, ciphertext);
        }
        return;
    case PROTO_MSG_EDIT:
        hub_fed_on_edit(hub, ch, conn->user_index, p->data.send_e2ee.target_message_id, ciphertext);
        return;
    case PROTO_MSG_DELETE:
        hub_fed_on_delete(hub, ch, conn->user_index, p->data.send_e2ee.target_message_id);
        return;
    }
}

ErrCode hub_handle_send_e2ee(Hub *hub, HubConn *conn, const Packet *p) {
    int32_t ch = -1;
    bool is_allowed = false;
    ErrCode err = hub_e2ee_admit(hub, conn, p, &ch, &is_allowed);
    if (err != ERR_OK || !is_allowed) {
        return err;
    }
    uint64_t message_id = hub->next_message_id + 1u;
    int64_t sent_at = hub_wall_clock_ms();
    ByteSlice payload = {0};
    bool is_stored = false;
    err = hub_e2ee_store(hub, conn, p, message_id, sent_at, &payload, &is_stored);
    if (err != ERR_OK || !is_stored) {
        return err;
    }
    hub_e2ee_ack(conn, p, message_id, sent_at);
    ProtoFrameHeader hdr = {
        .opcode = (uint8_t)PACKET_E2EE_MESSAGE,
        .flags = (uint8_t)PROTO_FLAG_E2EE,
        .channel_id = p->data.send_e2ee.channel_id,
        .message_id = message_id,
    };
    hub_fan_out_raw(hub, ch, &hdr, payload);
    hub_e2ee_federate(hub, ch, conn, p, message_id);
    return ERR_OK;
}

ErrCode hub_handle_send_text(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.send_text.channel_id;
    if (!hub->users[conn->user_index].is_bot) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch) ||
        hub->channels[ch].is_dm || hub->channels[ch].is_group_dm) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (hub_refuse_if_archived(hub, conn, ch) || hub_refuse_if_cannot_post(hub, conn, ch, false) ||
        !hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    Packet msg = {0};
    msg.type = PACKET_MESSAGE;
    msg.data.message.channel_id = channel_id;
    msg.data.message.author_id = hub->users[conn->user_index].id;
    msg.data.message.sent_at_ms = hub_wall_clock_ms();
    char card_buf[PROTO_MAX_TEXT_BYTES + 1u];
    ErrCode err = hub_apps_prepare_text(&hub->users[conn->user_index], p->data.send_text.text, card_buf,
                                        sizeof(card_buf), &msg.data.message.text);
    if (err != ERR_OK) {
        hub_send_error(conn, proto_error_from_err(err), channel_id);
        return ERR_OK;
    }
    uint8_t frame_flags = link_last_rx_flags(conn->link);
    HubMessageSender sender = {.user_index = conn->user_index, .conn = conn};
    return hub_persist_and_fan_out_message(hub, &sender, ch, &msg, frame_flags,
                                           p->data.send_text.client_nonce);
}

static uint64_t hub_monotonic_us(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

void hub_fan_out_raw(Hub *hub, int32_t channel_index, const ProtoFrameHeader *hdr,
                     ByteSlice encoded_payload) {
    uint64_t start_us = hub_monotonic_us();
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *other = hub->conns[i];
        if (hub_conn_is_authed(other) && hub_is_member(hub, other->user_index, channel_index) &&
            hub_bit_get(other->synced_bits, (uint32_t)channel_index)) {
            hub_send_raw(other, hdr, encoded_payload);
        }
    }
    hub_metrics_observe_fanout(&hub->ops.metrics, hub_monotonic_us() - start_us);
}

void hub_fan_out_message(Hub *hub, int32_t channel_index, const Packet *message) {
    size_t encoded_len = 0;
    if (proto_packet_encode(message, hub->fanout_buf, PROTO_MAX_PACKET_BYTES, &encoded_len) !=
        ERR_OK) {
        return;
    }
    ProtoFrameHeader hdr = proto_packet_frame_header(message, encoded_len + CRYPTO_STREAM_ABYTES,
                                                     PROTO_FLAG_NONE);
    hub_fan_out_raw(hub, channel_index, &hdr, bytes_make(hub->fanout_buf, encoded_len));
}

ErrCode hub_persist_and_fan_out_message(Hub *hub, const HubMessageSender *sender, int32_t channel_index,
                                        Packet *msg, uint8_t frame_flags, uint64_t client_nonce) {
    uint64_t next_id = hub->next_message_id + 1u;
    msg->data.message.message_id = next_id;
    size_t encoded_len = 0;
    ErrCode err = proto_packet_encode(msg, hub->fanout_buf, PROTO_MAX_PACKET_BYTES, &encoded_len);
    if (err != ERR_OK) {
        return err;
    }
    uint64_t rec_bytes = (uint64_t)seglog_record_size(encoded_len);
    if (!hub_quota_allows(hub, sender->user_index, rec_bytes)) {
        if (sender->conn == NULL) {
            return ERR_LIMIT_REACHED;
        }
        hub_send_error(sender->conn, PROTO_ERR_LIMIT_REACHED, msg->data.message.channel_id);
        return ERR_OK;
    }
    ByteSlice payload = bytes_make(hub->fanout_buf, encoded_len);
    err = seglog_append(hub->seglog, msg->data.message.channel_id, next_id,
                        msg->data.message.author_id, msg->data.message.sent_at_ms,
                        (uint8_t)PACKET_MESSAGE, frame_flags, payload);
    if (err != ERR_OK) {
        return err;
    }
    hub->next_message_id = next_id;
    hub->users[sender->user_index].stored_bytes += rec_bytes;
    if (client_nonce != 0u && sender->conn != NULL) {
        Packet ack = {0};
        ack.type = PACKET_MESSAGE_ACK;
        ack.data.message_ack.channel_id = msg->data.message.channel_id;
        ack.data.message_ack.client_nonce = client_nonce;
        ack.data.message_ack.message_id = next_id;
        ack.data.message_ack.sent_at_ms = msg->data.message.sent_at_ms;
        hub_send(sender->conn, &ack);
    }
    ProtoFrameHeader hdr = {
        .opcode = (uint8_t)PACKET_MESSAGE,
        .flags = frame_flags,
        .channel_id = msg->data.message.channel_id,
        .message_id = next_id,
    };
    hub_fan_out_raw(hub, channel_index, &hdr, payload);
    return ERR_OK;
}
