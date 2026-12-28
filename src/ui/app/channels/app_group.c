#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "crypto/sender_keys.h"
#include "ui/app/app_internal.h"

static int64_t app_group_clock_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

static bool app_group_is_group(const DirChannel *channel) {
    return channel != NULL && channel->dm_peer_id == 0;
}

static uint64_t app_group_bind_channel(const DirChannel *channel) {
    if (channel != NULL && channel->is_shared && channel->crypto_id != 0) {
        return channel->crypto_id;
    }
    return (channel != NULL) ? channel->id : 0u;
}

static uint64_t app_group_bind_user(const AppState *state, const DirChannel *channel, uint64_t user_id) {
    if (channel == NULL || !channel->is_shared || channel->crypto_id == 0) {
        return user_id;
    }
    const DirUser *user = dir_find_user(&state->dir, user_id);
    return (user != NULL) ? user->global_id : 0u;
}

static AppGroupReceiver *app_group_find_receiver(AppState *state, uint64_t channel_id, uint64_t sender_id,
                                                 uint32_t epoch) {
    for (uint32_t i = 0; i < state->group.receiver_count; i++) {
        SkReceiver *rx = &state->group.receivers[i].rx;
        if (rx->channel_id == channel_id && rx->sender_id == sender_id && rx->chain.epoch == epoch) {
            return &state->group.receivers[i];
        }
    }
    return NULL;
}

static void app_group_remove_receiver_at(AppState *state, uint32_t index) {
    AppGroup *group = &state->group;
    sk_receiver_wipe(&group->receivers[index].rx);
    group->receivers[index] = group->receivers[group->receiver_count - 1u];
    crypto_wipe(&group->receivers[group->receiver_count - 1u], sizeof(AppGroupReceiver));
    group->receiver_count--;
}

static void app_group_drop_receivers(AppState *state, uint64_t channel_id, uint64_t sender_id) {
    uint32_t i = 0;
    while (i < state->group.receiver_count) {
        const SkReceiver *rx = &state->group.receivers[i].rx;
        if (rx->channel_id == channel_id && (sender_id == 0 || rx->sender_id == sender_id)) {
            app_group_remove_receiver_at(state, i);
        } else {
            i++;
        }
    }
}

static void app_group_evict_old_epochs(AppState *state, uint64_t channel_id, uint64_t sender_id) {
    for (;;) {
        uint32_t count = 0;
        uint32_t oldest = 0;
        for (uint32_t i = 0; i < state->group.receiver_count; i++) {
            const AppGroupReceiver *r = &state->group.receivers[i];
            if (r->rx.channel_id != channel_id || r->rx.sender_id != sender_id) {
                continue;
            }
            if (count == 0 || r->installed_seq < state->group.receivers[oldest].installed_seq) {
                oldest = i;
            }
            count++;
        }
        if (count <= APP_GROUP_KEEP_EPOCHS) {
            return;
        }
        app_group_remove_receiver_at(state, oldest);
    }
}

static bool app_group_reserve_receiver(AppGroup *group) {
    if (group->receiver_count < group->receiver_cap) {
        return true;
    }
    if (group->receiver_cap >= APP_GROUP_MAX_RECEIVERS) {
        return false;
    }
    uint32_t cap = (group->receiver_cap == 0) ? 32u : group->receiver_cap * 2u;
    cap = (cap > APP_GROUP_MAX_RECEIVERS) ? APP_GROUP_MAX_RECEIVERS : cap;
    AppGroupReceiver *grown = calloc(cap, sizeof(AppGroupReceiver));
    if (grown == NULL) {
        return false;
    }
    if (group->receivers != NULL) {
        memcpy(grown, group->receivers, group->receiver_count * sizeof(AppGroupReceiver));
        crypto_wipe(group->receivers, group->receiver_cap * sizeof(AppGroupReceiver));
        free(group->receivers);
    }
    group->receivers = grown;
    group->receiver_cap = cap;
    return true;
}

static void app_group_persist_receiver(AppState *state, const SkReceiver *rx) {
    if (state->store == NULL) {
        return;
    }
    DbSenderKey key = {0};
    key.channel_id = rx->channel_id;
    key.sender_id = rx->sender_id;
    key.epoch = rx->chain.epoch;
    key.iteration = rx->chain.iteration;
    memcpy(key.chain_key, rx->chain.chain_key, sizeof(key.chain_key));
    if (store_save_sender_key(state->store, &key) != ERR_OK) {
        LOG_WARN("could not persist a group receiver chain");
    }
    crypto_wipe(&key, sizeof(key));
}

