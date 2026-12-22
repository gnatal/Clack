#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub/hub_ctx.h"
#include "features/channels/channels_api.h"
#include "features/auth/auth_api.h"
#include "enterprise/fed_api.h"
#include "enterprise/fed_internal.h"
#include "platform/plat_net.h"
#include "net/fed.h"
#include "net/tls.h"
#include "storage/segment_log.h"
#include "features/account/db_users.h"
#include "features/channels/db_channels.h"
#include "features/docs/db_docs.h"
#include "features/media/db_emoji.h"
#include "features/messaging/db_messages.h"
#include "features/messaging/messaging_api.h"

static void hub_fed_relay_put(HubFedLink *link, uint64_t crypto_id, uint64_t remote_id, uint64_t local_id) {
    if (crypto_id == 0 || remote_id == 0 || local_id == 0) {
        return;
    }
    link->relay_map[link->relay_map_pos] = (HubFedRelayEntry){
        .crypto_id = crypto_id, .remote_id = remote_id, .local_id = local_id};
    link->relay_map_pos = (link->relay_map_pos + 1u) % HUB_FED_RELAY_MAP_CAP;
    if (link->relay_map_count < HUB_FED_RELAY_MAP_CAP) {
        link->relay_map_count++;
    }
}

static uint64_t hub_fed_relay_to_local(const HubFedLink *link, uint64_t crypto_id, uint64_t remote_id) {
    for (uint32_t i = 0; i < link->relay_map_count; i++) {
        if (link->relay_map[i].crypto_id == crypto_id && link->relay_map[i].remote_id == remote_id) {
            return link->relay_map[i].local_id;
        }
    }
    return remote_id;
}

ErrCode hub_append_remote_user(Hub *hub, uint64_t id, StrSlice name, uint64_t global_id, int32_t *out_index) {
    if (hub->user_count >= HUB_MAX_USERS) {
        return ERR_LIMIT_REACHED;
    }
    bool is_sorted = hub->user_count == 0 || hub->users[hub->user_count - 1].id < id;
    if (id == 0 || global_id == 0 || !is_sorted || !proto_remote_user_name_is_valid(name)) {
        return ERR_INVALID_ARG;
    }
    const char *at = memchr(name.ptr, '@', name.len);
    size_t label_at = (size_t)(at - name.ptr) + 1u;
    HubUser *user = &hub->users[hub->user_count];
    memset(user, 0, sizeof(*user));
    user->id = id;
    memcpy(user->name, name.ptr, name.len);
    user->name_len = name.len;
    user->is_remote = true;
    user->global_id = global_id;
    user->fed_peer = hub_fed_peer_by_label(hub, str_make(name.ptr + label_at, name.len - label_at));
    rate_bucket_init(&user->bucket, &hub->config.live.user_rate, link_now_ms());
    RateLimit key_rate = {.burst = HUB_SENDER_KEY_BURST, .per_second = HUB_SENDER_KEY_PER_SECOND};
    rate_bucket_init(&user->sender_key_bucket, &key_rate, link_now_ms());
    *out_index = (int32_t)hub->user_count;
    hub->user_count++;
    return ERR_OK;
}

static int32_t hub_fed_find_remote(const Hub *hub, uint32_t peer_index, uint64_t global_id) {
    for (uint32_t i = 0; i < hub->user_count; i++) {
        const HubUser *user = &hub->users[i];
        if (user->is_remote && user->fed_peer == peer_index && user->global_id == global_id) {
            return (int32_t)i;
        }
    }
    return -1;
}

static int32_t hub_fed_find_local(const Hub *hub, uint64_t global_id) {
    for (uint32_t i = 0; i < hub->user_count; i++) {
        if (!hub->users[i].is_remote && hub->users[i].global_id == global_id) {
            return (int32_t)i;
        }
    }
    return -1;
}

static bool hub_fed_global_id_is_taken(const Hub *hub, uint64_t global_id) {
    for (uint32_t i = 0; i < hub->user_count; i++) {
        if (hub->users[i].global_id == global_id) {
            return true;
        }
    }
    return false;
}

