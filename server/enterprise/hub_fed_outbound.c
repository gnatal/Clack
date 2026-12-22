#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub/hub_ctx.h"
#include "enterprise/fed_api.h"
#include "enterprise/fed_internal.h"
#include "platform/plat_net.h"
#include "net/fed.h"
#include "net/tls.h"
#include "storage/segment_log.h"

static uint64_t hub_fed_relay_to_remote(const HubFedLink *link, uint64_t crypto_id, uint64_t local_id) {
    for (uint32_t i = 0; i < link->relay_map_count; i++) {
        if (link->relay_map[i].crypto_id == crypto_id && link->relay_map[i].local_id == local_id) {
            return link->relay_map[i].remote_id;
        }
    }
    return local_id;
}

void hub_fed_send_user(Hub *hub, uint32_t peer_index, int32_t user_index) {
    const HubUser *user = &hub->users[user_index];
    FedEnvelope env = {0};
    env.type = FED_USER;
    env.body.user.global_id = user->global_id;
    env.body.user.name = str_make(user->name, user->name_len);
    env.body.user.has_e2ee_key = user->has_e2ee_key;
    env.body.user.e2ee_key = user->e2ee_key;
    hub_fed_send(hub, peer_index, &env);
}

void hub_fed_send_member_ch(Hub *hub, uint32_t peer_index, uint64_t crypto_id, int32_t user_index,
                                   bool is_member) {
    FedEnvelope env = {0};
    env.type = FED_MEMBER;
    env.body.member.crypto_id = crypto_id;
    env.body.member.global_id = hub->users[user_index].global_id;
    env.body.member.is_member = is_member;
    hub_fed_send(hub, peer_index, &env);
}

void hub_fed_on_member(Hub *hub, int32_t channel_index, int32_t user_index, bool is_member) {
    uint32_t peer = hub->channels[channel_index].fed_peer;
    if (!hub_fed_is_linked(hub, peer)) {
        return;
    }
    if (is_member) {
        hub_fed_send_user(hub, peer, user_index);
    }
    hub_fed_send_member_ch(hub, peer, hub->channels[channel_index].crypto_id, user_index, is_member);
}

void hub_fed_on_message(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t message_id,
                        ByteSlice ciphertext) {
    uint32_t peer = hub->channels[channel_index].fed_peer;
    if (!hub_fed_is_linked(hub, peer) || hub->users[author_index].is_remote) {
        return;
    }
    FedEnvelope env = {0};
    env.type = FED_MESSAGE;
    env.body.message.crypto_id = hub->channels[channel_index].crypto_id;
    env.body.message.sender_global_id = hub->users[author_index].global_id;
    env.body.message.relay_id = message_id;
    env.body.message.ciphertext = ciphertext;
    hub_fed_send(hub, peer, &env);
}

void hub_fed_on_thread_reply(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t message_id,
                             uint64_t parent_id, ByteSlice ciphertext) {
    uint32_t peer = hub->channels[channel_index].fed_peer;
    if (!hub_fed_is_linked(hub, peer) || hub->users[author_index].is_remote) {
        return;
    }
    uint64_t crypto_id = hub->channels[channel_index].crypto_id;
    FedEnvelope env = {0};
    env.type = FED_THREAD_REPLY;
    env.body.thread_reply.crypto_id = crypto_id;
    env.body.thread_reply.sender_global_id = hub->users[author_index].global_id;
    env.body.thread_reply.relay_id = message_id;
    env.body.thread_reply.parent_relay_id = hub_fed_relay_to_remote(&hub->fed.links[peer], crypto_id, parent_id);
    env.body.thread_reply.ciphertext = ciphertext;
    hub_fed_send(hub, peer, &env);
}

void hub_fed_on_edit(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t target_id, ByteSlice ciphertext) {
    uint32_t peer = hub->channels[channel_index].fed_peer;
    if (!hub_fed_is_linked(hub, peer) || hub->users[author_index].is_remote) {
        return;
    }
    uint64_t crypto_id = hub->channels[channel_index].crypto_id;
    FedEnvelope env = {0};
    env.type = FED_EDIT;
    env.body.edit.crypto_id = crypto_id;
    env.body.edit.sender_global_id = hub->users[author_index].global_id;
    env.body.edit.target_relay_id = hub_fed_relay_to_remote(&hub->fed.links[peer], crypto_id, target_id);
    env.body.edit.ciphertext = ciphertext;
    hub_fed_send(hub, peer, &env);
}