static bool app_group_install(AppState *state, uint64_t channel_id, uint64_t sender_id, const SkChain *chain,
                              bool should_persist) {
    if (app_group_find_receiver(state, channel_id, sender_id, chain->epoch) != NULL) {
        return false;
    }
    if (!app_group_reserve_receiver(&state->group)) {
        LOG_WARN("group receiver table full; dropping a sender key");
        return false;
    }
    AppGroupReceiver *slot = &state->group.receivers[state->group.receiver_count++];
    sk_receiver_init(&slot->rx, channel_id, sender_id, chain);
    slot->installed_seq = ++state->group.next_install_seq;
    LOG_INFO("sender key installed: channel %llu sender %llu epoch %08x", (unsigned long long)channel_id,
             (unsigned long long)sender_id, (unsigned)chain->epoch);
    if (should_persist) {
        app_group_persist_receiver(state, &slot->rx);
    }
    app_group_evict_old_epochs(state, channel_id, sender_id);
    return true;
}

void app_group_on_stored_key(const DbSenderKey *key, void *userdata) {
    AppState *state = userdata;
    SkChain chain = {0};
    chain.epoch = key->epoch;
    chain.iteration = key->iteration;
    memcpy(chain.chain_key, key->chain_key, SK_CHAIN_KEY_BYTES);
    app_group_install(state, key->channel_id, key->sender_id, &chain, false);
    sk_chain_wipe(&chain);
}

static void app_group_own_reset(AppOwnSenderKey *own) {
    sk_chain_wipe(&own->chain);
    own->recipient_count = 0;
}

static void app_group_own_release(AppOwnSenderKey *own) {
    app_group_own_reset(own);
    free(own->recipients);
    memset(own, 0, sizeof(*own));
}

static AppOwnSenderKey *app_group_own_slot(AppState *state, uint64_t channel_id, bool should_create) {
    AppOwnSenderKey *free_slot = NULL;
    for (size_t i = 0; i < DIR_MAX_CHANNELS; i++) {
        AppOwnSenderKey *own = &state->group.own[i];
        if (own->channel_id == channel_id) {
            return own;
        }
        if (own->channel_id == 0 && free_slot == NULL) {
            free_slot = own;
        }
    }
    if (!should_create || free_slot == NULL) {
        return NULL;
    }
    free_slot->channel_id = channel_id;
    return free_slot;
}

static bool app_group_own_has_recipient(const AppOwnSenderKey *own, uint64_t user_id) {
    for (uint32_t i = 0; i < own->recipient_count; i++) {
        if (own->recipients[i] == user_id) {
            return true;
        }
    }
    return false;
}

static bool app_group_own_add_recipient(AppOwnSenderKey *own, uint64_t user_id) {
    if (own->recipient_count == own->recipient_cap) {
        uint32_t cap = (own->recipient_cap == 0) ? 16u : own->recipient_cap * 2u;
        uint64_t *grown = realloc(own->recipients, (size_t)cap * sizeof(uint64_t));
        if (grown == NULL) {
            return false;
        }
        own->recipients = grown;
        own->recipient_cap = cap;
    }
    own->recipients[own->recipient_count++] = user_id;
    return true;
}

static bool app_group_own_is_stale(const AppState *state, const AppOwnSenderKey *own) {
    for (uint32_t i = 0; i < own->recipient_count; i++) {
        if (!dir_is_member(&state->dir, own->channel_id, own->recipients[i])) {
            return true;
        }
    }
    return own->chain.iteration == UINT32_MAX;
}

static ErrCode app_group_own_rotate(AppState *state, AppOwnSenderKey *own) {
    app_group_own_reset(own);
    ErrCode err = sk_chain_generate(&own->chain);
    if (err != ERR_OK) {
        return err;
    }
    app_group_install(state, own->channel_id, state->self_user_id, &own->chain, true);
    LOG_INFO("new sender key epoch %08x for channel %llu", (unsigned)own->chain.epoch,
             (unsigned long long)own->channel_id);
    return ERR_OK;
}

