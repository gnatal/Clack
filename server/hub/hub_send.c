#include <string.h>
#include <time.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "hub/hub_ctx.h"
#include "features/auth/auth_api.h"
#include "enterprise/admin_api.h"

int64_t hub_wall_clock_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

void hub_close_conn_later(HubConn *conn, ErrCode reason) {
    if (!conn->should_close) {
        conn->should_close = true;
        conn->close_reason = reason;
    }
}

void hub_send(HubConn *conn, const Packet *packet) {
    if (conn->should_close) {
        return;
    }
    ErrCode err = link_send_packet(conn->link, packet);
    if (err == ERR_BUFFER_TOO_SMALL) {
        hub_close_conn_later(conn, ERR_SLOW_CONSUMER);
    } else if (err != ERR_OK) {
        hub_close_conn_later(conn, err);
    }
}

void hub_send_raw(HubConn *conn, const ProtoFrameHeader *hdr, ByteSlice encoded_payload) {
    if (conn->should_close) {
        return;
    }
    ErrCode err = link_send_raw_frame(conn->link, hdr, encoded_payload);
    if (err == ERR_BUFFER_TOO_SMALL) {
        hub_close_conn_later(conn, ERR_SLOW_CONSUMER);
    } else if (err != ERR_OK) {
        hub_close_conn_later(conn, err);
    }
}

void hub_send_error(HubConn *conn, ProtoError code, uint64_t channel_id) {
    Packet p = {0};
    p.type = PACKET_ERROR;
    p.data.error.code = code;
    p.data.error.channel_id = channel_id;
    hub_send(conn, &p);
}

Packet hub_user_packet(const HubUser *user) {
    Packet p = {0};
    p.type = PACKET_USER;
    p.data.user.user_id = user->id;
    p.data.user.presence = (user->online_count > 0) ? user->presence : PROTO_PRESENCE_OFFLINE;
    p.data.user.is_deactivated = user->is_deactivated || user->is_banned;
    p.data.user.role = hub_user_effective_role(user);
    p.data.user.is_guest = user->guest_kind != PROTO_GUEST_NONE;
    p.data.user.global_id = user->global_id;
    p.data.user.is_remote = user->is_remote;
    p.data.user.name = str_make(user->name, user->name_len);
    return p;
}

Packet hub_member_packet(const Hub *hub, int32_t channel_index, int32_t user_index) {
    Packet p = {0};
    p.type = PACKET_MEMBER;
    p.data.member.channel_id = hub->channels[channel_index].id;
    p.data.member.user_id = hub->users[user_index].id;
    return p;
}

bool hub_conn_is_authed(const HubConn *conn) {
    return conn->user_index >= 0 && !conn->should_close && !conn->is_data;
}

void hub_broadcast_user(Hub *hub, int32_t user_index) {
    Packet p = hub_user_packet(&hub->users[user_index]);
    hub_broadcast_about(hub, user_index, &p);
}

void hub_broadcast(Hub *hub, const Packet *packet) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        if (hub_conn_is_authed(hub->conns[i])) {
            hub_send(hub->conns[i], packet);
        }
    }
}

HubConn *hub_find_conn_by_serial(Hub *hub, uint64_t serial) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        if (hub->conns[i]->serial == serial) {
            return hub->conns[i];
        }
    }
    return NULL;
}

void hub_send_to_user(Hub *hub, int32_t user_index, const Packet *p) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (hub_conn_is_authed(conn) && conn->user_index == user_index) {
            hub_send(conn, p);
        }
    }
}

void hub_send_to_members(Hub *hub, int32_t channel_index, const Packet *p) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (hub_conn_is_authed(conn) && hub_is_member(hub, conn->user_index, channel_index)) {
            hub_send(conn, p);
        }
    }
}

Packet hub_identity_packet(const HubUser *user) {
    Packet p = {0};
    p.type = PACKET_IDENTITY_KEY;
    p.data.identity_key.user_id = user->id;
    memcpy(p.data.identity_key.ed25519_pk, user->e2ee_key.ed25519_pk, PROTO_IDENTITY_BYTES);
    memcpy(p.data.identity_key.x25519_pk, user->e2ee_key.x25519_pk, PROTO_KEY_BYTES);
    memcpy(p.data.identity_key.signature, user->e2ee_key.signature, PROTO_SIGNATURE_BYTES);
    return p;
}

bool hub_take_token(Hub *hub, HubConn *conn, uint64_t channel_id) {
    HubUser *user = &hub->users[conn->user_index];
    if (rate_bucket_take(&user->bucket, &hub->config.live.user_rate, link_now_ms())) {
        return true;
    }
    hub_send_error(conn, PROTO_ERR_RATE_LIMITED, channel_id);
    return false;
}

bool hub_quota_allows(const Hub *hub, int32_t user_index, uint64_t add_bytes) {
    if (hub == NULL || user_index < 0 || (uint32_t)user_index >= hub->user_count) {
        return false;
    }
    const HubUser *user = &hub->users[user_index];
    uint64_t quota = hub_user_quota(hub, user_index);
    if (user->stored_bytes > quota || user->pending_upload_bytes > quota - user->stored_bytes) {
        return false;
    }
    uint64_t used = user->stored_bytes + user->pending_upload_bytes;
    return add_bytes <= quota - used;
}
