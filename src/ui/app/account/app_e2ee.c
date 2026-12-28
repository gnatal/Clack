#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/endian.h"
#include "core/i18n.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "crypto/keychain.h"
#include "ui/app/app_internal.h"
#include "ui/model/text/rich_text.h"
#include "ui/render/view.h"

#define APP_E2EE_WRAP_BYTES 32u

static int64_t app_e2ee_wall_clock_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

static StrSlice app_e2ee_account_key(const AppState *state, char *buf, size_t cap) {
    return app_account_namespace(&state->config, buf, cap);
}

static bool app_e2ee_uses_keychain(const AppState *state) {
    return state->config.use_keychain && keychain_is_available();
}

static void app_e2ee_persist_peer(AppState *state, const DirUser *user) {
    if (state->store == NULL || user == NULL) {
        return;
    }
    DbPeerIdentity peer = {0};
    peer.user_id = user->id;
    peer.has_key = user->has_e2ee_key;
    if (user->has_e2ee_key) {
        memcpy(peer.ed25519_pk, user->e2ee_key.ed25519_pk, DB_E2EE_PK_BYTES);
        memcpy(peer.x25519_pk, user->e2ee_key.x25519_pk, DB_E2EE_PK_BYTES);
        memcpy(peer.signature, user->e2ee_key.signature, DB_E2EE_SIG_BYTES);
    }
    peer.has_pin = user->has_pinned_e2ee_key;
    if (user->has_pinned_e2ee_key) {
        memcpy(peer.pinned_ed25519_pk, user->pinned_ed25519_pk, DB_E2EE_PK_BYTES);
    }
    peer.key_changed = user->e2ee_key_changed;
    ErrCode err = store_set_peer_identity(state->store, &peer);
    if (err != ERR_OK) {
        LOG_WARN("could not persist peer E2EE identity: %s", err_str(err));
    }
}

static bool app_e2ee_try_unlock_keychain(AppState *state, const DbSession *session) {
    char key_buf[KEYCHAIN_MAX_ACCOUNT_BYTES];
    StrSlice acct = app_e2ee_account_key(state, key_buf, sizeof(key_buf));
    if (acct.len == 0) {
        return false;
    }

    uint8_t wrap[APP_E2EE_WRAP_BYTES];
    size_t wrap_len = 0;
    if (keychain_load(KEYCHAIN_E2EE_WRAP_SERVICE, acct, wrap, sizeof(wrap), &wrap_len) != ERR_OK ||
        wrap_len != APP_E2EE_WRAP_BYTES) {
        crypto_wipe(wrap, sizeof(wrap));
        return false;
    }

    uint8_t sealed[E2EE_SEALED_IDENTITY_BYTES];
    size_t sealed_len = 0;
    bool have_sealed = false;
    if (keychain_load(KEYCHAIN_E2EE_SERVICE, acct, sealed, sizeof(sealed), &sealed_len) == ERR_OK &&
        sealed_len == E2EE_SEALED_IDENTITY_BYTES) {
        have_sealed = true;
    } else if (session != NULL && session->has_e2ee_sealed_identity) {
        memcpy(sealed, session->e2ee_sealed_identity, E2EE_SEALED_IDENTITY_BYTES);
        sealed_len = E2EE_SEALED_IDENTITY_BYTES;
        have_sealed = true;
    }

    bool unlocked = false;
    if (have_sealed) {
        ErrCode err = e2ee_identity_open(bytes_make(sealed, sealed_len),
                                         bytes_make(wrap, sizeof(wrap)), &state->e2ee.identity);
        if (err == ERR_OK) {
            state->e2ee.has_identity = true;
            memcpy(state->e2ee.sealed_identity, sealed, E2EE_SEALED_IDENTITY_BYTES);
            state->e2ee.has_sealed_backup = true;
            e2ee_key_fingerprint(state->e2ee.identity.pub.ed25519_pk, state->e2ee.self_fingerprint);
            unlocked = true;
        } else {
            LOG_WARN("failed to unlock sealed E2EE identity from keychain (%s)", err_str(err));
        }
    }
    crypto_wipe(wrap, sizeof(wrap));
    return unlocked;
}

static void app_e2ee_save_keychain(AppState *state) {
    char key_buf[KEYCHAIN_MAX_ACCOUNT_BYTES];
    StrSlice acct = app_e2ee_account_key(state, key_buf, sizeof(key_buf));
    if (acct.len == 0) {
        return;
    }

    uint8_t wrap[APP_E2EE_WRAP_BYTES];
    crypto_random_bytes(wrap, sizeof(wrap));

    size_t sealed_len = 0;
    ErrCode err = e2ee_identity_seal(&state->e2ee.identity, bytes_make(wrap, sizeof(wrap)),
                                     E2EE_KDF_INTERACTIVE, state->e2ee.sealed_identity,
                                     sizeof(state->e2ee.sealed_identity), &sealed_len);
    if (err == ERR_OK && sealed_len == E2EE_SEALED_IDENTITY_BYTES) {
        state->e2ee.has_sealed_backup = true;
        ErrCode e1 = keychain_save(KEYCHAIN_E2EE_WRAP_SERVICE, acct, bytes_make(wrap, sizeof(wrap)));
        ErrCode e2 = keychain_save(KEYCHAIN_E2EE_SERVICE, acct,
                                   bytes_make(state->e2ee.sealed_identity, sealed_len));
        if (e1 != ERR_OK || e2 != ERR_OK) {
            LOG_WARN("could not save Argon2id-sealed E2EE identity to keychain (%s / %s)",
                     err_str(e1), err_str(e2));
        }
    } else {
        LOG_WARN("could not seal E2EE identity with Argon2id (%s)", err_str(err));
    }
    crypto_wipe(wrap, sizeof(wrap));
}