static ErrCode app_group_send_key_to(AppState *state, const AppOwnSenderKey *own, uint64_t recipient_id,
                                     const E2eePublicBundle *recipient_key) {
    uint8_t sealed[SK_DIST_SEALED_BYTES];
    size_t sealed_len = 0;
    const DirChannel *channel = dir_find_channel(&state->dir, own->channel_id);
    uint64_t bind_self = app_group_bind_user(state, channel, state->self_user_id);
    uint64_t bind_recipient = app_group_bind_user(state, channel, recipient_id);
    ErrCode err = ERR_NOT_FOUND;
    if (bind_self != 0 && bind_recipient != 0) {
        err = sk_dist_seal(&state->e2ee.identity, bind_self, recipient_key, bind_recipient,
                           (channel != NULL) ? app_group_bind_channel(channel) : own->channel_id, &own->chain, sealed, sizeof(sealed), &sealed_len);
    }
    NetCommand cmd = {0};
    if (err == ERR_OK) {
        err = net_command_make_send_sender_key(own->channel_id, recipient_id, own->chain.epoch,
                                               bytes_make(sealed, sealed_len), &cmd);
    }
    if (err == ERR_OK) {
        err = transport_send(state->transport, &cmd);
        if (err != ERR_OK) {
            net_command_release(&cmd);
        }
    }
    crypto_wipe(sealed, sizeof(sealed));
    return err;
}

static ErrCode app_group_send_key_to_self(AppState *state, AppOwnSenderKey *own) {
    if (app_group_own_has_recipient(own, state->self_user_id)) {
        return ERR_OK;
    }
    ErrCode err = app_group_send_key_to(state, own, state->self_user_id, &state->e2ee.identity.pub);
    if (err == ERR_OK && !app_group_own_add_recipient(own, state->self_user_id)) {
        err = ERR_OUT_OF_MEMORY;
    }
    return err;
}

AppGroupKeyState app_group_member_key_state(const DirUser *member) {
    if (member == NULL || !member->has_e2ee_key) {
        return APP_GROUP_KEY_MISSING;
    }
    return member->e2ee_key_changed ? APP_GROUP_KEY_CHANGED : APP_GROUP_KEY_READY;
}

size_t app_group_list_members_by_key(const AppState *state, const DirChannel *channel, AppGroupKeyState wanted,
                                     const DirUser **out, size_t cap) {
    if (state == NULL || out == NULL || !app_group_is_group(channel)) {
        return 0;
    }
    size_t total = 0;
    size_t first = 0;
    size_t count = dir_channel_members(&state->dir, channel->id, &first);
    for (size_t i = first; i < first + count; i++) {
        const DirUser *member = dir_find_user(&state->dir, state->dir.members[i].user_id);
        if (member == NULL || member->id == state->self_user_id || member->is_bot || member->is_deactivated ||
            app_group_member_key_state(member) != wanted) {
            continue;
        }
        if (wanted == APP_GROUP_KEY_MISSING && state->dir.members[i].is_key_notice_dismissed) {
            continue;
        }
        if (total < cap) {
            out[total] = member;
        }
        total++;
    }
    return total;
}

bool app_group_has_key_notice(const AppState *state, const DirChannel *channel) {
    const DirUser *member = NULL;
    return app_group_list_members_by_key(state, channel, APP_GROUP_KEY_CHANGED, &member, 1u) > 0 ||
           app_group_list_members_by_key(state, channel, APP_GROUP_KEY_MISSING, &member, 1u) > 0;
}

void app_group_dismiss_key_notice(AppState *state, uint64_t channel_id) {
    if (channel_id == 0) {
        return;
    }
    dir_dismiss_key_notice(&state->dir, channel_id);
    if (state->store != NULL && store_dismiss_key_notice(state->store, channel_id) != ERR_OK) {
        LOG_WARN("could not save the dismissed key notice");
    }
    state->needs_redraw = true;
}

static ErrCode app_group_distribute(AppState *state, AppOwnSenderKey *own) {
    ErrCode self_err = app_group_send_key_to_self(state, own);
    if (self_err != ERR_OK) {
        return self_err;
    }
    size_t first = 0;
    size_t count = dir_channel_members(&state->dir, own->channel_id, &first);
    for (size_t i = first; i < first + count; i++) {
        uint64_t user_id = state->dir.members[i].user_id;
        if (user_id == state->self_user_id || app_group_own_has_recipient(own, user_id)) {
            continue;
        }
        const DirUser *member = dir_find_user(&state->dir, user_id);
        if (member != NULL && member->is_bot) {
            continue;
        }
        if (app_group_member_key_state(member) != APP_GROUP_KEY_READY) {
            continue;
        }
        ErrCode err = app_group_send_key_to(state, own, member->id, &member->e2ee_key);
        if (err != ERR_OK) {
            return err;
        }
        if (!app_group_own_add_recipient(own, user_id)) {
            return ERR_OUT_OF_MEMORY;
        }
    }
    return ERR_OK;
}

