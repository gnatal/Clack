// End-to-End Encryption lifecycle & 1:1 DM sealing/opening (Part 9).
//
// Responsibilities:
//   * Generate or load our long-term Ed25519 + X25519 device identity on
//     account open; encrypt private keys at rest using Argon2id +
//     XChaCha20-Poly1305 and store in the OS keychain (with an encrypted
//     backup in local SQLite `session.e2ee_sealed_identity`).
//   * Publish our signed public key bundle on WELCOME.
//   * Verify incoming peer bundles, apply TOFU pinning, persist to local DB,
//     and alert the user if a peer's Ed25519 identity key ever changes.
//   * Encrypt/decrypt 1:1 DM text messages and encrypted attachment payloads
//     using X25519 + BLAKE2b pairwise keys, XChaCha20-Poly1305 (192-bit CSPRNG
//     nonces) with AAD binding (channel_id || sender_id || msg_id || ts_ms),
//     and Ed25519 sender signatures.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/endian.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "crypto/keychain.h"
#include "ui/app_internal.h"
#include "ui/rich_text.h"
#include "ui/view.h"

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

// ===========================================================================
// Device Identity Lifecycle (Argon2id + OS Keychain)
// ===========================================================================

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

void app_e2ee_shutdown(AppState *state) {
    if (state == NULL) {
        return;
    }
    e2ee_identity_wipe(&state->e2ee.identity);
    crypto_wipe(&state->e2ee, sizeof(state->e2ee));
}

void app_e2ee_publish_identity(AppState *state) {
    if (state == NULL || !state->e2ee.has_identity || state->transport == NULL) {
        return;
    }
    // Part 15: never replace the identity another of our devices published
    // (that would lock every device out of past messages). Linking, a
    // recovery key, or an explicit reset lifts this.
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

// ===========================================================================
// Key Directory Events & TOFU Pinning
// ===========================================================================

void app_e2ee_on_identity_key(AppState *state, const NetEvent *evt) {
    if (state == NULL || evt == NULL) {
        return;
    }
    E2eePublicBundle bundle = {0};
    memcpy(bundle.ed25519_pk, evt->data.identity_key.ed25519_pk, E2EE_ED25519_PK_BYTES);
    memcpy(bundle.x25519_pk, evt->data.identity_key.x25519_pk, E2EE_X25519_PK_BYTES);
    memcpy(bundle.signature, evt->data.identity_key.signature, E2EE_SIG_BYTES);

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
        // Our own account's key: only our signed-in sessions can publish it,
        // so it is trusted as is (and decides whether this device links).
        user->e2ee_key_changed = false;
        user->has_pinned_e2ee_key = true;
        memcpy(user->pinned_ed25519_pk, bundle.ed25519_pk, E2EE_ED25519_PK_BYTES);
        key_changed = false;
        app_sec_on_self_identity(state, &bundle);
    }
    app_e2ee_persist_peer(state, user);
    if (key_changed && user != NULL) {
        LOG_WARN("SECURITY: E2EE identity key changed for @%s!", user->name);
        app_notice(state, "WARNING: @%s's E2EE identity key changed! Verify their Safety Number.",
                   user->name);
    }
}

void app_e2ee_trust_active_dm_peer(AppState *state) {
    const DirChannel *ch = app_active_channel(state);
    if (ch == NULL || ch->dm_peer_id == 0) {
        return;
    }
    if (dir_trust_e2ee_key(&state->dir, ch->dm_peer_id) != ERR_OK) {
        return;
    }
    const DirUser *peer = dir_find_user(&state->dir, ch->dm_peer_id);
    app_e2ee_persist_peer(state, peer);
    app_notice(state, "Accepted new E2EE identity key for @%s.",
               (peer != NULL) ? peer->name : "peer");
}