void hub_fed_on_delete(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t target_id) {
    uint32_t peer = hub->channels[channel_index].fed_peer;
    if (!hub_fed_is_linked(hub, peer) || hub->users[author_index].is_remote) {
        return;
    }
    uint64_t crypto_id = hub->channels[channel_index].crypto_id;
    FedEnvelope env = {0};
    env.type = FED_DELETE;
    env.body.del.crypto_id = crypto_id;
    env.body.del.sender_global_id = hub->users[author_index].global_id;
    env.body.del.target_relay_id = hub_fed_relay_to_remote(&hub->fed.links[peer], crypto_id, target_id);
    hub_fed_send(hub, peer, &env);
}

void hub_fed_on_reaction(Hub *hub, int32_t channel_index, int32_t user_index, uint64_t target_id, bool is_add,
                         StrSlice emoji) {
    uint32_t peer = hub->channels[channel_index].fed_peer;
    if (!hub_fed_is_linked(hub, peer) || hub->users[user_index].is_remote) {
        return;
    }
    uint64_t crypto_id = hub->channels[channel_index].crypto_id;
    FedEnvelope env = {0};
    env.type = FED_REACTION;
    env.body.reaction.crypto_id = crypto_id;
    env.body.reaction.sender_global_id = hub->users[user_index].global_id;
    env.body.reaction.target_relay_id = hub_fed_relay_to_remote(&hub->fed.links[peer], crypto_id, target_id);
    env.body.reaction.is_add = is_add;
    env.body.reaction.emoji = emoji;
    hub_fed_send(hub, peer, &env);
}

void hub_fed_on_attachment(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t message_id,
                           const uint8_t sha256[32], uint64_t size_bytes, ByteSlice ciphertext) {
    uint32_t peer = hub->channels[channel_index].fed_peer;
    if (!hub_fed_is_linked(hub, peer) || hub->users[author_index].is_remote || size_bytes == 0) {
        return;
    }
    FedEnvelope env = {0};
    env.type = FED_ATTACHMENT;
    env.body.attachment.crypto_id = hub->channels[channel_index].crypto_id;
    env.body.attachment.sender_global_id = hub->users[author_index].global_id;
    env.body.attachment.relay_id = message_id;
    memcpy(env.body.attachment.sha256, sha256, 32u);
    env.body.attachment.size_bytes = size_bytes;
    env.body.attachment.ciphertext = ciphertext;
    hub_fed_send(hub, peer, &env);
}

void hub_fed_on_doc_op(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t doc_id, uint8_t doc_kind,
                       uint64_t seq, ByteSlice ciphertext) {
    uint32_t peer = hub->channels[channel_index].fed_peer;
    if (!hub_fed_is_linked(hub, peer) || hub->users[author_index].is_remote) {
        return;
    }
    FedEnvelope env = {0};
    env.type = FED_DOC_OP;
    env.body.doc_op.crypto_id = hub->channels[channel_index].crypto_id;
    env.body.doc_op.sender_global_id = hub->users[author_index].global_id;
    env.body.doc_op.doc_id = doc_id;
    env.body.doc_op.doc_kind = doc_kind;
    env.body.doc_op.seq = seq;
    env.body.doc_op.ciphertext = ciphertext;
    hub_fed_send(hub, peer, &env);
}

void hub_fed_on_key_rotate(Hub *hub, int32_t user_index) {
    if (user_index < 0 || (uint32_t)user_index >= hub->user_count || hub->users[user_index].is_remote ||
        !hub->users[user_index].has_e2ee_key) {
        return;
    }
    int64_t now_ms = hub_wall_clock_ms();
    for (uint32_t p = 0; p < hub->config.fed_peer_count; p++) {
        if (!hub_fed_is_linked(hub, p)) {
            continue;
        }
        FedEnvelope env = {0};
        env.type = FED_KEY_ROTATE;
        env.body.key_rotate.global_id = hub->users[user_index].global_id;
        env.body.key_rotate.e2ee_key = hub->users[user_index].e2ee_key;
        env.body.key_rotate.rotated_at_ms = now_ms;
        hub_fed_send(hub, p, &env);
    }
}

void hub_fed_on_sender_key(Hub *hub, int32_t channel_index, int32_t sender_index, int32_t recipient_index,
                           uint32_t epoch, ByteSlice ciphertext) {
    uint32_t peer = hub->channels[channel_index].fed_peer;
    if (!hub->channels[channel_index].is_shared || hub->users[recipient_index].fed_peer != peer ||
        !hub_fed_is_linked(hub, peer)) {
        return;
    }
    FedEnvelope env = {0};
    env.type = FED_SENDER_KEY;
    env.body.sender_key.crypto_id = hub->channels[channel_index].crypto_id;
    env.body.sender_key.sender_global_id = hub->users[sender_index].global_id;
    env.body.sender_key.recipient_global_id = hub->users[recipient_index].global_id;
    env.body.sender_key.epoch = epoch;
    env.body.sender_key.ciphertext = ciphertext;
    hub_fed_send(hub, peer, &env);
}