ErrCode app_e2ee_init(AppState *state, const DbSession *session) {
    if (state == NULL) {
        return ERR_INVALID_ARG;
    }
    memset(&state->e2ee, 0, sizeof(state->e2ee));

    if (app_e2ee_uses_keychain(state) && app_e2ee_try_unlock_keychain(state, session)) {
        LOG_INFO("loaded E2EE identity %s", state->e2ee.self_fingerprint);
        return ERR_OK;
    }

    ErrCode err = e2ee_identity_generate(&state->e2ee.identity);
    if (err != ERR_OK) {
        return err;
    }
    state->e2ee.has_identity = true;
    e2ee_key_fingerprint(state->e2ee.identity.pub.ed25519_pk, state->e2ee.self_fingerprint);
    if (app_e2ee_uses_keychain(state)) {
        app_e2ee_save_keychain(state);
    }
    LOG_INFO("generated new E2EE identity %s", state->e2ee.self_fingerprint);
    return ERR_OK;
}

static void app_e2ee_pending_free_entry(AppE2ee *e2ee, AppPendingE2eeMsg *entry) {
    if (entry->ciphertext != NULL) {
        if (e2ee->pending_msg_bytes >= entry->ciphertext_len) {
            e2ee->pending_msg_bytes -= entry->ciphertext_len;
        } else {
            e2ee->pending_msg_bytes = 0;
        }
        crypto_wipe(entry->ciphertext, entry->ciphertext_len);
        free(entry->ciphertext);
    }
    memset(entry, 0, sizeof(*entry));
}

static void app_e2ee_pending_remove_at(AppE2ee *e2ee, uint32_t index) {
    if (index >= e2ee->pending_msg_count) {
        return;
    }
    app_e2ee_pending_free_entry(e2ee, &e2ee->pending_msgs[index]);
    uint32_t tail = e2ee->pending_msg_count - index - 1u;
    if (tail > 0) {
        memmove(&e2ee->pending_msgs[index], &e2ee->pending_msgs[index + 1u],
                tail * sizeof(AppPendingE2eeMsg));
    }
    e2ee->pending_msg_count--;
    memset(&e2ee->pending_msgs[e2ee->pending_msg_count], 0, sizeof(AppPendingE2eeMsg));
}

static void app_e2ee_pending_clear_all(AppE2ee *e2ee) {
    if (e2ee->pending_msgs != NULL) {
        for (uint32_t i = 0; i < e2ee->pending_msg_count; i++) {
            app_e2ee_pending_free_entry(e2ee, &e2ee->pending_msgs[i]);
        }
        free(e2ee->pending_msgs);
        e2ee->pending_msgs = NULL;
    }
    e2ee->pending_msg_count = 0;
    e2ee->pending_msg_cap = 0;
    e2ee->pending_msg_bytes = 0;
}

static void app_e2ee_pending_mark_resync(AppState *state, uint64_t peer_id) {
    DirUser *peer = dir_find_user(&state->dir, peer_id);
    if (peer != NULL) {
        peer->e2ee_needs_resync = true;
    }
}

static bool app_e2ee_pending_reserve(AppE2ee *e2ee) {
    if (e2ee->pending_msg_count < e2ee->pending_msg_cap) {
        return true;
    }
    if (e2ee->pending_msg_cap >= APP_E2EE_MAX_PENDING_MSGS) {
        return false;
    }
    uint32_t cap = (e2ee->pending_msg_cap == 0) ? 8u : e2ee->pending_msg_cap * 2u;
    cap = (cap > APP_E2EE_MAX_PENDING_MSGS) ? APP_E2EE_MAX_PENDING_MSGS : cap;
    AppPendingE2eeMsg *grown = realloc(e2ee->pending_msgs, (size_t)cap * sizeof(AppPendingE2eeMsg));
    if (grown == NULL) {
        return false;
    }
    e2ee->pending_msgs = grown;
    e2ee->pending_msg_cap = cap;
    return true;
}

static void app_e2ee_pending_buffer(AppState *state, const DirChannel *channel, const NetEvent *evt) {
    size_t ct_len = evt->data.e2ee_message.ciphertext_len;
    if (evt->data.e2ee_message.ciphertext == NULL || ct_len == 0 || ct_len > PROTO_MAX_E2EE_BYTES) {
        return;
    }
    uint64_t msg_id = evt->data.e2ee_message.message_id;
    uint64_t peer_id = (channel->dm_peer_id != 0) ? channel->dm_peer_id : evt->data.e2ee_message.author_id;
    AppE2ee *e2ee = &state->e2ee;
    for (uint32_t i = 0; i < e2ee->pending_msg_count; i++) {
        if (e2ee->pending_msgs[i].message_id == msg_id) {
            return;
        }
    }
    if (e2ee->pending_msg_count >= APP_E2EE_MAX_PENDING_MSGS ||
        ct_len > APP_E2EE_MAX_PENDING_BYTES ||
        e2ee->pending_msg_bytes > APP_E2EE_MAX_PENDING_BYTES - ct_len ||
        !app_e2ee_pending_reserve(e2ee)) {
        app_e2ee_pending_mark_resync(state, peer_id);
        return;
    }
    uint8_t *copy = malloc(ct_len);
    if (copy == NULL) {
        app_e2ee_pending_mark_resync(state, peer_id);
        return;
    }
    memcpy(copy, evt->data.e2ee_message.ciphertext, ct_len);
    uint32_t pos = e2ee->pending_msg_count;
    while (pos > 0 && e2ee->pending_msgs[pos - 1u].message_id > msg_id) {
        pos--;
    }
    if (pos < e2ee->pending_msg_count) {
        memmove(&e2ee->pending_msgs[pos + 1u], &e2ee->pending_msgs[pos],
                (e2ee->pending_msg_count - pos) * sizeof(AppPendingE2eeMsg));
    }
    AppPendingE2eeMsg *slot = &e2ee->pending_msgs[pos];
    memset(slot, 0, sizeof(*slot));
    slot->message_id = msg_id;
    slot->channel_id = evt->data.e2ee_message.channel_id;
    slot->author_id = evt->data.e2ee_message.author_id;
    slot->peer_id = peer_id;
    slot->sent_at_ms = evt->data.e2ee_message.sent_at_ms;
    slot->msg_kind = evt->data.e2ee_message.msg_kind;
    slot->parent_id = evt->data.e2ee_message.parent_id;
    slot->target_message_id = evt->data.e2ee_message.target_message_id;
    slot->broadcast_to_channel = evt->data.e2ee_message.broadcast_to_channel;
    slot->has_blob = evt->data.e2ee_message.has_blob;
    if (slot->has_blob) {
        memcpy(slot->blob_sha256, evt->data.e2ee_message.blob_sha256, PROTO_SHA256_BYTES);
        slot->blob_size = evt->data.e2ee_message.blob_size;
    }
    slot->ciphertext = copy;
    slot->ciphertext_len = ct_len;
    e2ee->pending_msg_count++;
    e2ee->pending_msg_bytes += ct_len;
}