bool app_e2ee_dm_safety_number(const AppState *state, uint64_t peer_user_id,
                               char out[E2EE_SAFETY_NUMBER_CHARS]) {
    if (state == NULL || !state->e2ee.has_identity || state->self_user_id == 0 ||
        peer_user_id == 0 || out == NULL) {
        return false;
    }
    const DirUser *peer = dir_find_user(&state->dir, peer_user_id);
    if (peer == NULL || !peer->has_e2ee_key) {
        return false;
    }
    e2ee_safety_number(state->self_user_id, state->e2ee.identity.pub.ed25519_pk,
                       peer->id, peer->e2ee_key.ed25519_pk, out);
    return true;
}

// ===========================================================================
// 1:1 DM Sealing & Opening
// ===========================================================================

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
    if (err == ERR_IDENTITY_CHANGED) {
        app_notice(state, "Blocked: peer's E2EE identity key changed. Verify and accept it first.");
        return err;
    }
    if (err == ERR_NOT_FOUND) {
        app_notice(state, "Waiting for peer's E2EE identity key before sending DM.");
        return err;
    }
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
    if (err == ERR_IDENTITY_CHANGED) {
        app_notice(state, "Blocked: peer's E2EE identity key changed. Verify and accept it first.");
        return err;
    }
    if (err == ERR_NOT_FOUND) {
        app_notice(state, "Waiting for peer's E2EE identity key before sending file.");
        return err;
    }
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

// The hub's blob reference must be the one the sender authenticated, or a
// hostile hub could swap the file under a genuine message.
static bool app_e2ee_blob_ref_matches(const NetEvent *evt, const E2eeDmPayload *payload) {
    if (!payload->has_attachment) {
        return true;
    }
    bool matches = evt->data.e2ee_message.has_blob &&
                   attachment_sha_equal(payload->attachment.e2ee.cipher_sha256, evt->data.e2ee_message.blob_sha256) &&
                   payload->attachment.e2ee.cipher_size == evt->data.e2ee_message.blob_size;
    if (!matches) {
        LOG_WARN("E2EE attachment blob ref mismatch on msg %llu",
                 (unsigned long long)evt->data.e2ee_message.message_id);
    }
    return matches;
}