static ErrCode app_group_prepare_send(AppState *state, const DirChannel *channel, AppOwnSenderKey **out_own) {
    if (!state->e2ee.has_identity || state->self_user_id == 0 || !app_group_is_group(channel)) {
        return ERR_CRYPTO;
    }
    AppOwnSenderKey *own = app_group_own_slot(state, channel->id, true);
    if (own == NULL) {
        return ERR_LIMIT_REACHED;
    }
    ErrCode err = ERR_OK;
    if (own->chain.epoch == 0 || app_group_own_is_stale(state, own)) {
        err = app_group_own_rotate(state, own);
    }
    if (err == ERR_OK) {
        err = app_group_distribute(state, own);
    }
    if (err != ERR_OK) {
        app_group_own_reset(own);
        return err;
    }
    *out_own = own;
    return ERR_OK;
}

static ErrCode app_group_seal_payload_v2(AppState *state, const DirChannel *channel, uint64_t msg_id,
                                         E2eeMsgKind kind, uint64_t target_message_id,
                                         ByteSlice inner, uint8_t *out, size_t cap, size_t *out_len) {
    AppOwnSenderKey *own = NULL;
    ErrCode err = app_group_prepare_send(state, channel, &own);
    if (err != ERR_OK) {
        return err;
    }
    uint64_t bind_self = app_group_bind_user(state, channel, state->self_user_id);
    if (bind_self == 0) {
        return ERR_NOT_FOUND;
    }
    return sk_group_seal_v2(&state->e2ee.identity, &own->chain, app_group_bind_channel(channel), bind_self,
                            (msg_id != 0u) ? msg_id : 1u, app_group_clock_ms(), kind,
                            target_message_id, inner, out, cap, out_len);
}

ErrCode app_group_send_action(AppState *state, const DirChannel *channel, uint64_t client_nonce,
                              ProtoMsgKind kind, uint64_t parent_id, uint64_t target_message_id,
                              bool broadcast, StrSlice text) {
    uint8_t *inner = malloc(E2EE_MAX_INNER_PAYLOAD);
    uint8_t *envelope = malloc(SK_MAX_ENVELOPE_BYTES);
    ErrCode err = (inner == NULL || envelope == NULL) ? ERR_OUT_OF_MEMORY : ERR_OK;
    size_t inner_len = 0;
    size_t env_len = 0;
    if (err == ERR_OK) {
        E2eePayloadInput in = {
            .kind = (E2eeMsgKind)kind,
            .parent_id = parent_id,
            .broadcast_to_channel = broadcast,
            .target_message_id = target_message_id,
            .text = text,
            .attachment = NULL,
        };
        err = e2ee_payload_encode_v2(&in, inner, E2EE_MAX_INNER_PAYLOAD, &inner_len);
    }
    if (err == ERR_OK) {
        err = app_group_seal_payload_v2(state, channel, client_nonce, (E2eeMsgKind)kind,
                                        target_message_id, bytes_make(inner, inner_len), envelope,
                                        SK_MAX_ENVELOPE_BYTES, &env_len);
    }
    NetCommand cmd = {0};
    if (err == ERR_OK) {
        err = net_command_make_send_e2ee_ex(channel->id, client_nonce, kind, parent_id,
                                            target_message_id, broadcast,
                                            bytes_make(envelope, env_len), &cmd);
    }
    if (err == ERR_OK) {
        err = transport_send(state->transport, &cmd);
        if (err != ERR_OK) {
            net_command_release(&cmd);
        }
    }
    if (inner != NULL) {
        crypto_wipe(inner, E2EE_MAX_INNER_PAYLOAD);
    }
    free(inner);
    free(envelope);
    return err;
}

ErrCode app_group_send_text(AppState *state, const DirChannel *channel, uint64_t client_nonce, StrSlice text) {
    return app_group_send_action(state, channel, client_nonce, PROTO_MSG_POST, 0, 0, false, text);
}