static void app_e2ee_drop_pending_id(AppState *state, uint64_t message_id) {
    AppE2ee *e2ee = &state->e2ee;
    for (uint32_t i = 0; i < e2ee->pending_msg_count; i++) {
        if (e2ee->pending_msgs[i].message_id == message_id) {
            app_e2ee_pending_remove_at(e2ee, i);
            return;
        }
    }
}

void app_e2ee_drop_pending_channel(AppState *state, uint64_t channel_id) {
    if (state == NULL || channel_id == 0) {
        return;
    }
    uint32_t i = 0;
    while (i < state->e2ee.pending_msg_count) {
        if (state->e2ee.pending_msgs[i].channel_id == channel_id) {
            app_e2ee_pending_remove_at(&state->e2ee, i);
        } else {
            i++;
        }
    }
}

void app_e2ee_drop_pending_for(AppState *state, uint64_t channel_id, uint64_t peer_id) {
    if (state == NULL || channel_id == 0) {
        return;
    }
    uint32_t i = 0;
    while (i < state->e2ee.pending_msg_count) {
        const AppPendingE2eeMsg *m = &state->e2ee.pending_msgs[i];
        bool match = m->channel_id == channel_id &&
                     (peer_id == 0 || m->author_id == peer_id || m->peer_id == peer_id);
        if (match) {
            app_e2ee_pending_remove_at(&state->e2ee, i);
        } else {
            i++;
        }
    }
}

void app_e2ee_shutdown(AppState *state) {
    if (state == NULL) {
        return;
    }
    app_e2ee_pending_clear_all(&state->e2ee);
    e2ee_identity_wipe(&state->e2ee.identity);
    crypto_wipe(&state->e2ee, sizeof(state->e2ee));
    replay_set_destroy(&state->dm_replay);
}