static ErrCode hub_fed_create_remote(Hub *hub, uint32_t peer_index, StrSlice name, uint64_t global_id,
                                     int32_t *out_index) {
    if (hub_fed_global_id_is_taken(hub, global_id)) {
        return ERR_ALREADY_EXISTS;
    }
    uint8_t token_hash[SDB_TOKEN_HASH_BYTES];
    crypto_random_bytes(token_hash, sizeof(token_hash));
    uint64_t id = 0;
    ErrCode err = sdb_insert_remote_user(hub->db, name, global_id, token_hash, hub_wall_clock_ms(), &id);
    if (err == ERR_OK) {
        err = hub_append_remote_user(hub, id, name, global_id, out_index);
    }
    if (err == ERR_OK) {
        hub->users[*out_index].fed_peer = peer_index;
        hub_broadcast_user(hub, *out_index);
    }
    return err;
}

static ErrCode hub_fed_update_key(Hub *hub, int32_t user_index, const E2eePublicBundle *bundle) {
    HubUser *user = &hub->users[user_index];
    if (!e2ee_bundle_verify(bundle)) {
        return ERR_MALFORMED_PACKET;
    }
    if (user->has_e2ee_key && memcmp(&user->e2ee_key, bundle, sizeof(*bundle)) == 0) {
        return ERR_OK;
    }
    ErrCode err = sdb_set_user_e2ee_key(hub->db, user->id, bundle);
    if (err != ERR_OK) {
        return err;
    }
    user->has_e2ee_key = true;
    user->e2ee_key = *bundle;
    Packet announced = hub_identity_packet(user);
    hub_broadcast_about(hub, user_index, &announced);
    return ERR_OK;
}

static ErrCode hub_fed_on_user(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    char full[PROTO_MAX_NAME_BYTES + 1];
    int n = snprintf(full, sizeof(full), "%.*s@%s", (int)env->body.user.name.len, env->body.user.name.ptr,
                     hub->config.fed_peers[peer_index].label);
    StrSlice name = str_make(full, (n > 0) ? (size_t)n : 0u);
    if (n <= 0 || (size_t)n >= sizeof(full) || !proto_remote_user_name_is_valid(name)) {
        return ERR_MALFORMED_PACKET;
    }
    int32_t index = hub_find_user_by_name(hub, name);
    ErrCode err = ERR_OK;
    if (index < 0) {
        err = hub_fed_create_remote(hub, peer_index, name, env->body.user.global_id, &index);
    } else if (!hub->users[index].is_remote || hub->users[index].fed_peer != peer_index ||
               hub->users[index].global_id != env->body.user.global_id) {
        return ERR_MALFORMED_PACKET;
    }
    if (err == ERR_OK && env->body.user.has_e2ee_key) {
        err = hub_fed_update_key(hub, index, &env->body.user.e2ee_key);
    }
    return err;
}

static ErrCode hub_fed_on_member_env(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    int32_t ch = hub_fed_find_channel(hub, peer_index, env->body.member.crypto_id);
    int32_t user = hub_fed_find_remote(hub, peer_index, env->body.member.global_id);
    if (ch < 0 || user < 0) {
        return ERR_MALFORMED_PACKET;
    }
    bool is_member = hub_is_member(hub, user, ch);
    if (env->body.member.is_member && !is_member) {
        return hub_join_member(hub, ch, user);
    }
    if (!env->body.member.is_member && is_member) {
        return hub_remove_member(hub, ch, user, 0);
    }
    return ERR_OK;
}