void app_e2ee_on_message(AppState *state, const NetEvent *evt) {
    DirChannel *channel = dir_find_channel(&state->dir, evt->data.e2ee_message.channel_id);
    uint64_t id = evt->data.e2ee_message.message_id;
    if (channel == NULL || id <= channel->last_message_id) {
        return;
    }

    uint8_t dm_key[E2EE_KEY_BYTES];
    uint8_t *plain_buf = malloc(E2EE_MAX_INNER_PAYLOAD);
    if (plain_buf == NULL) {
        return;
    }
    E2eeDmPayload payload = {0};
    bool decrypted = false;
    const char *fallback = "[Unable to decrypt E2EE message]";

    const DirUser *author = dir_find_user(&state->dir, evt->data.e2ee_message.author_id);
    ProtoMsgKind msg_kind = evt->data.e2ee_message.msg_kind;
    uint64_t parent_id = evt->data.e2ee_message.parent_id;
    uint64_t target_id = evt->data.e2ee_message.target_message_id;
    bool broadcast = evt->data.e2ee_message.broadcast_to_channel;
    ByteSlice envelope = bytes_make(evt->data.e2ee_message.ciphertext, evt->data.e2ee_message.ciphertext_len);
    size_t plain_len = 0;
    ErrCode err = ERR_CRYPTO;
    if (channel->dm_peer_id == 0) {
        // Part 10/12: #channels are Sender Keys groups with AAD-bound kind + target_id.
        const char *group_fallback = NULL;
        err = app_group_open_ex(state, channel, evt->data.e2ee_message.author_id, msg_kind,
                                target_id, envelope, plain_buf, E2EE_MAX_INNER_PAYLOAD,
                                &plain_len, &group_fallback);
        if (group_fallback != NULL) {
            fallback = group_fallback;
        }
    } else if (author != NULL && author->has_e2ee_key) {
        if (author->e2ee_key_changed) {
            fallback = "[E2EE message locked: peer's identity key changed]";
        } else if (app_e2ee_derive_for_dm(state, channel, false, dm_key, NULL) == ERR_OK) {
            err = e2ee_dm_open_v2(&author->e2ee_key, dm_key, channel->id, author->id,
                                  (E2eeMsgKind)msg_kind, target_id, envelope, plain_buf,
                                  E2EE_MAX_INNER_PAYLOAD, &plain_len, NULL, NULL);
            crypto_wipe(dm_key, sizeof(dm_key));
        }
    }
    if (err == ERR_OK) {
        err = e2ee_dm_payload_decode(bytes_make(plain_buf, plain_len), &payload);
        decrypted = err == ERR_OK && app_e2ee_blob_ref_matches(evt, &payload);
        if (err != ERR_OK) {
            LOG_WARN("E2EE payload malformed on msg %llu", (unsigned long long)id);
        }
    }

    channel->last_message_id = id;
    if (msg_kind == PROTO_MSG_POST) {
        app_prod_on_message(state, channel->id, evt->data.e2ee_message.author_id);  // Stopped typing.
    }

    // Part 12: MSG_EDIT & MSG_DELETE require verified AEAD + matching inner target & author.
    if (msg_kind == PROTO_MSG_EDIT || msg_kind == PROTO_MSG_DELETE) {
        bool valid_action = decrypted && (ProtoMsgKind)payload.kind == msg_kind &&
                            payload.target_message_id == target_id && target_id != 0;
        if (!valid_action) {
            LOG_WARN("rejecting unauthenticated/mismatched E2EE %s for target %llu",
                     msg_kind == PROTO_MSG_EDIT ? "edit" : "delete",
                     (unsigned long long)target_id);
        } else if (msg_kind == PROTO_MSG_EDIT) {
            if (store_edit_message(state->store, target_id,
                                   evt->data.e2ee_message.author_id, payload.text,
                                   evt->data.e2ee_message.sent_at_ms) != ERR_OK) {
                LOG_WARN("could not queue local message edit");
            }
            static char display[PROTO_MAX_TEXT_BYTES];
            StrSlice disp = app_display_text(payload.text, display, sizeof(display));
            if (channel->id == state->active_channel_id) {
                int64_t idx = mw_find(&state->window, target_id);
                if (idx >= 0 && state->window.items[idx].author_id == evt->data.e2ee_message.author_id) {
                    mw_apply_edit(&state->window, target_id, disp, evt->data.e2ee_message.sent_at_ms);
                }
            }
            if (state->thread.is_open && state->thread.channel_id == channel->id) {
                if (state->thread.root_id == target_id &&
                    state->thread.root_author_id == evt->data.e2ee_message.author_id) {
                    size_t n = (disp.len < PROTO_MAX_TEXT_BYTES) ? disp.len : PROTO_MAX_TEXT_BYTES;
                    memcpy(state->thread.root_body, disp.ptr, n);
                    state->thread.root_body[n] = '\0';
                    state->thread.root_body_len = n;
                    state->thread.root_edited_at_ms = evt->data.e2ee_message.sent_at_ms;
                } else {
                    int64_t tidx = mw_find(&state->thread.window, target_id);
                    if (tidx >= 0 &&
                        state->thread.window.items[tidx].author_id == evt->data.e2ee_message.author_id) {
                        mw_apply_edit(&state->thread.window, target_id, disp,
                                      evt->data.e2ee_message.sent_at_ms);
                    }
                }
            }
        } else {
            // PROTO_MSG_DELETE
            if (store_delete_message(state->store, target_id,
                                     evt->data.e2ee_message.author_id) != ERR_OK) {
                LOG_WARN("could not queue local message delete");
            }
            if (channel->id == state->active_channel_id) {
                int64_t idx = mw_find(&state->window, target_id);
                if (idx >= 0 && state->window.items[idx].author_id == evt->data.e2ee_message.author_id) {
                    uint64_t pid = state->window.items[idx].parent_id;
                    mw_apply_delete(&state->window, target_id);
                    if (pid != 0) {
                        mw_dec_reply_count(&state->window, pid);
                    }
                }
            }
            if (state->thread.is_open && state->thread.channel_id == channel->id) {
                if (state->thread.root_id == target_id &&
                    state->thread.root_author_id == evt->data.e2ee_message.author_id) {
                    state->thread.root_is_deleted = true;
                    state->thread.root_body[0] = '\0';
                    state->thread.root_body_len = 0;
                    state->thread.root_has_attachment = false;
                    memset(&state->thread.root_attachment, 0, sizeof(state->thread.root_attachment));
                } else {
                    int64_t tidx = mw_find(&state->thread.window, target_id);
                    if (tidx >= 0 &&
                        state->thread.window.items[tidx].author_id == evt->data.e2ee_message.author_id) {
                        mw_apply_delete(&state->thread.window, target_id);
                        if (state->thread.root_reply_count > 0) {
                            state->thread.root_reply_count--;
                        }
                    }
                }
            }
        }
        crypto_wipe(plain_buf, E2EE_MAX_INNER_PAYLOAD);
        free(plain_buf);
        return;
    }

    StrSlice body = decrypted ? payload.text : str_from_cstr(fallback);
    if (decrypted) {
        // Inner authenticated fields override wire hints if present.
        parent_id = payload.parent_id;
        broadcast = payload.broadcast_to_channel;
    }
    DbMessage row = {0};
    row.id = id;
    row.channel_id = channel->id;
    row.author_id = evt->data.e2ee_message.author_id;
    row.body = body;
    row.sent_at_ms = evt->data.e2ee_message.sent_at_ms;
    row.has_attachment = decrypted && payload.has_attachment;
    row.parent_id = parent_id;
    row.broadcast_to_channel = broadcast;
    if (row.has_attachment) {
        row.attachment = payload.attachment;
    }
    if (store_insert_message(state->store, &row) != ERR_OK) {
        LOG_ERROR("could not persist decrypted E2EE message");
    }

    if (state->prefs.link_unfurling && decrypted) {
        StrSlice url = {0};
        if (rich_text_first_url(body, &url)) {
            app_unfurl_request(state, url);
        }
    }

    static char display[PROTO_MAX_TEXT_BYTES];
    StrSlice disp = app_display_text(body, display, sizeof(display));
    ChatMessageInput msg = {0};
    msg.id = id;
    msg.author_id = row.author_id;
    msg.author = (author != NULL) ? str_from_cstr(author->name) : str_from_cstr("unknown");
    msg.body = disp;
    msg.sent_at_ms = row.sent_at_ms;
    msg.has_attachment = row.has_attachment;
    msg.attachment = row.attachment;
    msg.parent_id = parent_id;
    msg.broadcast_to_channel = broadcast;

    if (parent_id != 0 && state->thread.is_open && state->thread.channel_id == channel->id &&
        state->thread.root_id == parent_id) {
        mw_insert(&state->thread.window, &msg, MW_TRIM_OLDEST);
        state->thread.root_reply_count++;
    }

    if (channel->id == state->active_channel_id) {
        if (parent_id != 0) {
            mw_bump_reply_count(&state->window, parent_id, row.sent_at_ms);
        }
        bool show_in_feed = (parent_id == 0) || broadcast;
        if (show_in_feed) {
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
        app_mark_read(state, channel);
    } else if (row.author_id != state->self_user_id) {
        channel->unread_count++;
    }

    // Part 15: mentions and keywords can only be found after decryption, so
    // notifications are decided here, on this device, never by the hub.
    if (decrypted && msg_kind == PROTO_MSG_POST) {
        AppIncoming incoming = {
            .channel = channel,
            .message_id = id,
            .author_id = row.author_id,
            .body = body,
            .sent_at_ms = row.sent_at_ms,
            .has_attachment = row.has_attachment,
            .parent_id = parent_id,
        };
        app_notify_on_message(state, &incoming);
    }

    crypto_wipe(plain_buf, E2EE_MAX_INNER_PAYLOAD);
    free(plain_buf);
}

// Part 15: this device takes the account's identity (from a linked device
// or a recovery-key backup). It replaces ours in memory, in the keychain
// and in the session record; then the (identical) key is published.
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
    LOG_INFO("this device now uses the account's E2EE identity %s", state->e2ee.self_fingerprint);
}