void app_e2ee_publish_identity(AppState *state) {
    if (state == NULL || !state->e2ee.has_identity || state->transport == NULL) {
        return;
    }
    if (state->sec.is_identity_deferred || state->sec.needs_link) {
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_PUBLISH_IDENTITY;
    memcpy(cmd.data.publish_identity.ed25519_pk, state->e2ee.identity.pub.ed25519_pk,
           PROTO_IDENTITY_BYTES);
    memcpy(cmd.data.publish_identity.x25519_pk, state->e2ee.identity.pub.x25519_pk,
           PROTO_KEY_BYTES);
    memcpy(cmd.data.publish_identity.signature, state->e2ee.identity.pub.signature,
           PROTO_SIGNATURE_BYTES);
    app_send_command(state, &cmd);
}

void app_e2ee_on_identity_key(AppState *state, const NetEvent *evt) {
    if (state == NULL || evt == NULL) {
        return;
    }
    E2eePublicBundle bundle = {0};
    memcpy(bundle.ed25519_pk, evt->data.identity_key.ed25519_pk, E2EE_ED25519_PK_BYTES);
    memcpy(bundle.x25519_pk, evt->data.identity_key.x25519_pk, E2EE_X25519_PK_BYTES);
    memcpy(bundle.signature, evt->data.identity_key.signature, E2EE_SIG_BYTES);

    const DirUser *before = dir_find_user(&state->dir, evt->data.identity_key.user_id);
    bool had_key = before != NULL && before->has_e2ee_key;
    E2eePublicBundle prev_bundle = {0};
    if (had_key) {
        prev_bundle = before->e2ee_key;
    }

    bool key_changed = false;
    ErrCode err = dir_set_e2ee_key(&state->dir, evt->data.identity_key.user_id, &bundle,
                                   &key_changed);
    if (err != ERR_OK) {
        LOG_WARN("rejected invalid E2EE identity bundle for user %llu (%s)",
                 (unsigned long long)evt->data.identity_key.user_id, err_str(err));
        return;
    }
    DirUser *user = dir_find_user(&state->dir, evt->data.identity_key.user_id);
    if (user != NULL && user->id == state->self_user_id) {
        user->e2ee_key_changed = false;
        user->has_pinned_e2ee_key = true;
        memcpy(user->pinned_ed25519_pk, bundle.ed25519_pk, E2EE_ED25519_PK_BYTES);
        key_changed = false;
        app_sec_on_self_identity(state, &bundle);
        app_e2ee_persist_peer(state, user);
        if (!state->sec.is_identity_deferred && !state->sec.needs_link) {
            app_group_retry_pending_keys(state, 0);
            app_e2ee_replay_pending(state, 0);
        }
        return;
    }
    app_e2ee_persist_peer(state, user);
    if (user == NULL) {
        return;
    }
    bool bundle_changed = had_key && memcmp(&prev_bundle, &bundle, sizeof(bundle)) != 0;
    if (key_changed || bundle_changed) {
        app_group_on_peer_key_changed(state, user->id);
    }
    if (key_changed) {
        LOG_WARN("SECURITY: E2EE identity key changed for @%s!", user->name);
    } else if (!user->e2ee_key_changed) {
        app_group_retry_pending_keys(state, user->id);
        app_e2ee_replay_pending(state, user->id);
    }
}

static void app_e2ee_resync_peer_channels(AppState *state, uint64_t peer_id) {
    for (size_t i = 0; i < state->dir.channel_count; i++) {
        DirChannel *ch = &state->dir.channels[i];
        bool shares = (ch->dm_peer_id == peer_id) ||
                      (ch->dm_peer_id == 0 && dir_is_member(&state->dir, ch->id, peer_id));
        if (shares && ch->last_message_id > 0) {
            app_request_resync(state, ch, peer_id);
        }
    }
}

void app_e2ee_trust_peer(AppState *state, uint64_t peer_id) {
    if (state == NULL || peer_id == 0) {
        return;
    }
    if (dir_trust_e2ee_key(&state->dir, peer_id) != ERR_OK) {
        return;
    }
    DirUser *peer = dir_find_user(&state->dir, peer_id);
    app_e2ee_persist_peer(state, peer);
    app_group_retry_pending_keys(state, peer_id);
    if (peer != NULL && peer->e2ee_needs_resync && state->conn_status == CONN_STATUS_ONLINE) {
        app_e2ee_resync_peer_channels(state, peer_id);
        peer->e2ee_needs_resync = false;
    }
    app_e2ee_replay_pending(state, peer_id);
    app_outbox_flush(state);
    state->needs_redraw = true;
}

void app_e2ee_trust_active_dm_peer(AppState *state) {
    const DirChannel *ch = app_active_channel(state);
    if (ch == NULL || ch->dm_peer_id == 0) {
        return;
    }
    app_e2ee_trust_peer(state, ch->dm_peer_id);
}

const char *app_e2ee_key_change_warning(void) {
    return TR("You cannot send to this contact: their encryption key changed. If you expected that, "
              "choose Accept New Key at the top of your conversation with them.");
}

const char *app_e2ee_send_block_reason(const AppState *state, const DirChannel *channel) {
    if (state == NULL || channel == NULL || channel->dm_peer_id == 0) {
        return NULL;
    }
    const DirUser *peer = dir_find_user(&state->dir, channel->dm_peer_id);
    bool is_blocked = peer != NULL && peer->e2ee_key_changed;
    return is_blocked ? app_e2ee_key_change_warning() : NULL;
}

static ErrCode app_e2ee_derive_for_dm(const AppState *state, const DirChannel *channel,
                                      bool allow_untrusted, uint8_t out_key[E2EE_KEY_BYTES],
                                      const DirUser **out_peer) {
    if (!state->e2ee.has_identity || state->self_user_id == 0 || channel == NULL ||
        channel->dm_peer_id == 0) {
        return ERR_CRYPTO;
    }
    const DirUser *peer = dir_find_user(&state->dir, channel->dm_peer_id);
    if (peer == NULL || !peer->has_e2ee_key) {
        return ERR_NOT_FOUND;
    }
    if (!allow_untrusted && peer->e2ee_key_changed) {
        return ERR_IDENTITY_CHANGED;
    }
    if (out_peer != NULL) {
        *out_peer = peer;
    }
    return e2ee_derive_dm_key(&state->e2ee.identity, state->self_user_id,
                              &peer->e2ee_key, peer->id, channel->id, out_key);
}

ErrCode app_e2ee_send_dm_action(AppState *state, const DirChannel *channel, uint64_t client_nonce,
                                ProtoMsgKind kind, uint64_t parent_id, uint64_t target_message_id,
                                bool broadcast, StrSlice text) {
    uint8_t dm_key[E2EE_KEY_BYTES];
    ErrCode err = app_e2ee_derive_for_dm(state, channel, false, dm_key, NULL);
    if (err != ERR_OK) {
        return err;
    }

    uint8_t *inner = malloc(E2EE_MAX_INNER_PAYLOAD);
    uint8_t *envelope = malloc(E2EE_MAX_ENVELOPE_BYTES);
    if (inner == NULL || envelope == NULL) {
        err = ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    size_t inner_len = 0;
    size_t env_len = 0;
    E2eePayloadInput in = {
        .kind = (E2eeMsgKind)kind,
        .parent_id = parent_id,
        .broadcast_to_channel = broadcast,
        .target_message_id = target_message_id,
        .text = text,
        .attachment = NULL,
    };
    err = e2ee_payload_encode_v2(&in, inner, E2EE_MAX_INNER_PAYLOAD, &inner_len);
    if (err == ERR_OK) {
        uint64_t msg_id = (client_nonce != 0u) ? client_nonce : 1u;
        err = e2ee_dm_seal_v2(&state->e2ee.identity, dm_key, channel->id, state->self_user_id,
                              msg_id, app_e2ee_wall_clock_ms(), (E2eeMsgKind)kind,
                              target_message_id, bytes_make(inner, inner_len),
                              envelope, E2EE_MAX_ENVELOPE_BYTES, &env_len);
    }
    if (err == ERR_OK) {
        NetCommand cmd = {0};
        err = net_command_make_send_e2ee_ex(channel->id, client_nonce, kind, parent_id,
                                            target_message_id, broadcast,
                                            bytes_make(envelope, env_len), &cmd);
        if (err == ERR_OK) {
            err = transport_send(state->transport, &cmd);
            if (err != ERR_OK) {
                net_command_release(&cmd);
            }
        }
    }

cleanup:
    crypto_wipe(dm_key, sizeof(dm_key));
    if (inner != NULL) {
        crypto_wipe(inner, E2EE_MAX_INNER_PAYLOAD);
        free(inner);
    }
    free(envelope);
    return err;
}

ErrCode app_e2ee_send_dm_text(AppState *state, const DirChannel *channel, uint64_t client_nonce,
                              StrSlice text) {
    return app_e2ee_send_dm_action(state, channel, client_nonce, PROTO_MSG_POST, 0, 0, false, text);
}

ErrCode app_e2ee_seal_dm_text(AppState *state, const DirChannel *channel, StrSlice text,
                              uint8_t *out_env, size_t out_cap, size_t *out_len) {
    return app_e2ee_seal_attachment(state, channel, 0, false, text, NULL, out_env, out_cap, out_len);
}

ErrCode app_e2ee_seal_attachment(AppState *state, const DirChannel *channel, uint64_t parent_id,
                                 bool broadcast, StrSlice text, const Attachment *att,
                                 uint8_t *out_env, size_t out_cap, size_t *out_len) {
    uint8_t dm_key[E2EE_KEY_BYTES];
    ErrCode err = app_e2ee_derive_for_dm(state, channel, false, dm_key, NULL);
    if (err != ERR_OK) {
        return err;
    }

    uint8_t *inner = malloc(E2EE_MAX_INNER_PAYLOAD);
    if (inner == NULL) {
        crypto_wipe(dm_key, sizeof(dm_key));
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
    err = e2ee_payload_encode_v2(&in, inner, E2EE_MAX_INNER_PAYLOAD, &inner_len);
    if (err == ERR_OK) {
        uint8_t id_bytes[8];
        crypto_random_bytes(id_bytes, sizeof(id_bytes));
        uint64_t msg_id = clack_read_u64_le(id_bytes);
        if (msg_id == 0u) {
            msg_id = 1u;
        }
        err = e2ee_dm_seal_v2(&state->e2ee.identity, dm_key, channel->id, state->self_user_id,
                              msg_id, app_e2ee_wall_clock_ms(), E2EE_MSG_POST, 0u,
                              bytes_make(inner, inner_len), out_env, out_cap, out_len);
    }
    crypto_wipe(dm_key, sizeof(dm_key));
    crypto_wipe(inner, E2EE_MAX_INNER_PAYLOAD);
    free(inner);
    return err;
}

typedef struct {
    uint64_t message_id;
    uint64_t channel_id;
    uint64_t author_id;
    int64_t sent_at_ms;
    ProtoMsgKind msg_kind;
    uint64_t parent_id;
    uint64_t target_message_id;
    bool broadcast_to_channel;
    bool has_blob;
    const uint8_t *blob_sha256;
    uint64_t blob_size;
    ByteSlice envelope;
} AppE2eeEnvelope;

static AppE2eeEnvelope app_e2ee_env_from_event(const NetEvent *evt) {
    return (AppE2eeEnvelope){
        .message_id = evt->data.e2ee_message.message_id,
        .channel_id = evt->data.e2ee_message.channel_id,
        .author_id = evt->data.e2ee_message.author_id,
        .sent_at_ms = evt->data.e2ee_message.sent_at_ms,
        .msg_kind = evt->data.e2ee_message.msg_kind,
        .parent_id = evt->data.e2ee_message.parent_id,
        .target_message_id = evt->data.e2ee_message.target_message_id,
        .broadcast_to_channel = evt->data.e2ee_message.broadcast_to_channel,
        .has_blob = evt->data.e2ee_message.has_blob,
        .blob_sha256 = evt->data.e2ee_message.has_blob ? evt->data.e2ee_message.blob_sha256 : NULL,
        .blob_size = evt->data.e2ee_message.blob_size,
        .envelope = bytes_make(evt->data.e2ee_message.ciphertext, evt->data.e2ee_message.ciphertext_len),
    };
}

static AppE2eeEnvelope app_e2ee_env_from_pending(const AppPendingE2eeMsg *m) {
    return (AppE2eeEnvelope){
        .message_id = m->message_id,
        .channel_id = m->channel_id,
        .author_id = m->author_id,
        .sent_at_ms = m->sent_at_ms,
        .msg_kind = m->msg_kind,
        .parent_id = m->parent_id,
        .target_message_id = m->target_message_id,
        .broadcast_to_channel = m->broadcast_to_channel,
        .has_blob = m->has_blob,
        .blob_sha256 = m->has_blob ? m->blob_sha256 : NULL,
        .blob_size = m->blob_size,
        .envelope = bytes_make(m->ciphertext, m->ciphertext_len),
    };
}

static bool app_e2ee_blob_ref_matches(const AppE2eeEnvelope *env, const E2eeDmPayload *payload) {
    if (!payload->has_attachment) {
        return true;
    }
    bool matches = env->has_blob && env->blob_sha256 != NULL &&
                   attachment_sha_equal(payload->attachment.e2ee.cipher_sha256, env->blob_sha256) &&
                   payload->attachment.e2ee.cipher_size == env->blob_size;
    if (!matches) {
        LOG_WARN("E2EE attachment blob ref mismatch on msg %llu",
                 (unsigned long long)env->message_id);
    }
    return matches;
}

ErrCode app_e2ee_on_stored_replay(uint64_t replay_key, uint64_t message_id, void *userdata) {
    AppState *state = userdata;
    ReplayVerdict verdict = REPLAY_VERDICT_FRESH;
    return replay_set_check(&state->dm_replay, replay_key, message_id, &verdict);
}

static ErrCode app_e2ee_check_replay(AppState *state, uint64_t channel_id, uint64_t author_id,
                                     uint64_t message_id, ByteSlice envelope, bool *out_is_replay) {
    uint64_t key = 0;
    ReplayVerdict verdict = REPLAY_VERDICT_FRESH;
    ErrCode err = e2ee_dm_replay_key(channel_id, author_id, envelope, &key);
    if (err == ERR_OK) {
        err = replay_set_check(&state->dm_replay, key, message_id, &verdict);
    }
    if (err != ERR_OK) {
        LOG_ERROR("could not check DM %llu for replay: %s", (unsigned long long)message_id, err_str(err));
        return err;
    }
    *out_is_replay = verdict == REPLAY_VERDICT_REPLAYED;
    if (verdict == REPLAY_VERDICT_FRESH && state->store != NULL &&
        store_save_dm_replay(state->store, key, message_id) != ERR_OK) {
        LOG_ERROR("could not persist the replay record of DM %llu", (unsigned long long)message_id);
    }
    return ERR_OK;
}

static ErrCode app_e2ee_open_dm_env(AppState *state, const DirChannel *channel, const DirUser *author,
                                    const AppE2eeEnvelope *env, uint8_t *plain_buf, size_t *out_len,
                                    bool *out_is_replay, const char **out_fallback) {
    if (state->sec.needs_link || state->sec.is_identity_deferred) {
        return ERR_NOT_FOUND;
    }
    if (author == NULL || !author->has_e2ee_key) {
        return ERR_NOT_FOUND;
    }
    if (author->e2ee_key_changed) {
        *out_fallback = "[E2EE message locked: peer's identity key changed]";
        return ERR_IDENTITY_CHANGED;
    }
    uint8_t dm_key[E2EE_KEY_BYTES];
    ErrCode err = app_e2ee_derive_for_dm(state, channel, false, dm_key, NULL);
    if (err == ERR_IDENTITY_CHANGED) {
        *out_fallback = "[E2EE message locked: peer's identity key changed]";
        return err;
    }
    if (err != ERR_OK) {
        return err;
    }
    err = e2ee_dm_open_v2(&author->e2ee_key, dm_key, channel->id, author->id,
                          (E2eeMsgKind)env->msg_kind, env->target_message_id, env->envelope,
                          plain_buf, E2EE_MAX_INNER_PAYLOAD, out_len, NULL, NULL);
    crypto_wipe(dm_key, sizeof(dm_key));
    if (err == ERR_OK) {
        err = app_e2ee_check_replay(state, channel->id, author->id, env->message_id,
                                    env->envelope, out_is_replay);
    }
    return err;
}

static ErrCode app_e2ee_decrypt_env(AppState *state, const DirChannel *channel, const DirUser *author,
                                    const AppE2eeEnvelope *env, bool is_quiet, uint8_t *plain_buf,
                                    E2eeDmPayload *out_payload, bool *out_decrypted,
                                    bool *out_is_replay, const char **out_fallback) {
    *out_decrypted = false;
    *out_is_replay = false;
    *out_fallback = "[Unable to decrypt E2EE message]";
    size_t plain_len = 0;
    ErrCode err = ERR_CRYPTO;
    if (channel->dm_peer_id == 0) {
        const char *group_fallback = NULL;
        err = app_group_open_ex(state, channel, env->author_id, env->msg_kind, env->target_message_id,
                                env->envelope, is_quiet, plain_buf, E2EE_MAX_INNER_PAYLOAD,
                                &plain_len, &group_fallback);
        if (group_fallback != NULL) {
            *out_fallback = group_fallback;
        }
    } else {
        err = app_e2ee_open_dm_env(state, channel, author, env, plain_buf, &plain_len,
                                   out_is_replay, out_fallback);
    }
    if (*out_is_replay || err != ERR_OK) {
        return err;
    }
    err = e2ee_dm_payload_decode(bytes_make(plain_buf, plain_len), out_payload);
    *out_decrypted = (err == ERR_OK) && app_e2ee_blob_ref_matches(env, out_payload);
    if (err != ERR_OK && !is_quiet) {
        LOG_WARN("E2EE payload malformed on msg %llu", (unsigned long long)env->message_id);
    }
    return err;
}

static void app_e2ee_apply_edit(AppState *state, const DirChannel *channel,
                                const AppE2eeEnvelope *env, StrSlice text) {
    uint64_t target_id = env->target_message_id;
    if (state->store != NULL &&
        store_edit_message(state->store, target_id, env->author_id, text, env->sent_at_ms) != ERR_OK) {
        LOG_WARN("could not queue local message edit");
    }
    static char display[PROTO_MAX_TEXT_BYTES];
    StrSlice disp = app_display_text(text, display, sizeof(display));
    if (channel->id == state->active_channel_id) {
        int64_t idx = mw_find(&state->window, target_id);
        if (idx >= 0 && state->window.items[idx].author_id == env->author_id) {
            mw_apply_edit(&state->window, target_id, disp, env->sent_at_ms);
        }
    }
    if (state->thread.is_open && state->thread.channel_id == channel->id) {
        if (state->thread.root_id == target_id && state->thread.root_author_id == env->author_id) {
            size_t n = (disp.len < PROTO_MAX_TEXT_BYTES) ? disp.len : PROTO_MAX_TEXT_BYTES;
            memcpy(state->thread.root_body, disp.ptr, n);
            state->thread.root_body[n] = '\0';
            state->thread.root_body_len = n;
            state->thread.root_edited_at_ms = env->sent_at_ms;
        } else {
            int64_t tidx = mw_find(&state->thread.window, target_id);
            if (tidx >= 0 && state->thread.window.items[tidx].author_id == env->author_id) {
                mw_apply_edit(&state->thread.window, target_id, disp, env->sent_at_ms);
            }
        }
    }
    state->needs_redraw = true;
}

static void app_e2ee_apply_delete(AppState *state, const DirChannel *channel,
                                  const AppE2eeEnvelope *env) {
    uint64_t target_id = env->target_message_id;
    if (state->store != NULL && store_delete_message(state->store, target_id, env->author_id) != ERR_OK) {
        LOG_WARN("could not queue local message delete");
    }
    if (channel->id == state->active_channel_id) {
        int64_t idx = mw_find(&state->window, target_id);
        if (idx >= 0 && state->window.items[idx].author_id == env->author_id) {
            uint64_t pid = state->window.items[idx].parent_id;
            mw_apply_delete(&state->window, target_id);
            if (pid != 0) {
                mw_dec_reply_count(&state->window, pid);
            }
        }
    }
    if (state->thread.is_open && state->thread.channel_id == channel->id) {
        if (state->thread.root_id == target_id && state->thread.root_author_id == env->author_id) {
            state->thread.root_is_deleted = true;
            state->thread.root_body[0] = '\0';
            state->thread.root_body_len = 0;
            state->thread.root_has_attachment = false;
            memset(&state->thread.root_attachment, 0, sizeof(state->thread.root_attachment));
        } else {
            int64_t tidx = mw_find(&state->thread.window, target_id);
            if (tidx >= 0 && state->thread.window.items[tidx].author_id == env->author_id) {
                mw_apply_delete(&state->thread.window, target_id);
                if (state->thread.root_reply_count > 0) {
                    state->thread.root_reply_count--;
                }
            }
        }
    }
    state->needs_redraw = true;
}

static void app_e2ee_apply_action(AppState *state, const DirChannel *channel,
                                  const AppE2eeEnvelope *env, const E2eeDmPayload *payload,
                                  bool decrypted, bool is_buffered, bool is_quiet) {
    bool valid_action = decrypted && (ProtoMsgKind)payload->kind == env->msg_kind &&
                        payload->target_message_id == env->target_message_id &&
                        env->target_message_id != 0;
    if (!valid_action) {
        if (!is_buffered && !is_quiet) {
            LOG_WARN("rejecting unauthenticated/mismatched E2EE %s for target %llu",
                     env->msg_kind == PROTO_MSG_EDIT ? "edit" : "delete",
                     (unsigned long long)env->target_message_id);
        }
        return;
    }
    if (env->msg_kind == PROTO_MSG_EDIT) {
        app_e2ee_apply_edit(state, channel, env, payload->text);
    } else {
        app_e2ee_apply_delete(state, channel, env);
    }
}

static void app_e2ee_build_post(const DirChannel *channel, const DirUser *author,
                                const AppE2eeEnvelope *env, const E2eeDmPayload *payload,
                                bool decrypted, const char *fallback, char *display_buf,
                                size_t display_cap, DbMessage *out_row, ChatMessageInput *out_msg) {
    StrSlice body = decrypted ? payload->text : str_from_cstr(fallback);
    uint64_t parent_id = decrypted ? payload->parent_id : env->parent_id;
    bool broadcast = decrypted ? payload->broadcast_to_channel : env->broadcast_to_channel;
    memset(out_row, 0, sizeof(*out_row));
    out_row->id = env->message_id;
    out_row->channel_id = channel->id;
    out_row->author_id = env->author_id;
    out_row->body = body;
    out_row->sent_at_ms = env->sent_at_ms;
    out_row->has_attachment = decrypted && payload->has_attachment;
    out_row->parent_id = parent_id;
    out_row->broadcast_to_channel = broadcast;
    if (out_row->has_attachment) {
        out_row->attachment = payload->attachment;
    }
    StrSlice disp = app_display_text(body, display_buf, display_cap);
    memset(out_msg, 0, sizeof(*out_msg));
    out_msg->id = env->message_id;
    out_msg->author_id = out_row->author_id;
    out_msg->author = (author != NULL) ? str_from_cstr(author->name) : str_from_cstr("unknown");
    out_msg->body = disp;
    out_msg->sent_at_ms = out_row->sent_at_ms;
    out_msg->has_attachment = out_row->has_attachment;
    out_msg->attachment = out_row->attachment;
    out_msg->parent_id = parent_id;
    out_msg->broadcast_to_channel = broadcast;
}

static void app_e2ee_apply_post_new(AppState *state, DirChannel *channel, const DirUser *author,
                                    const AppE2eeEnvelope *env, const E2eeDmPayload *payload,
                                    bool decrypted, const char *fallback) {
    static char display[PROTO_MAX_TEXT_BYTES];
    DbMessage row = {0};
    ChatMessageInput msg = {0};
    app_e2ee_build_post(channel, author, env, payload, decrypted, fallback, display, sizeof(display),
                        &row, &msg);
    if (state->store != NULL && store_insert_message(state->store, &row) != ERR_OK) {
        LOG_ERROR("could not persist decrypted E2EE message");
    }
    if (state->prefs.link_unfurling && decrypted) {
        StrSlice url = {0};
        if (rich_text_first_url(row.body, &url)) {
            app_unfurl_request(state, url);
        }
    }
    if (row.parent_id != 0 && state->thread.is_open && state->thread.channel_id == channel->id &&
        state->thread.root_id == row.parent_id) {
        mw_insert(&state->thread.window, &msg, MW_TRIM_OLDEST);
        state->thread.root_reply_count++;
    }
    if (channel->id == state->active_channel_id) {
        if (row.parent_id != 0) {
            mw_bump_reply_count(&state->window, row.parent_id, row.sent_at_ms);
        }
        if (row.parent_id == 0 || row.broadcast_to_channel) {
            bool was_at_bottom = ui_feed_is_at_bottom();
            MessageWindow *window = &state->window;
            if (!window->has_newer && (was_at_bottom || window->count < MW_CAPACITY)) {
                if (mw_insert(window, &msg, MW_TRIM_OLDEST) == MW_INSERTED && was_at_bottom) {
                    state->should_scroll_to_bottom = true;
                }
            } else if (!was_at_bottom && window->count >= MW_CAPACITY) {
                window->has_newer = true;
            }
        }
    }
    app_count_incoming(state, channel, row.author_id);
    if (decrypted) {
        AppIncoming incoming = {
            .channel = channel,
            .message_id = row.id,
            .author_id = row.author_id,
            .body = row.body,
            .sent_at_ms = row.sent_at_ms,
            .has_attachment = row.has_attachment,
            .parent_id = row.parent_id,
        };
        app_notify_on_message(state, &incoming);
    }
}

static void app_e2ee_apply_post_replace(AppState *state, const DirChannel *channel,
                                        const DirUser *author, const AppE2eeEnvelope *env,
                                        const E2eeDmPayload *payload) {
    static char display[PROTO_MAX_TEXT_BYTES];
    DbMessage row = {0};
    ChatMessageInput msg = {0};
    app_e2ee_build_post(channel, author, env, payload, true, "", display, sizeof(display),
                        &row, &msg);
    if (state->store != NULL && store_replace_message(state->store, &row) != ERR_OK) {
        LOG_WARN("could not replace locked E2EE message in local store");
    }
    if (state->prefs.link_unfurling) {
        StrSlice url = {0};
        if (rich_text_first_url(row.body, &url)) {
            app_unfurl_request(state, url);
        }
    }
    if (state->thread.is_open && state->thread.channel_id == channel->id) {
        bool is_root = state->thread.root_id == row.id &&
                       state->thread.root_author_id == row.author_id &&
                       !state->thread.root_is_deleted && state->thread.root_edited_at_ms == 0;
        if (is_root) {
            size_t n = (msg.body.len < PROTO_MAX_TEXT_BYTES) ? msg.body.len : PROTO_MAX_TEXT_BYTES;
            memcpy(state->thread.root_body, msg.body.ptr, n);
            state->thread.root_body[n] = '\0';
            state->thread.root_body_len = n;
            state->thread.root_has_attachment = row.has_attachment;
            state->thread.root_attachment = row.attachment;
        } else if (row.parent_id != 0 && state->thread.root_id == row.parent_id) {
            mw_replace(&state->thread.window, &msg);
        }
    }
    if (channel->id == state->active_channel_id && (row.parent_id == 0 || row.broadcast_to_channel)) {
        mw_replace(&state->window, &msg);
    }
    state->needs_redraw = true;
}

static bool app_e2ee_is_resync_match(const DirChannel *channel, const NetEvent *evt) {
    uint64_t id = evt->data.e2ee_message.message_id;
    if (channel->resync_author_id == 0 || id > channel->resync_upto_id) {
        return false;
    }
    if (channel->dm_peer_id != 0) {
        return channel->dm_peer_id == channel->resync_author_id;
    }
    return evt->data.e2ee_message.author_id == channel->resync_author_id;
}

void app_e2ee_on_message(AppState *state, const NetEvent *evt) {
    DirChannel *channel = dir_find_channel(&state->dir, evt->data.e2ee_message.channel_id);
    uint64_t id = evt->data.e2ee_message.message_id;
    if (channel == NULL) {
        return;
    }
    bool is_resync = id <= channel->last_message_id;
    if (is_resync && !app_e2ee_is_resync_match(channel, evt)) {
        return;
    }
    uint8_t *plain_buf = malloc(E2EE_MAX_INNER_PAYLOAD);
    if (plain_buf == NULL) {
        return;
    }
    AppE2eeEnvelope env = app_e2ee_env_from_event(evt);
    const DirUser *author = dir_find_user(&state->dir, env.author_id);
    E2eeDmPayload payload = {0};
    bool decrypted = false;
    bool is_replay = false;
    const char *fallback = "[Unable to decrypt E2EE message]";
    ErrCode err = app_e2ee_decrypt_env(state, channel, author, &env, is_resync, plain_buf,
                                       &payload, &decrypted, &is_replay, &fallback);
    if (is_resync) {
        if (!is_replay && decrypted) {
            app_e2ee_drop_pending_id(state, id);
            if (env.msg_kind == PROTO_MSG_POST) {
                app_e2ee_apply_post_replace(state, channel, author, &env, &payload);
            } else {
                app_e2ee_apply_action(state, channel, &env, &payload, true, false, true);
            }
        }
        goto cleanup;
    }
    channel->last_message_id = id;
    if (is_replay) {
        LOG_WARN("dropping replayed DM envelope delivered as msg %llu", (unsigned long long)id);
        goto cleanup;
    }
    bool should_buffer = !decrypted && (err == ERR_IDENTITY_CHANGED || err == ERR_NOT_FOUND);
    if (should_buffer) {
        app_e2ee_pending_buffer(state, channel, evt);
    }
    if (env.msg_kind == PROTO_MSG_POST) {
        app_prod_on_message(state, channel->id, env.author_id);
        app_e2ee_apply_post_new(state, channel, author, &env, &payload, decrypted, fallback);
    } else {
        app_e2ee_apply_action(state, channel, &env, &payload, decrypted, should_buffer, false);
    }
cleanup:
    crypto_wipe(plain_buf, E2EE_MAX_INNER_PAYLOAD);
    free(plain_buf);
}

static bool app_e2ee_channel_is_resyncing_for(const DirChannel *ch, const AppPendingE2eeMsg *m) {
    return ch->resync_author_id == m->author_id || ch->resync_author_id == m->peer_id ||
           ch->pending_resync_author_id == m->author_id ||
           ch->pending_resync_author_id == m->peer_id;
}

void app_e2ee_replay_pending(AppState *state, uint64_t peer_id) {
    if (state == NULL || state->e2ee.pending_msg_count == 0) {
        return;
    }
    uint8_t *plain_buf = malloc(E2EE_MAX_INNER_PAYLOAD);
    if (plain_buf == NULL) {
        return;
    }
    uint32_t i = 0;
    while (i < state->e2ee.pending_msg_count) {
        const AppPendingE2eeMsg *m = &state->e2ee.pending_msgs[i];
        if (peer_id != 0 && m->author_id != peer_id && m->peer_id != peer_id) {
            i++;
            continue;
        }
        DirChannel *channel = dir_find_channel(&state->dir, m->channel_id);
        if (channel == NULL) {
            app_e2ee_pending_remove_at(&state->e2ee, i);
            continue;
        }
        if (app_e2ee_channel_is_resyncing_for(channel, m)) {
            i++;
            continue;
        }
        AppE2eeEnvelope env = app_e2ee_env_from_pending(m);
        const DirUser *author = dir_find_user(&state->dir, env.author_id);
        E2eeDmPayload payload = {0};
        bool decrypted = false;
        bool is_replay = false;
        const char *fallback = "";
        ErrCode err = app_e2ee_decrypt_env(state, channel, author, &env, true, plain_buf,
                                           &payload, &decrypted, &is_replay, &fallback);
        if (is_replay) {
            app_e2ee_pending_remove_at(&state->e2ee, i);
        } else if (decrypted) {
            if (env.msg_kind == PROTO_MSG_POST) {
                app_e2ee_apply_post_replace(state, channel, author, &env, &payload);
            } else {
                app_e2ee_apply_action(state, channel, &env, &payload, true, false, true);
            }
            app_e2ee_pending_remove_at(&state->e2ee, i);
        } else if (err == ERR_IDENTITY_CHANGED || err == ERR_NOT_FOUND) {
            i++;
        } else {
            app_e2ee_pending_remove_at(&state->e2ee, i);
        }
    }
    crypto_wipe(plain_buf, E2EE_MAX_INNER_PAYLOAD);
    free(plain_buf);
}

void app_e2ee_adopt_identity(AppState *state, const E2eeIdentity *id) {
    if (state == NULL || id == NULL) {
        return;
    }
    e2ee_identity_wipe(&state->e2ee.identity);
    state->e2ee.identity = *id;
    state->e2ee.has_identity = true;
    e2ee_key_fingerprint(state->e2ee.identity.pub.ed25519_pk, state->e2ee.self_fingerprint);
    if (app_e2ee_uses_keychain(state)) {
        app_e2ee_save_keychain(state);
    }
    app_auth_persist_session(state);
    state->sec.needs_link = false;
    state->sec.is_identity_deferred = false;
    app_e2ee_publish_identity(state);
    app_group_retry_pending_keys(state, 0);
    app_e2ee_replay_pending(state, 0);
    LOG_INFO("this device now uses the account's E2EE identity %s", state->e2ee.self_fingerprint);
}