static ErrCode hub_fed_store_e2ee(Hub *hub, uint32_t peer_index, int32_t ch, int32_t author, ProtoMsgKind kind,
                                  uint64_t parent_id, uint64_t target_id, uint64_t remote_relay_id,
                                  ByteSlice ciphertext) {
    uint64_t channel_id = hub->channels[ch].id;
    uint64_t message_id = hub->next_message_id + 1u;
    int64_t sent_at = hub_wall_clock_ms();
    Packet msg = {0};
    msg.type = PACKET_E2EE_MESSAGE;
    msg.data.e2ee_message.message_id = message_id;
    msg.data.e2ee_message.channel_id = channel_id;
    msg.data.e2ee_message.author_id = hub->users[author].id;
    msg.data.e2ee_message.sent_at_ms = sent_at;
    msg.data.e2ee_message.msg_kind = kind;
    msg.data.e2ee_message.parent_id = parent_id;
    msg.data.e2ee_message.target_message_id = target_id;
    msg.data.e2ee_message.ciphertext = ciphertext;
    size_t len = 0;
    ErrCode err = proto_packet_encode(&msg, hub->fanout_buf, PROTO_MAX_PACKET_BYTES, &len);
    uint64_t record_bytes = (uint64_t)seglog_record_size(len);
    if (err != ERR_OK || !hub_quota_allows(hub, author, record_bytes)) {
        return ERR_OK;
    }
    ByteSlice payload = bytes_make(hub->fanout_buf, len);
    err = seglog_append(hub->seglog, channel_id, message_id, hub->users[author].id, sent_at,
                        (uint8_t)PACKET_E2EE_MESSAGE, (uint8_t)PROTO_FLAG_E2EE, payload);
    SdbMessageMeta meta = {.message_id = message_id, .channel_id = channel_id, .author_id = hub->users[author].id,
                           .msg_kind = (uint8_t)kind, .parent_id = parent_id, .target_message_id = target_id};
    if (err == ERR_OK) {
        err = sdb_record_message_meta(hub->db, &meta);
    }
    if (err != ERR_OK) {
        return err;
    }
    hub->next_message_id = message_id;
    hub->users[author].stored_bytes += record_bytes;
    if (remote_relay_id != 0) {
        hub_fed_relay_put(&hub->fed.links[peer_index], hub->channels[ch].crypto_id, remote_relay_id, message_id);
    }
    ProtoFrameHeader hdr = {.opcode = (uint8_t)PACKET_E2EE_MESSAGE, .flags = (uint8_t)PROTO_FLAG_E2EE,
                            .channel_id = channel_id, .message_id = message_id};
    hub_fan_out_raw(hub, ch, &hdr, payload);
    return ERR_OK;
}

static ErrCode hub_fed_on_message_env(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    int32_t ch = hub_fed_find_channel(hub, peer_index, env->body.message.crypto_id);
    int32_t author = hub_fed_find_remote(hub, peer_index, env->body.message.sender_global_id);
    if (ch < 0 || author < 0 || !hub_is_member(hub, author, ch)) {
        return ERR_MALFORMED_PACKET;
    }
    if (hub->channels[ch].is_archived ||
        !rate_bucket_take(&hub->users[author].bucket, &hub->config.live.user_rate, link_now_ms())) {
        return ERR_OK;
    }
    return hub_fed_store_e2ee(hub, peer_index, ch, author, PROTO_MSG_POST, 0, 0, env->body.message.relay_id,
                              env->body.message.ciphertext);
}

static ErrCode hub_fed_on_thread_reply_env(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    int32_t ch = hub_fed_find_channel(hub, peer_index, env->body.thread_reply.crypto_id);
    int32_t author = hub_fed_find_remote(hub, peer_index, env->body.thread_reply.sender_global_id);
    if (ch < 0 || author < 0 || !hub_is_member(hub, author, ch)) {
        return ERR_MALFORMED_PACKET;
    }
    if (hub->channels[ch].is_archived ||
        !rate_bucket_take(&hub->users[author].bucket, &hub->config.live.user_rate, link_now_ms())) {
        return ERR_OK;
    }
    uint64_t parent_local = hub_fed_relay_to_local(&hub->fed.links[peer_index], env->body.thread_reply.crypto_id,
                                                   env->body.thread_reply.parent_relay_id);
    return hub_fed_store_e2ee(hub, peer_index, ch, author, PROTO_MSG_POST, parent_local, 0,
                              env->body.thread_reply.relay_id, env->body.thread_reply.ciphertext);
}

static ErrCode hub_fed_on_edit_env(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    int32_t ch = hub_fed_find_channel(hub, peer_index, env->body.edit.crypto_id);
    int32_t author = hub_fed_find_remote(hub, peer_index, env->body.edit.sender_global_id);
    if (ch < 0 || author < 0 || !hub_is_member(hub, author, ch)) {
        return ERR_MALFORMED_PACKET;
    }
    if (hub->channels[ch].is_archived) {
        return ERR_OK;
    }
    uint64_t target_local = hub_fed_relay_to_local(&hub->fed.links[peer_index], env->body.edit.crypto_id,
                                                   env->body.edit.target_relay_id);
    return hub_fed_store_e2ee(hub, peer_index, ch, author, PROTO_MSG_EDIT, 0, target_local, 0,
                              env->body.edit.ciphertext);
}

