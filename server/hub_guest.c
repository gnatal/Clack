// Part 16 (protocol v15): guest accounts and the visibility graph.
//
// Security model:
//   * A guest is created only by spending a guest invite, which names the
//     channels it may enter (each made by the invite's creator). The grant
//     is stored in the same transaction as the account.
//   * A guest sees itself and the people it shares a (not deleted) channel
//     with: nobody else's USER, PROFILE or IDENTITY_KEY ever reaches its
//     connections, and a hidden user looks exactly like a missing one.
//   * Guests never browse, join, create or update channels, invite anyone or
//     see user groups (checked by each handler).
//   * Members see everyone, guests included (USER carries is_guest).

#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub_internal.h"

static const char GLOBAL_ID_DOMAIN[] = "clack-global-user-v1";

static bool hub_user_index_is_valid(const Hub *hub, int32_t index) {
    return index >= 0 && (uint32_t)index < hub->user_count;
}

static bool hub_conn_is_chat_user(const HubConn *conn) {
    return conn->user_index >= 0 && !conn->should_close && !conn->is_data;
}

bool hub_user_is_guest(const Hub *hub, int32_t user_index) {
    return hub_user_index_is_valid(hub, user_index) && hub->users[user_index].guest_kind != PROTO_GUEST_NONE;
}

bool hub_user_can_see(const Hub *hub, int32_t viewer_index, int32_t subject_index) {
    if (!hub_user_index_is_valid(hub, viewer_index) || !hub_user_index_is_valid(hub, subject_index)) {
        return false;
    }
    if (viewer_index == subject_index || !hub_user_is_guest(hub, viewer_index)) {
        return true;
    }
    // Deleted channels have no members, so any shared bit is a live channel.
    const uint8_t *a = hub->users[viewer_index].channel_bits;
    const uint8_t *b = hub->users[subject_index].channel_bits;
    for (size_t i = 0; i < HUB_CHANNEL_BITS; i++) {
        if ((a[i] & b[i]) != 0u) {
            return true;
        }
    }
    return false;
}

void hub_broadcast_about(Hub *hub, int32_t subject_index, const Packet *p) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (hub_conn_is_chat_user(conn) && hub_user_can_see(hub, conn->user_index, subject_index)) {
            hub_send(conn, p);
        }
    }
}

void hub_broadcast_to_members_only(Hub *hub, const Packet *p) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (hub_conn_is_chat_user(conn) && !hub_user_is_guest(hub, conn->user_index)) {
            hub_send(conn, p);
        }
    }
}

void hub_reveal_user(Hub *hub, int32_t viewer_index, int32_t subject_index) {
    const HubUser *subject = &hub->users[subject_index];
    Packet user = hub_user_packet(subject);
    hub_send_to_user(hub, viewer_index, &user);
    if (subject->profile.revision > 1) {
        Packet profile = hub_profile_packet(subject);
        hub_send_to_user(hub, viewer_index, &profile);
    }
    if (subject->has_e2ee_key) {
        Packet identity = hub_identity_packet(subject);
        hub_send_to_user(hub, viewer_index, &identity);
    }
}

void hub_guest_reveal_channel(Hub *hub, int32_t channel_index, int32_t user_index) {
    bool is_guest = hub_user_is_guest(hub, user_index);
    for (uint32_t u = 0; u < hub->user_count; u++) {
        int32_t other = (int32_t)u;
        if (other == user_index || !hub_is_member(hub, other, channel_index)) {
            continue;
        }
        if (is_guest) {
            hub_reveal_user(hub, user_index, other);
        }
        if (hub_user_is_guest(hub, other)) {
            hub_reveal_user(hub, other, user_index);
        }
    }
}