ErrCode app_group_seal_text(AppState *state, const DirChannel *channel, StrSlice text,
                            uint8_t *out_env, size_t out_cap, size_t *out_len) {
    return app_group_seal_attachment(state, channel, 0, false, text, NULL, out_env, out_cap, out_len);
}

ErrCode app_group_seal_attachment(AppState *state, const DirChannel *channel, uint64_t parent_id,
                                  bool broadcast, StrSlice text, const Attachment *att,
                                  uint8_t *out_env, size_t out_cap, size_t *out_len) {
    uint8_t *inner = malloc(E2EE_MAX_INNER_PAYLOAD);
    if (inner == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    size_t inner_len = 0;
    E2eePayloadInput in = {
        .kind = E2EE_MSG_POST,
        .parent_id = parent_id,
        .broadcast_to_channel = broadcast,
        .target_message_id = 0u,
        .text = text,
        .attachment = att,
    };
    ErrCode err = e2ee_payload_encode_v2(&in, inner, E2EE_MAX_INNER_PAYLOAD, &inner_len);
    if (err == ERR_OK) {
        uint8_t id_bytes[8];
        crypto_random_bytes(id_bytes, sizeof(id_bytes));
        uint64_t msg_id = 0;
        memcpy(&msg_id, id_bytes, sizeof(msg_id));
        err = app_group_seal_payload_v2(state, channel, msg_id, E2EE_MSG_POST, 0,
                                        bytes_make(inner, inner_len), out_env, out_cap, out_len);
    }
    crypto_wipe(inner, E2EE_MAX_INNER_PAYLOAD);
    free(inner);
    return err;
}

static ErrCode app_group_author_bundle(const AppState *state, uint64_t author_id, const E2eePublicBundle **out) {
    if (author_id == state->self_user_id) {
        *out = &state->e2ee.identity.pub;
        return state->e2ee.has_identity ? ERR_OK : ERR_CRYPTO;
    }
    const DirUser *author = dir_find_user(&state->dir, author_id);
    if (author == NULL || !author->has_e2ee_key) {
        return ERR_NOT_FOUND;
    }
    if (author->e2ee_key_changed) {
        return ERR_IDENTITY_CHANGED;
    }
    *out = &author->e2ee_key;
    return ERR_OK;
}

static ErrCode app_group_open_bound(const AppState *state, const DirChannel *channel, AppGroupReceiver *receiver,
                                    uint64_t author_id, const E2eePublicBundle *bundle, E2eeMsgKind kind,
                                    uint64_t target_message_id, ByteSlice envelope, uint8_t *plain,
                                    size_t plain_cap, size_t *out_len) {
    uint64_t bind_channel = app_group_bind_channel(channel);
    uint64_t bind_author = app_group_bind_user(state, channel, author_id);
    if (bind_author == 0) {
        return ERR_NOT_FOUND;
    }
    SkReceiver bound = receiver->rx;
    bound.channel_id = bind_channel;
    bound.sender_id = bind_author;
    ErrCode err = sk_group_open_v2(bundle, &bound, bind_channel, bind_author, kind, target_message_id, envelope,
                                   app_group_clock_ms(), plain, plain_cap, out_len);
    if (err == ERR_OK) {
        bound.channel_id = receiver->rx.channel_id;
        bound.sender_id = receiver->rx.sender_id;
        receiver->rx = bound;
    }
    crypto_wipe(&bound, sizeof(bound));
    return err;
}

ErrCode app_group_open_ex(AppState *state, const DirChannel *channel, uint64_t author_id,
                          ProtoMsgKind msg_kind, uint64_t target_message_id, ByteSlice envelope,
                          bool is_quiet, uint8_t *plain, size_t plain_cap, size_t *out_len,
                          const char **out_fallback) {
    *out_fallback = "[Unable to decrypt E2EE message]";
    const E2eePublicBundle *bundle = NULL;
    ErrCode err = app_group_author_bundle(state, author_id, &bundle);
    if (err == ERR_IDENTITY_CHANGED) {
        *out_fallback = "[E2EE message locked: sender's identity key changed]";
    }
    if (err != ERR_OK || !app_group_is_group(channel)) {
        return (err != ERR_OK) ? err : ERR_CRYPTO;
    }
    uint32_t epoch = 0;
    uint32_t iteration = 0;
    err = sk_group_peek(envelope, &epoch, &iteration);
    AppGroupReceiver *receiver = (err == ERR_OK) ? app_group_find_receiver(state, channel->id, author_id, epoch)
                                                 : NULL;
    if (receiver == NULL) {
        if (!is_quiet) {
            LOG_WARN("no sender key for channel %llu sender %llu epoch %08x", (unsigned long long)channel->id,
                     (unsigned long long)author_id, (unsigned)epoch);
        }
        return ERR_NOT_FOUND;
    }
    err = app_group_open_bound(state, channel, receiver, author_id, bundle, (E2eeMsgKind)msg_kind,
                               target_message_id, envelope, plain, plain_cap, out_len);
    if (err != ERR_OK) {
        if (!is_quiet) {
            LOG_WARN("group message rejected (epoch %08x iteration %u): %s", (unsigned)epoch,
                     (unsigned)iteration, err_str(err));
        }
        return err;
    }
    app_group_persist_receiver(state, &receiver->rx);
    *out_fallback = NULL;
    return ERR_OK;
}

static bool app_group_reserve_pending_key(AppGroup *group) {
    if (group->pending_key_count < group->pending_key_cap) {
        return true;
    }
    if (group->pending_key_cap >= APP_GROUP_MAX_PENDING_KEYS) {
        return false;
    }
    uint32_t cap = (group->pending_key_cap == 0) ? 8u : group->pending_key_cap * 2u;
    cap = (cap > APP_GROUP_MAX_PENDING_KEYS) ? APP_GROUP_MAX_PENDING_KEYS : cap;
    AppPendingSenderKey *grown = calloc(cap, sizeof(AppPendingSenderKey));
    if (grown == NULL) {
        return false;
    }
    if (group->pending_keys != NULL) {
        memcpy(grown, group->pending_keys, group->pending_key_count * sizeof(AppPendingSenderKey));
        crypto_wipe(group->pending_keys, group->pending_key_cap * sizeof(AppPendingSenderKey));
        free(group->pending_keys);
    }
    group->pending_keys = grown;
    group->pending_key_cap = cap;
    return true;
}

static void app_group_remove_pending_key_at(AppGroup *group, uint32_t index) {
    if (index >= group->pending_key_count) {
        return;
    }
    uint32_t tail = group->pending_key_count - index - 1u;
    if (tail > 0) {
        memmove(&group->pending_keys[index], &group->pending_keys[index + 1u],
                tail * sizeof(AppPendingSenderKey));
    }
    group->pending_key_count--;
    crypto_wipe(&group->pending_keys[group->pending_key_count], sizeof(AppPendingSenderKey));
}

static void app_group_drop_pending_keys(AppState *state, uint64_t channel_id, uint64_t sender_id) {
    uint32_t i = 0;
    while (i < state->group.pending_key_count) {
        const AppPendingSenderKey *k = &state->group.pending_keys[i];
        if (k->channel_id == channel_id && (sender_id == 0 || k->sender_id == sender_id)) {
            app_group_remove_pending_key_at(&state->group, i);
        } else {
            i++;
        }
    }
}

static void app_group_buffer_pending_key(AppState *state, uint64_t channel_id, uint64_t sender_id,
                                         uint32_t epoch, ByteSlice ct) {
    if (channel_id == 0 || sender_id == 0 || epoch == 0 || ct.ptr == NULL || ct.len == 0 ||
        ct.len > PROTO_MAX_SENDER_KEY_BYTES) {
        return;
    }
    AppGroup *group = &state->group;
    for (uint32_t i = 0; i < group->pending_key_count; i++) {
        AppPendingSenderKey *k = &group->pending_keys[i];
        if (k->channel_id == channel_id && k->sender_id == sender_id && k->epoch == epoch) {
            memcpy(k->ciphertext, ct.ptr, ct.len);
            k->ciphertext_len = (uint16_t)ct.len;
            return;
        }
    }
    if (group->pending_key_count >= APP_GROUP_MAX_PENDING_KEYS) {
        app_group_remove_pending_key_at(group, 0);
    }
    if (!app_group_reserve_pending_key(group)) {
        LOG_WARN("could not buffer sender key from user %llu", (unsigned long long)sender_id);
        return;
    }
    AppPendingSenderKey *slot = &group->pending_keys[group->pending_key_count++];
    memset(slot, 0, sizeof(*slot));
    slot->channel_id = channel_id;
    slot->sender_id = sender_id;
    slot->epoch = epoch;
    slot->ciphertext_len = (uint16_t)ct.len;
    memcpy(slot->ciphertext, ct.ptr, ct.len);
}

static bool app_group_try_open_sender_key(AppState *state, uint64_t channel_id, uint64_t sender_id,
                                          uint32_t epoch, ByteSlice ct, bool is_retry,
                                          bool *out_should_keep) {
    *out_should_keep = false;
    if (app_group_find_receiver(state, channel_id, sender_id, epoch) != NULL) {
        return false;
    }
    if (!state->e2ee.has_identity || state->sec.needs_link || state->sec.is_identity_deferred) {
        *out_should_keep = true;
        return false;
    }
    const E2eePublicBundle *sender_key = NULL;
    ErrCode auth_err = app_group_author_bundle(state, sender_id, &sender_key);
    if (auth_err == ERR_IDENTITY_CHANGED || auth_err == ERR_NOT_FOUND) {
        *out_should_keep = true;
        return false;
    }
    if (auth_err != ERR_OK) {
        return false;
    }
    const DirChannel *channel = dir_find_channel(&state->dir, channel_id);
    uint64_t bind_self = app_group_bind_user(state, channel, state->self_user_id);
    uint64_t bind_sender = app_group_bind_user(state, channel, sender_id);
    if (bind_self == 0 || bind_sender == 0) {
        if (!is_retry) {
            LOG_WARN("ignoring a shared-channel sender key from someone without a global id");
        }
        return false;
    }
    SkChain chain = {0};
    ErrCode err = sk_dist_open(&state->e2ee.identity, bind_self, sender_key, bind_sender,
                               (channel != NULL) ? app_group_bind_channel(channel) : channel_id,
                               epoch, ct, &chain);
    bool installed = false;
    if (err == ERR_OK) {
        installed = app_group_install(state, channel_id, sender_id, &chain, true);
    } else if (!is_retry) {
        LOG_WARN("sender key from user %llu rejected: %s", (unsigned long long)sender_id, err_str(err));
    }
    sk_chain_wipe(&chain);
    return installed;
}

void app_group_on_sender_key(AppState *state, const NetEvent *evt) {
    uint64_t channel_id = evt->data.sender_key.channel_id;
    uint64_t sender_id = evt->data.sender_key.sender_id;
    uint32_t epoch = evt->data.sender_key.epoch;
    ByteSlice ct = bytes_make(evt->data.sender_key.ciphertext, evt->data.sender_key.ciphertext_len);
    bool should_buffer = false;
    bool installed = app_group_try_open_sender_key(state, channel_id, sender_id, epoch, ct, false,
                                                   &should_buffer);
    if (should_buffer) {
        app_group_buffer_pending_key(state, channel_id, sender_id, epoch, ct);
        LOG_INFO("buffered sender key from user %llu epoch %08x until identity is trusted",
                 (unsigned long long)sender_id, (unsigned)epoch);
        return;
    }
    if (installed) {
        app_e2ee_replay_pending(state, sender_id);
    }
}

bool app_group_retry_pending_keys(AppState *state, uint64_t sender_id) {
    if (state == NULL || state->group.pending_key_count == 0) {
        return false;
    }
    bool installed_any = false;
    uint32_t i = 0;
    while (i < state->group.pending_key_count) {
        AppPendingSenderKey entry = state->group.pending_keys[i];
        if (sender_id != 0 && entry.sender_id != sender_id) {
            crypto_wipe(&entry, sizeof(entry));
            i++;
            continue;
        }
        bool should_keep = false;
        bool installed = app_group_try_open_sender_key(
            state, entry.channel_id, entry.sender_id, entry.epoch,
            bytes_make(entry.ciphertext, entry.ciphertext_len), true, &should_keep);
        crypto_wipe(&entry, sizeof(entry));
        if (installed) {
            installed_any = true;
        }
        if (should_keep) {
            i++;
        } else {
            app_group_remove_pending_key_at(&state->group, i);
        }
    }
    return installed_any;
}

void app_group_on_peer_key_changed(AppState *state, uint64_t user_id) {
    if (state == NULL || user_id == 0 || user_id == state->self_user_id) {
        return;
    }
    for (size_t i = 0; i < DIR_MAX_CHANNELS; i++) {
        AppOwnSenderKey *own = &state->group.own[i];
        if (own->channel_id != 0 && own->chain.epoch != 0 &&
            app_group_own_has_recipient(own, user_id)) {
            LOG_INFO("retiring sender key epoch %08x in channel %llu (peer %llu key changed)",
                     (unsigned)own->chain.epoch, (unsigned long long)own->channel_id,
                     (unsigned long long)user_id);
            app_group_own_reset(own);
        }
    }
}

static void app_group_forget_channel(AppState *state, uint64_t channel_id) {
    AppOwnSenderKey *own = app_group_own_slot(state, channel_id, false);
    if (own != NULL) {
        app_group_own_release(own);
    }
    app_group_drop_receivers(state, channel_id, 0);
    app_group_drop_pending_keys(state, channel_id, 0);
    app_e2ee_drop_pending_channel(state, channel_id);
}

static void app_group_on_self_removed(AppState *state, uint64_t channel_id) {
    if (dir_find_channel(&state->dir, channel_id) == NULL) {
        return;
    }
    app_group_forget_channel(state, channel_id);
    store_delete_channel(state->store, channel_id);
    bool was_active = state->active_channel_id == channel_id;
    dir_remove_channel(&state->dir, channel_id);
    if (was_active) {
        state->active_channel_id = 0;
        mw_reset(&state->window, 0);
        if (state->dir.channel_count > 0) {
            app_switch_channel(state, state->dir.channels[0].id);
        }
    }
}

static void app_group_on_peer_removed(AppState *state, uint64_t channel_id, uint64_t user_id) {
    dir_remove_member(&state->dir, channel_id, user_id);
    store_delete_member(state->store, channel_id, user_id);
    app_group_drop_receivers(state, channel_id, user_id);
    app_group_drop_pending_keys(state, channel_id, user_id);
    AppOwnSenderKey *own = app_group_own_slot(state, channel_id, false);
    if (own != NULL && own->chain.epoch != 0) {
        LOG_INFO("retiring sender key epoch %08x in channel %llu (member left)", (unsigned)own->chain.epoch,
                 (unsigned long long)channel_id);
        app_group_own_reset(own);
    }
}

void app_group_on_member_left(AppState *state, const NetEvent *evt) {
    uint64_t channel_id = evt->data.member_left.channel_id;
    uint64_t user_id = evt->data.member_left.user_id;
    if (user_id == state->self_user_id) {
        app_group_on_self_removed(state, channel_id);
    } else {
        app_group_on_peer_removed(state, channel_id, user_id);
    }
    state->needs_redraw = true;
}

void app_group_on_connection_change(AppState *state, bool is_online) {
    if (is_online) {
        return;
    }
    for (size_t i = 0; i < DIR_MAX_CHANNELS; i++) {
        state->group.own[i].recipient_count = 0;
    }
}

void app_group_leave_active(AppState *state) {
    const DirChannel *channel = app_active_channel(state);
    if (!app_group_is_group(channel)) {
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_LEAVE_CHANNEL;
    cmd.data.leave_channel.channel_id = channel->id;
    app_send_command(state, &cmd);
}

void app_group_kick(AppState *state, uint64_t user_id) {
    const DirChannel *channel = app_active_channel(state);
    if (!app_group_is_group(channel) || user_id == 0 || user_id == state->self_user_id) {
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_KICK;
    cmd.data.kick.channel_id = channel->id;
    cmd.data.kick.user_id = user_id;
    app_send_command(state, &cmd);
}

void app_group_shutdown(AppState *state) {
    for (size_t i = 0; i < DIR_MAX_CHANNELS; i++) {
        app_group_own_release(&state->group.own[i]);
    }
    if (state->group.receivers != NULL) {
        for (uint32_t i = 0; i < state->group.receiver_count; i++) {
            sk_receiver_wipe(&state->group.receivers[i].rx);
        }
        crypto_wipe(state->group.receivers, state->group.receiver_cap * sizeof(AppGroupReceiver));
        free(state->group.receivers);
    }
    if (state->group.pending_keys != NULL) {
        crypto_wipe(state->group.pending_keys, state->group.pending_key_cap * sizeof(AppPendingSenderKey));
        free(state->group.pending_keys);
    }
    memset(&state->group, 0, sizeof(state->group));
}