static ErrCode hub_fed_on_delete_env(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    int32_t ch = hub_fed_find_channel(hub, peer_index, env->body.del.crypto_id);
    int32_t author = hub_fed_find_remote(hub, peer_index, env->body.del.sender_global_id);
    if (ch < 0 || author < 0 || !hub_is_member(hub, author, ch)) {
        return ERR_MALFORMED_PACKET;
    }
    if (hub->channels[ch].is_archived) {
        return ERR_OK;
    }
    uint64_t target_local = hub_fed_relay_to_local(&hub->fed.links[peer_index], env->body.del.crypto_id,
                                                   env->body.del.target_relay_id);
    static const uint8_t tomb[1] = {0};
    return hub_fed_store_e2ee(hub, peer_index, ch, author, PROTO_MSG_DELETE, 0, target_local, 0,
                              bytes_make(tomb, sizeof(tomb)));
}

static ErrCode hub_fed_on_reaction_env(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    int32_t ch = hub_fed_find_channel(hub, peer_index, env->body.reaction.crypto_id);
    int32_t user = hub_fed_find_remote(hub, peer_index, env->body.reaction.sender_global_id);
    if (ch < 0 || user < 0 || !hub_is_member(hub, user, ch)) {
        return ERR_MALFORMED_PACKET;
    }
    uint64_t channel_id = hub->channels[ch].id;
    uint64_t target_local = hub_fed_relay_to_local(&hub->fed.links[peer_index], env->body.reaction.crypto_id,
                                                   env->body.reaction.target_relay_id);
    uint64_t seq = hub->emoji.last_reaction_seq + 1u;
    ErrCode err = sdb_set_reaction(hub->db, target_local, hub->users[user].id, env->body.reaction.emoji, channel_id,
                                   env->body.reaction.is_add, seq);
    if (err != ERR_OK) {
        return err;
    }
    hub->emoji.last_reaction_seq = seq;
    Packet out = {0};
    out.type = PACKET_REACTION;
    out.data.reaction.channel_id = channel_id;
    out.data.reaction.message_id = target_local;
    out.data.reaction.user_id = hub->users[user].id;
    out.data.reaction.name = env->body.reaction.emoji;
    out.data.reaction.is_active = env->body.reaction.is_add;
    out.data.reaction.seq = seq;
    hub_send_to_members(hub, ch, &out);
    return ERR_OK;
}

static ErrCode hub_fed_on_attachment_env(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    int32_t ch = hub_fed_find_channel(hub, peer_index, env->body.attachment.crypto_id);
    int32_t author = hub_fed_find_remote(hub, peer_index, env->body.attachment.sender_global_id);
    if (ch < 0 || author < 0 || !hub_is_member(hub, author, ch)) {
        return ERR_MALFORMED_PACKET;
    }
    if (hub->channels[ch].is_archived ||
        !rate_bucket_take(&hub->users[author].bucket, &hub->config.live.user_rate, link_now_ms())) {
        return ERR_OK;
    }
    return hub_fed_store_e2ee(hub, peer_index, ch, author, PROTO_MSG_POST, 0, 0, env->body.attachment.relay_id,
                              env->body.attachment.ciphertext);
}

static ErrCode hub_fed_on_doc_op_env(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    int32_t ch = hub_fed_find_channel(hub, peer_index, env->body.doc_op.crypto_id);
    int32_t author = hub_fed_find_remote(hub, peer_index, env->body.doc_op.sender_global_id);
    if (ch < 0 || author < 0 || !hub_is_member(hub, author, ch)) {
        return ERR_MALFORMED_PACKET;
    }
    HubChannel *channel = &hub->channels[ch];
    int64_t now_ms = hub_wall_clock_ms();
    SdbDocOp op = {
        .channel_id = channel->id,
        .seq = channel->docs_rev + 1u,
        .doc_id = env->body.doc_op.doc_id,
        .doc_kind = env->body.doc_op.doc_kind,
        .author_id = hub->users[author].id,
        .sent_at_ms = now_ms,
        .member_epoch = channel->member_epoch,
        .ciphertext = env->body.doc_op.ciphertext,
    };
    ErrCode err = sdb_append_doc_op(hub->db, &op, false);
    if (err != ERR_OK) {
        return err;
    }
    channel->docs_rev = op.seq;
    Packet out = {0};
    out.type = PACKET_DOC_OP;
    out.data.doc_op.channel_id = channel->id;
    out.data.doc_op.doc_id = op.doc_id;
    out.data.doc_op.doc_kind = (ProtoDocKind)op.doc_kind;
    out.data.doc_op.seq = op.seq;
    out.data.doc_op.author_id = op.author_id;
    out.data.doc_op.sent_at_ms = now_ms;
    out.data.doc_op.ciphertext = op.ciphertext;
    hub_send_to_members(hub, ch, &out);
    return ERR_OK;
}