uint64_t hub_global_user_id(const uint8_t hub_identity[AUTH_IDENTITY_PUBLIC_BYTES], uint64_t user_id) {
    uint8_t input[sizeof(GLOBAL_ID_DOMAIN) - 1u + AUTH_IDENTITY_PUBLIC_BYTES + 8u];
    size_t domain_len = sizeof(GLOBAL_ID_DOMAIN) - 1u;
    memcpy(input, GLOBAL_ID_DOMAIN, domain_len);
    memcpy(input + domain_len, hub_identity, AUTH_IDENTITY_PUBLIC_BYTES);
    for (size_t i = 0; i < 8u; i++) {
        input[domain_len + AUTH_IDENTITY_PUBLIC_BYTES + i] = (uint8_t)(user_id >> (56u - 8u * i));
    }
    uint8_t digest[CRYPTO_SHA256_BYTES];
    crypto_sha256(bytes_make(input, sizeof(input)), digest);
    uint64_t id = 0;
    for (size_t i = 0; i < 8u; i++) {
        id = (id << 8) | digest[i];
    }
    id &= 0x7FFFFFFFFFFFFFFFull;  // Fits SQLite's signed INTEGER on every hub.
    return (id == 0) ? 1u : id;
}

// ===========================================================================
// Registration through a guest invite
// ===========================================================================

// A channel a guest grant may still name: a live #channel that is not
// archived (anything else is skipped, not trusted).
static bool hub_grant_channel_is_open(const Hub *hub, uint64_t channel_id) {
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0) {
        return false;
    }
    const HubChannel *channel = &hub->channels[ch];
    return !channel->is_dm && !channel->is_group_dm && !channel->is_deleted && !channel->is_archived;
}

static ErrCode hub_grant_read(Hub *hub, const uint8_t invite_hash[SDB_INVITE_HASH_BYTES], HubGuestGrant *grant) {
    uint8_t kind = 0;
    uint64_t ids[PROTO_MAX_GUEST_CHANNELS];
    size_t count = 0;
    ErrCode err = sdb_invite_guest(hub->db, invite_hash, &kind, ids, PROTO_MAX_GUEST_CHANNELS, &count);
    if (err != ERR_OK || kind == (uint8_t)PROTO_GUEST_NONE) {
        return err;
    }
    // Fail closed: an unknown stored kind is the most restricted one.
    grant->kind = (kind == (uint8_t)PROTO_GUEST_MULTI) ? PROTO_GUEST_MULTI : PROTO_GUEST_SINGLE;
    size_t limit = (grant->kind == PROTO_GUEST_SINGLE) ? 1u : PROTO_MAX_GUEST_CHANNELS;
    for (size_t i = 0; i < count && grant->count < limit; i++) {
        if (hub_grant_channel_is_open(hub, ids[i])) {
            grant->channel_ids[grant->count] = ids[i];
            grant->count++;
        }
    }
    // Every channel it named is gone or archived: the invite is useless.
    return (grant->count == 0) ? ERR_INVALID_INVITE : ERR_OK;
}

ErrCode hub_guest_apply_invite(Hub *hub, const uint8_t invite_hash[SDB_INVITE_HASH_BYTES], uint64_t user_id,
                               int64_t now_ms, HubGuestGrant *out_grant) {
    HubGuestGrant grant = {0};
    ErrCode err = hub_grant_read(hub, invite_hash, &grant);
    if (err != ERR_OK || grant.kind == PROTO_GUEST_NONE) {
        *out_grant = grant;
        return err;
    }
    err = sdb_set_user_guest(hub->db, user_id, (uint8_t)grant.kind);
    for (size_t i = 0; i < grant.count && err == ERR_OK; i++) {
        err = sdb_insert_member(hub->db, grant.channel_ids[i], user_id, now_ms);
    }
    if (err == ERR_OK) {
        *out_grant = grant;
    }
    return err;
}

void hub_guest_join_granted(Hub *hub, int32_t user_index, const HubGuestGrant *grant) {
    hub->users[user_index].guest_kind = grant->kind;
    for (size_t i = 0; i < grant->count; i++) {
        int32_t ch = hub_find_channel_by_id(hub, grant->channel_ids[i]);
        if (ch >= 0) {
            hub_set_membership(hub, ch, user_index, true);
        }
    }
    // The channels' members learn about the guest (its own connection is
    // not up yet: its bootstrap introduces everything it may see).
    Packet user = hub_user_packet(&hub->users[user_index]);
    hub_broadcast_about(hub, user_index, &user);
    for (size_t i = 0; i < grant->count; i++) {
        int32_t ch = hub_find_channel_by_id(hub, grant->channel_ids[i]);
        if (ch >= 0) {
            Packet member = hub_member_packet(hub, ch, user_index);
            hub_send_to_members(hub, ch, &member);
        }
    }
}