static ErrCode hub_fed_on_key_rotate_env(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    int32_t user = hub_fed_find_remote(hub, peer_index, env->body.key_rotate.global_id);
    if (user < 0) {
        return ERR_OK;
    }
    return hub_fed_update_key(hub, user, &env->body.key_rotate.e2ee_key);
}

static ErrCode hub_fed_on_channel_sync_env(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    int32_t ch = hub_fed_find_channel(hub, peer_index, env->body.channel_sync.crypto_id);
    if (ch < 0) {
        LOG_WARN("federation: peer '%s' offered unconfigured channel '%.*s'; ignoring",
                 hub->config.fed_peers[peer_index].label,
                 (int)env->body.channel_sync.channel_name.len, env->body.channel_sync.channel_name.ptr);
        return ERR_OK;
    }
    LOG_INFO("federation: synced channel '#%.*s' (scope=%u) with '%s'",
             (int)env->body.channel_sync.channel_name.len, env->body.channel_sync.channel_name.ptr,
             (unsigned)env->body.channel_sync.history_scope, hub->config.fed_peers[peer_index].label);
    return ERR_OK;
}

static ErrCode hub_fed_on_sender_key_env(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    int32_t ch = hub_fed_find_channel(hub, peer_index, env->body.sender_key.crypto_id);
    int32_t sender = hub_fed_find_remote(hub, peer_index, env->body.sender_key.sender_global_id);
    int32_t recipient = hub_fed_find_local(hub, env->body.sender_key.recipient_global_id);
    if (ch < 0 || sender < 0 || !hub_is_member(hub, sender, ch)) {
        return ERR_MALFORMED_PACKET;
    }
    if (recipient < 0 || !hub_is_member(hub, recipient, ch)) {
        return ERR_OK;
    }
    uint64_t channel_id = hub->channels[ch].id;
    ByteSlice ct = env->body.sender_key.ciphertext;
    uint32_t epoch = env->body.sender_key.epoch;
    ErrCode err = sdb_put_sender_key(hub->db, channel_id, hub->users[sender].id, hub->users[recipient].id, epoch,
                                     ct, hub_wall_clock_ms(), HUB_SENDER_KEY_KEEP_EPOCHS);
    if (err != ERR_OK) {
        return err;
    }
    Packet relay = {0};
    relay.type = PACKET_SENDER_KEY;
    relay.data.sender_key.channel_id = channel_id;
    relay.data.sender_key.sender_id = hub->users[sender].id;
    relay.data.sender_key.epoch = epoch;
    relay.data.sender_key.ciphertext = ct;
    hub_send_to_user(hub, recipient, &relay);
    return ERR_OK;
}

ErrCode hub_fed_dispatch(Hub *hub, HubConn *conn, uint32_t peer_index, const FedEnvelope *env) {
    if (env->type == FED_HELLO) {
        return hub_fed_on_hello(hub, conn, peer_index, env);
    }
    if (!conn->is_fed || !hub->fed.links[peer_index].has_hello_in) {
        return ERR_MALFORMED_PACKET;
    }
    switch (env->type) {
    case FED_USER:         return hub_fed_on_user(hub, peer_index, env);
    case FED_MEMBER:       return hub_fed_on_member_env(hub, peer_index, env);
    case FED_MESSAGE:      return hub_fed_on_message_env(hub, peer_index, env);
    case FED_SENDER_KEY:   return hub_fed_on_sender_key_env(hub, peer_index, env);
    case FED_THREAD_REPLY: return hub_fed_on_thread_reply_env(hub, peer_index, env);
    case FED_EDIT:         return hub_fed_on_edit_env(hub, peer_index, env);
    case FED_DELETE:       return hub_fed_on_delete_env(hub, peer_index, env);
    case FED_REACTION:     return hub_fed_on_reaction_env(hub, peer_index, env);
    case FED_ATTACHMENT:   return hub_fed_on_attachment_env(hub, peer_index, env);
    case FED_DOC_OP:       return hub_fed_on_doc_op_env(hub, peer_index, env);
    case FED_KEY_ROTATE:   return hub_fed_on_key_rotate_env(hub, peer_index, env);
    case FED_CHANNEL_SYNC: return hub_fed_on_channel_sync_env(hub, peer_index, env);
    case FED_HELLO:        break;
    }
    return ERR_MALFORMED_PACKET;
}
