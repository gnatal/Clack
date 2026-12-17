#include "net/transport.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/emoji_data.h"
#include "core/log.h"
#include "net/transport_internal.h"
#include "platform/plat_net.h"

#define COMMAND_QUEUE_CAPACITY 1024u
// The network thread waits when this is full (backpressure, never drops),
// and the UI drains up to APP_MAX_EVENTS_PER_DRAIN per loop, so a deeper
// queue only costs memory: every slot gets dirtied as the ring wraps.
// Part 22: 256 slots (NetEvent is ~2 KB, so 512 KiB) instead of 1024: a
// 50,000-message sync dirtied all 2 MiB and the backlog drains just as fast.
#define EVENT_QUEUE_CAPACITY   256u
#define RECONNECT_DELAY_MS     2000
#define EVENT_PUSH_WAIT_MS     100u
#define POLL_MAX_WAIT_MS       1000
#define TX_BUFFER_BYTES        (256u * 1024u)
// Contiguous arena slabs for cross-thread message text (zero per-message malloc).
#define CMD_SLAB_BYTES         (128u * 1024u)
#define EVENT_SLAB_BYTES       (256u * 1024u)


// ===========================================================================
// Command / event ownership helpers
// ===========================================================================

static char *net_copy_text(StrSlice text) {
    char *copy = malloc(text.len + 1);
    if (copy != NULL) {
        memcpy(copy, text.ptr, text.len);
        copy[text.len] = '\0';
    }
    return copy;
}

ErrCode net_command_make_send_text_nonce(uint64_t channel_id, uint64_t client_nonce, StrSlice text,
                                         NetCommand *out_cmd) {
    if (out_cmd == NULL || channel_id == 0 || !proto_text_is_valid(text)) {
        return ERR_INVALID_ARG;
    }
    char *copy = net_copy_text(text);
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_SEND_TEXT;
    cmd.data.send_text.channel_id = channel_id;
    cmd.data.send_text.client_nonce = client_nonce;
    cmd.data.send_text.text = copy;
    cmd.data.send_text.text_len = text.len;
    cmd.data.send_text.slab_offset = SLAB_RING_INVALID_OFFSET;
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_send_text(uint64_t channel_id, StrSlice text, NetCommand *out_cmd) {
    return net_command_make_send_text_nonce(channel_id, 0u, text, out_cmd);
}

ErrCode net_command_make_upload(uint64_t channel_id, const Attachment *attachment, uint8_t **bytes,
                                NetCommand *out_cmd) {
    if (out_cmd == NULL || channel_id == 0 || bytes == NULL || *bytes == NULL ||
        !attachment_is_valid(attachment)) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_UPLOAD;
    cmd.data.upload.channel_id = channel_id;
    cmd.data.upload.attachment = *attachment;
    cmd.data.upload.bytes = *bytes;
    *bytes = NULL;
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_e2ee_upload_ex(uint64_t channel_id, uint64_t parent_id,
                                        bool broadcast_to_channel,
                                        const uint8_t cipher_sha256[ATTACH_SHA256_BYTES],
                                        uint64_t cipher_size, ByteSlice envelope, uint8_t **bytes,
                                        NetCommand *out_cmd) {
    if (out_cmd == NULL || channel_id == 0 || (broadcast_to_channel && parent_id == 0) ||
        cipher_sha256 == NULL || cipher_size == 0 || cipher_size > ATTACH_MAX_BYTES ||
        envelope.ptr == NULL || envelope.len == 0 || envelope.len > PROTO_MAX_E2EE_BYTES ||
        bytes == NULL || *bytes == NULL) {
        return ERR_INVALID_ARG;
    }
    uint8_t *env_copy = malloc(envelope.len);
    if (env_copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(env_copy, envelope.ptr, envelope.len);
    NetCommand cmd = {0};
    cmd.type = NET_CMD_UPLOAD;
    cmd.data.upload.channel_id = channel_id;
    cmd.data.upload.is_e2ee = true;
    cmd.data.upload.parent_id = parent_id;
    cmd.data.upload.broadcast_to_channel = broadcast_to_channel;
    cmd.data.upload.e2ee_envelope = env_copy;
    cmd.data.upload.e2ee_envelope_len = envelope.len;
    memcpy(cmd.data.upload.attachment.sha256, cipher_sha256, ATTACH_SHA256_BYTES);
    cmd.data.upload.attachment.size = cipher_size;
    cmd.data.upload.bytes = *bytes;
    *bytes = NULL;
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_e2ee_upload(uint64_t channel_id,
                                     const uint8_t cipher_sha256[ATTACH_SHA256_BYTES],
                                     uint64_t cipher_size, ByteSlice envelope, uint8_t **bytes,
                                     NetCommand *out_cmd) {
    return net_command_make_e2ee_upload_ex(channel_id, 0u, false, cipher_sha256, cipher_size,
                                           envelope, bytes, out_cmd);
}

ErrCode net_command_make_send_e2ee_ex(uint64_t channel_id, uint64_t client_nonce,
                                      ProtoMsgKind msg_kind, uint64_t parent_id,
                                      uint64_t target_message_id, bool broadcast_to_channel,
                                      ByteSlice ciphertext, NetCommand *out_cmd) {
    if (out_cmd == NULL || channel_id == 0 || ciphertext.ptr == NULL || ciphertext.len == 0 ||
        ciphertext.len > PROTO_MAX_E2EE_BYTES) {
        return ERR_INVALID_ARG;
    }
    if ((msg_kind == PROTO_MSG_POST && (target_message_id != 0 || (broadcast_to_channel && parent_id == 0))) ||
        (msg_kind != PROTO_MSG_POST && (target_message_id == 0 || parent_id != 0 || broadcast_to_channel))) {
        return ERR_INVALID_ARG;
    }
    uint8_t *copy = malloc(ciphertext.len);
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(copy, ciphertext.ptr, ciphertext.len);
    NetCommand cmd = {0};
    cmd.type = NET_CMD_SEND_E2EE;
    cmd.data.send_e2ee.channel_id = channel_id;
    cmd.data.send_e2ee.client_nonce = client_nonce;
    cmd.data.send_e2ee.msg_kind = msg_kind;
    cmd.data.send_e2ee.parent_id = parent_id;
    cmd.data.send_e2ee.target_message_id = target_message_id;
    cmd.data.send_e2ee.broadcast_to_channel = broadcast_to_channel;
    cmd.data.send_e2ee.ciphertext = copy;
    cmd.data.send_e2ee.ciphertext_len = ciphertext.len;
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_send_e2ee(uint64_t channel_id, uint64_t client_nonce, ByteSlice ciphertext,
                                   NetCommand *out_cmd) {
    return net_command_make_send_e2ee_ex(channel_id, client_nonce, PROTO_MSG_POST, 0u, 0u, false,
                                         ciphertext, out_cmd);
}

ErrCode net_command_make_send_sender_key(uint64_t channel_id, uint64_t recipient_id, uint32_t epoch,
                                         ByteSlice ciphertext, NetCommand *out_cmd) {
    if (out_cmd == NULL || channel_id == 0 || recipient_id == 0 || epoch == 0 || ciphertext.ptr == NULL ||
        ciphertext.len == 0 || ciphertext.len > PROTO_MAX_SENDER_KEY_BYTES) {
        return ERR_INVALID_ARG;
    }
    uint8_t *copy = malloc(ciphertext.len);
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(copy, ciphertext.ptr, ciphertext.len);
    NetCommand cmd = {0};
    cmd.type = NET_CMD_SEND_SENDER_KEY;
    cmd.data.send_sender_key.channel_id = channel_id;
    cmd.data.send_sender_key.recipient_id = recipient_id;
    cmd.data.send_sender_key.epoch = epoch;
    cmd.data.send_sender_key.ciphertext = copy;
    cmd.data.send_sender_key.ciphertext_len = ciphertext.len;
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_emote_upload(StrSlice name, const Attachment *attachment, uint8_t **bytes,
                                      NetCommand *out_cmd) {
    if (out_cmd == NULL || bytes == NULL || *bytes == NULL || !emote_name_is_valid(name) ||
        !attachment_is_valid(attachment) || attachment->size > EMOTE_MAX_BYTES) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_UPLOAD;
    memcpy(cmd.data.upload.emote_name, name.ptr, name.len);
    cmd.data.upload.attachment = *attachment;
    cmd.data.upload.bytes = *bytes;
    *bytes = NULL;
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_avatar_upload(const Attachment *attachment, uint8_t **bytes, NetCommand *out_cmd) {
    if (out_cmd == NULL || bytes == NULL || *bytes == NULL || !attachment_is_valid(attachment) ||
        attachment->size > AVATAR_MAX_SOURCE_BYTES) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_UPLOAD;
    cmd.data.upload.is_avatar = true;
    cmd.data.upload.attachment = *attachment;
    cmd.data.upload.bytes = *bytes;
    *bytes = NULL;
    *out_cmd = cmd;
    return ERR_OK;
}

static void net_copy_field(char *out, StrSlice text) {
    if (text.len > 0) {
        memcpy(out, text.ptr, text.len);
    }
    out[text.len] = '\0';
}

ErrCode net_command_make_set_profile(StrSlice display_name, StrSlice status, StrSlice bio, NetCommand *out_cmd) {
    if (out_cmd == NULL || !profile_display_name_is_valid(display_name) || !profile_status_is_valid(status) ||
        !profile_bio_is_valid(bio)) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_SET_PROFILE;
    net_copy_field(cmd.data.set_profile.display_name, display_name);
    net_copy_field(cmd.data.set_profile.status, status);
    net_copy_field(cmd.data.set_profile.bio, bio);
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_scheduled_create(uint64_t channel_id, int64_t deliver_at_ms, uint64_t parent_id,
                                          bool broadcast_to_channel, ByteSlice ciphertext,
                                          NetCommand *out_cmd) {
    if (out_cmd == NULL || channel_id == 0 || deliver_at_ms <= 0 ||
        (broadcast_to_channel && parent_id == 0) ||
        ciphertext.ptr == NULL || ciphertext.len == 0 || ciphertext.len > PROTO_MAX_E2EE_BYTES) {
        return ERR_INVALID_ARG;
    }
    uint8_t *copy = malloc(ciphertext.len);
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(copy, ciphertext.ptr, ciphertext.len);
    NetCommand cmd = {0};
    cmd.type = NET_CMD_SCHEDULED_CREATE;
    cmd.data.scheduled_create.channel_id = channel_id;
    cmd.data.scheduled_create.deliver_at_ms = deliver_at_ms;
    cmd.data.scheduled_create.parent_id = parent_id;
    cmd.data.scheduled_create.broadcast_to_channel = broadcast_to_channel;
    cmd.data.scheduled_create.ciphertext = copy;
    cmd.data.scheduled_create.ciphertext_len = ciphertext.len;
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_bookmark_sync(uint64_t version, ByteSlice blob, NetCommand *out_cmd) {
    if (out_cmd == NULL || version == 0 || blob.ptr == NULL || blob.len == 0 ||
        blob.len > PROTO_MAX_BOOKMARK_BLOB_BYTES) {
        return ERR_INVALID_ARG;
    }
    uint8_t *copy = malloc(blob.len);
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(copy, blob.ptr, blob.len);
    NetCommand cmd = {0};
    cmd.type = NET_CMD_BOOKMARK_SYNC;
    cmd.data.bookmark_sync.version = version;
    cmd.data.bookmark_sync.blob = copy;
    cmd.data.bookmark_sync.blob_len = blob.len;
    *out_cmd = cmd;
    return ERR_OK;
}

void net_credentials_wipe(NetCredentials *credentials) {
    if (credentials != NULL) {
        crypto_wipe(credentials, sizeof(*credentials));
    }
}

void net_command_release(NetCommand *cmd) {
    if (cmd == NULL) {
        return;
    }
    if (cmd->type == NET_CMD_SEND_TEXT) {
        if (cmd->data.send_text.slab != NULL) {
            slab_ring_release(cmd->data.send_text.slab, cmd->data.send_text.slab_offset);
            cmd->data.send_text.slab = NULL;
            cmd->data.send_text.slab_offset = SLAB_RING_INVALID_OFFSET;
        } else {
            free(cmd->data.send_text.text);
        }
        cmd->data.send_text.text = NULL;
        cmd->data.send_text.text_len = 0;
    } else if (cmd->type == NET_CMD_UPLOAD) {
        bigbuf_free(cmd->data.upload.bytes);
        cmd->data.upload.bytes = NULL;
        free(cmd->data.upload.e2ee_envelope);
        cmd->data.upload.e2ee_envelope = NULL;
        cmd->data.upload.e2ee_envelope_len = 0;
    } else if (cmd->type == NET_CMD_SEND_E2EE) {
        free(cmd->data.send_e2ee.ciphertext);
        cmd->data.send_e2ee.ciphertext = NULL;
        cmd->data.send_e2ee.ciphertext_len = 0;
    } else if (cmd->type == NET_CMD_SEND_SENDER_KEY) {
        free(cmd->data.send_sender_key.ciphertext);
        cmd->data.send_sender_key.ciphertext = NULL;
        cmd->data.send_sender_key.ciphertext_len = 0;
    } else if (cmd->type == NET_CMD_SCHEDULED_CREATE) {
        free(cmd->data.scheduled_create.ciphertext);
        cmd->data.scheduled_create.ciphertext = NULL;
        cmd->data.scheduled_create.ciphertext_len = 0;
    } else if (cmd->type == NET_CMD_BOOKMARK_SYNC) {
        free(cmd->data.bookmark_sync.blob);
        cmd->data.bookmark_sync.blob = NULL;
        cmd->data.bookmark_sync.blob_len = 0;
    } else {
        net_v14_command_release(cmd);
        net_v15_command_release(cmd);
        net_v19_command_release(cmd);
    }
}

void net_event_release(NetEvent *evt) {
    if (evt == NULL) {
        return;
    }
    if (evt->type == NET_EVT_MESSAGE) {
        if (evt->data.message.slab != NULL) {
            slab_ring_release(evt->data.message.slab, evt->data.message.slab_offset);
            evt->data.message.slab = NULL;
            evt->data.message.slab_offset = SLAB_RING_INVALID_OFFSET;
        } else {
            free(evt->data.message.text);
        }
        evt->data.message.text = NULL;
        evt->data.message.text_len = 0;
    } else if (evt->type == NET_EVT_WELCOME) {
        crypto_wipe(evt->data.welcome.token, sizeof(evt->data.welcome.token));
    } else if (evt->type == NET_EVT_INVITE_LINK) {
        crypto_wipe(evt->data.invite_link.code, sizeof(evt->data.invite_link.code));
        evt->data.invite_link.has_code = false;
    } else if (evt->type == NET_EVT_BLOB_FETCHED) {
        bigbuf_free(evt->data.blob.bytes);
        evt->data.blob.bytes = NULL;
        evt->data.blob.size = 0;
    } else if (evt->type == NET_EVT_CALL_RING) {
        crypto_wipe(evt->data.call_ring.relay_token, sizeof(evt->data.call_ring.relay_token));
    } else if (evt->type == NET_EVT_CALL_ANSWERED) {
        crypto_wipe(evt->data.call_answered.relay_token, sizeof(evt->data.call_answered.relay_token));
    } else if (evt->type == NET_EVT_E2EE_MESSAGE) {
        free(evt->data.e2ee_message.ciphertext);
        evt->data.e2ee_message.ciphertext = NULL;
        evt->data.e2ee_message.ciphertext_len = 0;
    } else if (evt->type == NET_EVT_SENDER_KEY) {
        free(evt->data.sender_key.ciphertext);
        evt->data.sender_key.ciphertext = NULL;
        evt->data.sender_key.ciphertext_len = 0;
    } else if (evt->type == NET_EVT_BOOKMARK_SYNC) {
        free(evt->data.bookmark_sync.blob);
        evt->data.bookmark_sync.blob = NULL;
        evt->data.bookmark_sync.blob_len = 0;
    } else {
        net_v14_event_release(evt);
        net_v15_event_release(evt);
        net_v19_event_release(evt);
    }
}

// Hands an event to the UI thread. Blocks (in short slices) while the event
// queue is full so that no message is ever dropped; gives up only on shutdown.
// While blocked we stop reading the socket, so TCP flow control slows the hub.
void net_emit(Transport *t, NetEvent *evt) {
    while (!atomic_load(&t->should_stop)) {
        ErrCode err = queue_push_wait(t->events, evt, EVENT_PUSH_WAIT_MS);
        if (err == ERR_OK) {
            if (t->wake_fn != NULL) {
                t->wake_fn(t->wake_userdata);
            }
            return;
        }
    }
    net_event_release(evt);
}

static void net_emit_send_failed(Transport *t, NetCommandType command, uint64_t client_nonce,
                                 ErrCode reason) {
    NetEvent evt = {0};
    evt.type = NET_EVT_SEND_FAILED;
    evt.data.send_failed.command = command;
    evt.data.send_failed.reason = reason;
    evt.data.send_failed.client_nonce = client_nonce;
    net_emit(t, &evt);
}

// ===========================================================================
// Connection lifecycle
// ===========================================================================

static void conn_close(Transport *t, ErrCode reason) {
    plat_socket_close(t->connect_fd);
    t->connect_fd = -1;
    if (t->link == NULL) {
        return;
    }
    link_destroy(&t->link);
    t->is_authenticated = false;
    if (t->should_reconnect) {
        t->next_connect_ms = link_now_ms() + RECONNECT_DELAY_MS;
    }
    LOG_INFO("hub link closed: %s", err_str(reason));
    NetEvent evt = {0};
    evt.type = NET_EVT_DISCONNECTED;
    evt.data.disconnected.reason = reason;
    evt.data.disconnected.will_retry = t->should_reconnect;
    net_emit(t, &evt);
}

// One non-blocking connect attempt to one resolved address.
static int net_dial_one(const struct addrinfo *ai) {
    int fd = plat_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (fd < 0) {
        return -1;
    }
    if (link_configure_socket(fd) != ERR_OK ||
        (plat_connect(fd, ai->ai_addr, (socklen_t)ai->ai_addrlen) < 0 && errno != EINPROGRESS)) {
        LOG_DEBUG("connect failed immediately (errno %d)", errno);
        plat_socket_close(fd);
        return -1;
    }
    return fd;
}

// Resolves the host (dual-stack: AF_UNSPEC, IPv6 and IPv4 literals or names)
// and starts a non-blocking connect to the first address that accepts one.
// Used for both the chat link and the data link.
int net_dial(const Transport *t) {
    char port_text[8];
    snprintf(port_text, sizeof(port_text), "%u", (unsigned)t->remote_port);
    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_ADDRCONFIG;
    struct addrinfo *addrs = NULL;
    int rc = getaddrinfo(t->remote_host, port_text, &hints, &addrs);
    if (rc != 0 || addrs == NULL) {
        // AI_ADDRCONFIG hides ::1 on hosts without a global IPv6 address.
        hints.ai_flags = 0;
        rc = getaddrinfo(t->remote_host, port_text, &hints, &addrs);
    }
    if (rc != 0 || addrs == NULL) {
        LOG_WARN("could not resolve host '%s'", t->remote_host);
        return -1;
    }
    int fd = -1;
    for (const struct addrinfo *ai = addrs; ai != NULL && fd < 0; ai = ai->ai_next) {
        fd = net_dial_one(ai);
    }
    freeaddrinfo(addrs);
    return fd;
}

ErrCode net_link_open(Transport *t, int fd, Link **out_link) {
    Link *link = NULL;
    ErrCode err = link_create(fd, CRYPTO_ROLE_CLIENT, PROTO_DIR_TO_CLIENT, NULL, TX_BUFFER_BYTES,
                              link_now_ms(), &link);
    if (err != ERR_OK) {
        plat_socket_close(fd);
        return err;
    }
    if (t->tls_ctx != NULL) {
        TlsConn *tls = NULL;
        err = tls_conn_create(t->tls_ctx, fd, false, t->remote_host, &tls);
        if (err == ERR_OK) {
            err = link_attach_tls(link, &tls);
        }
        tls_conn_destroy(&tls);  // NULL after a successful attach.
    }
    if (err != ERR_OK) {
        link_destroy(&link);  // Closes fd.
        return err;
    }
    *out_link = link;
    return ERR_OK;
}

static void conn_start_connect(Transport *t) {
    t->next_connect_ms = link_now_ms() + RECONNECT_DELAY_MS;
    t->connect_fd = net_dial(t);
}

static void conn_finish_connect(Transport *t) {
    int fd = t->connect_fd;
    int so_error = 0;
    if (!plat_getsockopt_int(fd, SOL_SOCKET, SO_ERROR, &so_error) || so_error != 0) {
        LOG_DEBUG("connect attempt failed (errno %d); will retry", so_error);
        conn_close(t, ERR_NET);
        return;
    }
    t->connect_fd = -1;  // net_link_open owns (or closes) it from here.
    ErrCode err = net_link_open(t, fd, &t->link);
    if (err != ERR_OK) {
        LOG_ERROR("could not start link: %s", err_str(err));
        t->next_connect_ms = link_now_ms() + RECONNECT_DELAY_MS;
        return;
    }
    LOG_INFO("TCP connected to %s port %u%s", t->remote_host, (unsigned)t->remote_port,
             (t->tls_ctx != NULL) ? " (TLS 1.3)" : "");
}

// ===========================================================================
// Inbound packets -> events
// ===========================================================================

static ProtoAuthMethod net_proto_method(NetAuthMethod method) {
    switch (method) {
    case NET_AUTH_TOKEN:    return PROTO_AUTH_TOKEN;
    case NET_AUTH_LOGIN:    return PROTO_AUTH_LOGIN;
    case NET_AUTH_REGISTER: return PROTO_AUTH_REGISTER;
    case NET_AUTH_RESET:    return PROTO_AUTH_RESET;
    case NET_AUTH_SSO:      return PROTO_AUTH_SSO;
    }
    return PROTO_AUTH_TOKEN;
}

ErrCode net_send_auth(Transport *t, Link *link, ProtoAuthPurpose purpose) {
    const NetCredentials *c = &t->creds;
    if (purpose == PROTO_AUTH_DATA && c->method != NET_AUTH_TOKEN) {
        return ERR_AUTH_FAILED;  // Data links never carry the password.
    }
    Packet auth = {0};
    auth.type = PACKET_AUTH;
    auth.data.auth.name = str_from_cstr(c->user_name);
    auth.data.auth.purpose = purpose;
    auth.data.auth.method = net_proto_method(c->method);
    memcpy(auth.data.auth.token, c->token, sizeof(c->token));
    auth.data.auth.password = str_make(c->password, c->password_len);
    auth.data.auth.has_legacy_token = c->has_legacy_token;
    memcpy(auth.data.auth.legacy_token, c->legacy_token, sizeof(c->legacy_token));
    memcpy(auth.data.auth.reset_code, c->reset_code, sizeof(c->reset_code));
    auth.data.auth.has_invite = c->method == NET_AUTH_REGISTER && c->has_invite;
    memcpy(auth.data.auth.invite_code, c->invite_code, sizeof(c->invite_code));
    if (c->method == NET_AUTH_SSO) {
        auth.data.auth.sso_nonce = str_from_cstr(c->sso_nonce);
        auth.data.auth.id_token = bytes_make((const uint8_t *)c->id_token, c->id_token_len);
    }
    ErrCode err = link_send_packet(link, &auth);
    crypto_wipe(&auth, sizeof(auth));
    if (err != ERR_OK) {
        LOG_ERROR("could not queue AUTH: %s", err_str(err));
    }
    return err;
}

// Trust on first use: the first hub identity is accepted and pinned; any
// later handshake must present the same key, or nothing secret is sent.
ErrCode net_check_identity(Transport *t, const LinkPeer *peer, bool *out_is_new) {
    *out_is_new = false;
    if (!peer->has_identity) {
        return ERR_CRYPTO;  // The link layer requires one; defensive.
    }
    NetCredentials *c = &t->creds;
    if (!c->has_pinned_identity) {
        memcpy(c->pinned_identity, peer->identity, sizeof(c->pinned_identity));
        c->has_pinned_identity = true;
        *out_is_new = true;
        return ERR_OK;
    }
    if (!crypto_bytes_equal(c->pinned_identity, peer->identity, sizeof(c->pinned_identity))) {
        LOG_WARN("hub identity key changed: refusing to sign in");
        t->should_reconnect = false;
        return ERR_IDENTITY_CHANGED;
    }
    return ERR_OK;
}

static ErrCode on_secured(void *ctx, const LinkPeer *peer) {
    Transport *t = ctx;
    bool is_new = false;
    ErrCode err = net_check_identity(t, peer, &is_new);
    if (err != ERR_OK) {
        return err;
    }
    NetEvent evt = {0};
    evt.type = NET_EVT_SECURED;
    memcpy(evt.data.secured.safety_code, peer->safety_code, CRYPTO_SAFETY_CODE_CHARS);
    memcpy(evt.data.secured.identity, peer->identity, sizeof(evt.data.secured.identity));
    auth_identity_fingerprint(peer->identity, evt.data.secured.fingerprint);
    evt.data.secured.is_new_identity = is_new;
    net_emit(t, &evt);
    return net_send_auth(t, t->link, PROTO_AUTH_CHAT);
}

// The password has done its job (or failed): never keep it around.
static void net_forget_password(Transport *t) {
    crypto_wipe(t->creds.password, sizeof(t->creds.password));
    t->creds.password_len = 0;
    crypto_wipe(t->creds.legacy_token, sizeof(t->creds.legacy_token));
    t->creds.has_legacy_token = false;
    crypto_wipe(t->creds.reset_code, sizeof(t->creds.reset_code));
    crypto_wipe(t->creds.invite_code, sizeof(t->creds.invite_code));
    t->creds.has_invite = false;
    crypto_wipe(t->creds.id_token, sizeof(t->creds.id_token));
    t->creds.id_token_len = 0;
    crypto_wipe(t->creds.sso_nonce, sizeof(t->creds.sso_nonce));
}

static void on_welcome(Transport *t, const Packet *p, NetEvent *evt) {
    t->is_authenticated = true;
    evt->type = NET_EVT_WELCOME;
    evt->data.welcome.user_id = p->data.welcome.user_id;
    evt->data.welcome.has_new_token = p->data.welcome.has_token;
    if (p->data.welcome.has_token) {
        // Keep it for reconnects, and hand a copy to the app to persist.
        memcpy(t->creds.token, p->data.welcome.token, sizeof(t->creds.token));
        t->creds.method = NET_AUTH_TOKEN;
        memcpy(evt->data.welcome.token, p->data.welcome.token, sizeof(t->creds.token));
    }
    evt->data.welcome.account_flags = p->data.welcome.account_flags;
    net_forget_password(t);
}

static void on_profile(const Packet *p, NetEvent *evt) {
    evt->type = NET_EVT_PROFILE;
    evt->data.profile.user_id = p->data.profile.user_id;
    evt->data.profile.revision = p->data.profile.revision;
    net_copy_field(evt->data.profile.display_name, p->data.profile.display_name);
    net_copy_field(evt->data.profile.status, p->data.profile.status);
    net_copy_field(evt->data.profile.bio, p->data.profile.bio);
    evt->data.profile.avatar = p->data.profile.avatar;
    profile_extras_to_text(&p->data.profile.extras, &evt->data.profile.extras);
}

// Copies a validated name slice (len <= PROTO_MAX_NAME_BYTES) into a buffer.
static void net_copy_name(char out[PROTO_MAX_NAME_BYTES + 1], StrSlice name) {
    memcpy(out, name.ptr, name.len);
    out[name.len] = '\0';
}

static ErrCode on_message(Transport *t, const Packet *p, NetEvent *evt) {
    char *copy = NULL;
    uint32_t slab_offset = SLAB_RING_INVALID_OFFSET;
    SlabRing *slab = NULL;
    if (t->event_slab != NULL &&
        slab_ring_alloc_str(t->event_slab, p->data.message.text, &copy, &slab_offset) == ERR_OK) {
        slab = t->event_slab;
    } else {
        copy = net_copy_text(p->data.message.text);
        if (copy == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
    }
    evt->type = NET_EVT_MESSAGE;
    evt->data.message.message_id = p->data.message.message_id;
    evt->data.message.channel_id = p->data.message.channel_id;
    evt->data.message.author_id = p->data.message.author_id;
    evt->data.message.sent_at_ms = p->data.message.sent_at_ms;
    evt->data.message.text = copy;
    evt->data.message.text_len = p->data.message.text.len;
    evt->data.message.slab = slab;
    evt->data.message.slab_offset = slab_offset;
    evt->data.message.has_attachment = p->data.message.has_attachment;
    if (p->data.message.has_attachment) {
        evt->data.message.attachment = p->data.message.attachment;
    }
    return ERR_OK;
}

// Returns non-OK to drop the link (auth refusals end the session).
static ErrCode on_server_error(Transport *t, const Packet *p, NetEvent *evt) {
    ErrCode code = proto_error_to_err(p->data.error.code);
    evt->type = NET_EVT_SERVER_ERROR;
    evt->data.server_error.code = code;
    evt->data.server_error.channel_id = p->data.error.channel_id;
    if (!t->is_authenticated) {
        // Retrying with the same credentials can only fail again.
        t->should_reconnect = false;
        net_forget_password(t);
        return code;
    }
    return ERR_OK;
}

static void on_emoji_packet(const Packet *p, NetEvent *evt) {
    if (p->type == PACKET_EMOTE) {
        evt->type = NET_EVT_EMOTE;
        evt->data.emote.emote_id = p->data.emote.emote_id;
        evt->data.emote.creator_id = p->data.emote.creator_id;
        net_copy_name(evt->data.emote.name, p->data.emote.name);
        memcpy(evt->data.emote.sha256, p->data.emote.sha256, ATTACH_SHA256_BYTES);
        evt->data.emote.size = p->data.emote.size;
        evt->data.emote.is_deleted = p->data.emote.is_deleted;
        return;
    }
    evt->type = NET_EVT_REACTION;
    evt->data.reaction.channel_id = p->data.reaction.channel_id;
    evt->data.reaction.message_id = p->data.reaction.message_id;
    evt->data.reaction.user_id = p->data.reaction.user_id;
    evt->data.reaction.seq = p->data.reaction.seq;
    net_copy_name(evt->data.reaction.name, p->data.reaction.name);
    evt->data.reaction.is_active = p->data.reaction.is_active;
}

static void on_call_packet(const Packet *p, NetEvent *evt) {
    switch (p->type) {
    case PACKET_CALL_RING:
        evt->type = NET_EVT_CALL_RING;
        evt->data.call_ring.call_id = p->data.call_ring.call_id;
        evt->data.call_ring.channel_id = p->data.call_ring.channel_id;
        evt->data.call_ring.caller_id = p->data.call_ring.caller_id;
        evt->data.call_ring.want_video = p->data.call_ring.want_video;
        evt->data.call_ring.relay_only = p->data.call_ring.relay_only;
        memcpy(evt->data.call_ring.media_pubkey, p->data.call_ring.media_pubkey, PROTO_KEY_BYTES);
        evt->data.call_ring.peer_ip_be = p->data.call_ring.peer_ip_be;
        evt->data.call_ring.peer_udp_port = p->data.call_ring.peer_udp_port;
        evt->data.call_ring.relay_udp_port = p->data.call_ring.relay_udp_port;
        memcpy(evt->data.call_ring.relay_token, p->data.call_ring.relay_token, PROTO_RELAY_TOKEN_BYTES);
        break;
    case PACKET_CALL_ANSWERED:
        evt->type = NET_EVT_CALL_ANSWERED;
        evt->data.call_answered.call_id = p->data.call_answered.call_id;
        evt->data.call_answered.callee_id = p->data.call_answered.callee_id;
        evt->data.call_answered.want_video = p->data.call_answered.want_video;
        evt->data.call_answered.relay_only = p->data.call_answered.relay_only;
        memcpy(evt->data.call_answered.media_pubkey, p->data.call_answered.media_pubkey, PROTO_KEY_BYTES);
        evt->data.call_answered.peer_ip_be = p->data.call_answered.peer_ip_be;
        evt->data.call_answered.peer_udp_port = p->data.call_answered.peer_udp_port;
        evt->data.call_answered.relay_udp_port = p->data.call_answered.relay_udp_port;
        memcpy(evt->data.call_answered.relay_token, p->data.call_answered.relay_token, PROTO_RELAY_TOKEN_BYTES);
        break;
    case PACKET_CALL_ENDED:
        evt->type = NET_EVT_CALL_ENDED;
        evt->data.call_ended.call_id = p->data.call_ended.call_id;
        evt->data.call_ended.by_user_id = p->data.call_ended.by_user_id;
        evt->data.call_ended.reason = p->data.call_ended.reason;
        break;
    case PACKET_CALL_STATE:
        evt->type = NET_EVT_CALL_STATE;
        evt->data.call_state.call_id = p->data.call_state.call_id;
        evt->data.call_state.user_id = p->data.call_state.user_id;
        evt->data.call_state.is_muted = p->data.call_state.is_muted;
        evt->data.call_state.has_video = p->data.call_state.has_video;
        evt->data.call_state.is_speaking = p->data.call_state.is_speaking;
        break;
    default:
        break;
    }
}

static void net_copy_bounded(char *out, size_t cap, StrSlice text) {
    size_t len = (text.len < cap) ? text.len : cap - 1u;
    memcpy(out, text.ptr, len);
    out[len] = '\0';
}

// Part 13 (v12): workspace metadata and invite links.
static void on_workspace_packet(const Transport *t, const Packet *p, NetEvent *evt) {
    if (p->type == PACKET_WORKSPACE_INFO) {
        evt->type = NET_EVT_WORKSPACE_INFO;
        net_copy_bounded(evt->data.workspace_info.name, sizeof(evt->data.workspace_info.name),
                         p->data.workspace_info.name);
        net_copy_bounded(evt->data.workspace_info.server_version, sizeof(evt->data.workspace_info.server_version),
                         p->data.workspace_info.server_version);
        evt->data.workspace_info.has_icon = p->data.workspace_info.has_icon;
        memcpy(evt->data.workspace_info.icon_sha256, p->data.workspace_info.icon_sha256, PROTO_SHA256_BYTES);
        evt->data.workspace_info.icon_size = p->data.workspace_info.icon_size;
        evt->data.workspace_info.registration = p->data.workspace_info.registration;
        evt->data.workspace_info.features = p->data.workspace_info.features;
        evt->data.workspace_info.profile_field_count = p->data.workspace_info.profile_field_count;
        for (uint8_t i = 0; i < p->data.workspace_info.profile_field_count; i++) {
            net_copy_bounded(evt->data.workspace_info.profile_fields[i],
                             sizeof(evt->data.workspace_info.profile_fields[i]),
                             p->data.workspace_info.profile_fields[i]);
        }
        net_v19_fill_workspace(t, p, evt);
        return;
    }
    if (p->type == PACKET_INVITE_LINK_LIST_DONE) {
        evt->type = NET_EVT_INVITE_LIST_DONE;
        evt->data.invite_list_done.count = p->data.invite_link_list_done.count;
        return;
    }
    evt->type = NET_EVT_INVITE_LINK;
    evt->data.invite_link.invite_id = p->data.invite_link.invite_id;
    evt->data.invite_link.creator_id = p->data.invite_link.creator_id;
    evt->data.invite_link.created_at_ms = p->data.invite_link.created_at_ms;
    evt->data.invite_link.expires_at_ms = p->data.invite_link.expires_at_ms;
    evt->data.invite_link.max_uses = p->data.invite_link.max_uses;
    evt->data.invite_link.uses_count = p->data.invite_link.uses_count;
    evt->data.invite_link.is_revoked = p->data.invite_link.is_revoked;
    evt->data.invite_link.has_code = p->data.invite_link.has_code;
    if (p->data.invite_link.has_code) {
        memcpy(evt->data.invite_link.code, p->data.invite_link.code, PROTO_INVITE_CODE_CHARS);
        evt->data.invite_link.code[PROTO_INVITE_CODE_CHARS] = '\0';
    }
}

// Part 14A/B (v13): pins, typing, read cursors, scheduled metadata and bookmark sync.
static ErrCode on_productivity_packet(const Packet *p, NetEvent *evt) {
    if (p->type == PACKET_PIN_UPDATE) {
        evt->type = NET_EVT_PIN_UPDATE;
        evt->data.pin_update.channel_id = p->data.pin_update.channel_id;
        evt->data.pin_update.message_id = p->data.pin_update.message_id;
        evt->data.pin_update.pinned_by = p->data.pin_update.pinned_by;
        evt->data.pin_update.pinned_at_ms = p->data.pin_update.pinned_at_ms;
        evt->data.pin_update.is_pinned = p->data.pin_update.is_pinned;
    } else if (p->type == PACKET_TYPING) {
        evt->type = NET_EVT_TYPING;
        evt->data.typing.channel_id = p->data.typing.channel_id;
        evt->data.typing.user_id = p->data.typing.user_id;
    } else if (p->type == PACKET_READ_CURSOR) {
        evt->type = NET_EVT_READ_CURSOR;
        evt->data.read_cursor.channel_id = p->data.read_cursor.channel_id;
        evt->data.read_cursor.user_id = p->data.read_cursor.user_id;
        evt->data.read_cursor.last_read_message_id = p->data.read_cursor.last_read_message_id;
        evt->data.read_cursor.read_at_ms = p->data.read_cursor.read_at_ms;
    } else if (p->type == PACKET_SCHEDULED_ITEM) {
        evt->type = NET_EVT_SCHEDULED_ITEM;
        evt->data.scheduled_item.scheduled_id = p->data.scheduled_item.scheduled_id;
        evt->data.scheduled_item.channel_id = p->data.scheduled_item.channel_id;
        evt->data.scheduled_item.deliver_at_ms = p->data.scheduled_item.deliver_at_ms;
        evt->data.scheduled_item.created_at_ms = p->data.scheduled_item.created_at_ms;
        evt->data.scheduled_item.status = p->data.scheduled_item.status;
    } else if (p->type == PACKET_SCHEDULED_LIST_DONE) {
        evt->type = NET_EVT_SCHEDULED_LIST_DONE;
        evt->data.scheduled_list_done.count = p->data.scheduled_list_done.count;
    } else if (p->type == PACKET_BOOKMARK_SYNC) {
        uint8_t *copy = malloc(p->data.bookmark_sync.blob.len);
        if (copy == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        memcpy(copy, p->data.bookmark_sync.blob.ptr, p->data.bookmark_sync.blob.len);
        evt->type = NET_EVT_BOOKMARK_SYNC;
        evt->data.bookmark_sync.version = p->data.bookmark_sync.version;
        evt->data.bookmark_sync.updated_at_ms = p->data.bookmark_sync.updated_at_ms;
        evt->data.bookmark_sync.blob = copy;
        evt->data.bookmark_sync.blob_len = p->data.bookmark_sync.blob.len;
    }
    return ERR_OK;
}

static ErrCode on_packet(void *ctx, const Packet *p) {
    Transport *t = ctx;
    NetEvent evt = {0};
    ErrCode result = ERR_OK;
    switch (p->type) {
    case PACKET_WELCOME:
        on_welcome(t, p, &evt);
        break;
    case PACKET_USER:
        evt.type = NET_EVT_USER;
        evt.data.user.user_id = p->data.user.user_id;
        evt.data.user.presence = p->data.user.presence;
        evt.data.user.is_online = p->data.user.presence != PROTO_PRESENCE_OFFLINE;
        evt.data.user.is_deactivated = p->data.user.is_deactivated;
        evt.data.user.is_guest = p->data.user.is_guest;
        evt.data.user.is_remote = p->data.user.is_remote;
        evt.data.user.global_id = p->data.user.global_id;
        net_copy_name(evt.data.user.name, p->data.user.name);
        evt.data.user.role = p->data.user.role;
        break;
    case PACKET_CHANNEL:
        evt.type = NET_EVT_CHANNEL;
        evt.data.channel.channel_id = p->data.channel.channel_id;
        evt.data.channel.is_dm = p->data.channel.kind == PROTO_CHANNEL_DM;
        if (evt.data.channel.is_dm) {
            evt.data.channel.dm_user_ids[0] = p->data.channel.dm_user_ids[0];
            evt.data.channel.dm_user_ids[1] = p->data.channel.dm_user_ids[1];
        } else if (p->data.channel.kind == PROTO_CHANNEL_NAMED) {
            net_copy_name(evt.data.channel.name, p->data.channel.name);
        }
        if (net_v15_on_channel(p, &evt) != ERR_OK) {
            net_event_release(&evt);
            return ERR_OUT_OF_MEMORY;
        }
        net_v19_fill_channel(p, &evt);
        break;
    case PACKET_MEMBER:
        evt.type = NET_EVT_MEMBER;
        evt.data.member.channel_id = p->data.member.channel_id;
        evt.data.member.user_id = p->data.member.user_id;
        break;
    case PACKET_MESSAGE: {
        ErrCode err = on_message(t, p, &evt);
        if (err != ERR_OK) {
            return err;
        }
        break;
    }
    case PACKET_MESSAGE_ACK:
        evt.type = NET_EVT_MESSAGE_ACK;
        evt.data.message_ack.channel_id = p->data.message_ack.channel_id;
        evt.data.message_ack.client_nonce = p->data.message_ack.client_nonce;
        evt.data.message_ack.message_id = p->data.message_ack.message_id;
        evt.data.message_ack.sent_at_ms = p->data.message_ack.sent_at_ms;
        break;
    case PACKET_IDENTITY_KEY:
        evt.type = NET_EVT_IDENTITY_KEY;
        evt.data.identity_key.user_id = p->data.identity_key.user_id;
        memcpy(evt.data.identity_key.ed25519_pk, p->data.identity_key.ed25519_pk, PROTO_IDENTITY_BYTES);
        memcpy(evt.data.identity_key.x25519_pk, p->data.identity_key.x25519_pk, PROTO_KEY_BYTES);
        memcpy(evt.data.identity_key.signature, p->data.identity_key.signature, PROTO_SIGNATURE_BYTES);
        break;
    case PACKET_E2EE_MESSAGE: {
        uint8_t *copy = malloc(p->data.e2ee_message.ciphertext.len);
        if (copy == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        memcpy(copy, p->data.e2ee_message.ciphertext.ptr, p->data.e2ee_message.ciphertext.len);
        evt.type = NET_EVT_E2EE_MESSAGE;
        evt.data.e2ee_message.message_id = p->data.e2ee_message.message_id;
        evt.data.e2ee_message.channel_id = p->data.e2ee_message.channel_id;
        evt.data.e2ee_message.author_id = p->data.e2ee_message.author_id;
        evt.data.e2ee_message.sent_at_ms = p->data.e2ee_message.sent_at_ms;
        evt.data.e2ee_message.msg_kind = p->data.e2ee_message.msg_kind;
        evt.data.e2ee_message.parent_id = p->data.e2ee_message.parent_id;
        evt.data.e2ee_message.target_message_id = p->data.e2ee_message.target_message_id;
        evt.data.e2ee_message.broadcast_to_channel = p->data.e2ee_message.broadcast_to_channel;
        evt.data.e2ee_message.has_blob = p->data.e2ee_message.has_blob;
        if (evt.data.e2ee_message.has_blob) {
            memcpy(evt.data.e2ee_message.blob_sha256, p->data.e2ee_message.blob_sha256,
                   PROTO_SHA256_BYTES);
            evt.data.e2ee_message.blob_size = p->data.e2ee_message.blob_size;
        }
        evt.data.e2ee_message.ciphertext = copy;
        evt.data.e2ee_message.ciphertext_len = p->data.e2ee_message.ciphertext.len;
        break;
    }
    case PACKET_MEMBER_LEFT:
        evt.type = NET_EVT_MEMBER_LEFT;
        evt.data.member_left.channel_id = p->data.member_left.channel_id;
        evt.data.member_left.user_id = p->data.member_left.user_id;
        evt.data.member_left.by_user_id = p->data.member_left.by_user_id;
        break;
    case PACKET_SENDER_KEY: {
        uint8_t *copy = malloc(p->data.sender_key.ciphertext.len);
        if (copy == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        memcpy(copy, p->data.sender_key.ciphertext.ptr, p->data.sender_key.ciphertext.len);
        evt.type = NET_EVT_SENDER_KEY;
        evt.data.sender_key.channel_id = p->data.sender_key.channel_id;
        evt.data.sender_key.sender_id = p->data.sender_key.sender_id;
        evt.data.sender_key.epoch = p->data.sender_key.epoch;
        evt.data.sender_key.ciphertext = copy;
        evt.data.sender_key.ciphertext_len = p->data.sender_key.ciphertext.len;
        break;
    }
    case PACKET_SYNC_DONE:
        evt.type = NET_EVT_SYNC_DONE;
        evt.data.sync_done.channel_id = p->data.sync_done.channel_id;
        evt.data.sync_done.up_to_id = p->data.sync_done.up_to_id;
        evt.data.sync_done.up_to_reaction_seq = p->data.sync_done.up_to_reaction_seq;
        evt.data.sync_done.has_more = p->data.sync_done.has_more;
        break;
    case PACKET_ERROR:
        result = on_server_error(t, p, &evt);
        break;
    case PACKET_EMOTE:
    case PACKET_REACTION:
        on_emoji_packet(p, &evt);
        break;
    case PACKET_PROFILE:
        on_profile(p, &evt);
        break;
    case PACKET_CALL_RING:
    case PACKET_CALL_ANSWERED:
    case PACKET_CALL_ENDED:
    case PACKET_CALL_STATE:
        on_call_packet(p, &evt);
        break;
    case PACKET_WORKSPACE_INFO:
    case PACKET_INVITE_LINK:
    case PACKET_INVITE_LINK_LIST_DONE:
        on_workspace_packet(t, p, &evt);
        break;
    case PACKET_PIN_UPDATE:
    case PACKET_TYPING:
    case PACKET_READ_CURSOR:
    case PACKET_SCHEDULED_ITEM:
    case PACKET_SCHEDULED_LIST_DONE:
    case PACKET_BOOKMARK_SYNC: {
        ErrCode err = on_productivity_packet(p, &evt);
        if (err != ERR_OK) {
            return err;
        }
        break;
    }
    case PACKET_USER_GROUP:
    case PACKET_CHANGE_PASSWORD:
    case PACKET_DELETE_ACCOUNT:
    case PACKET_TOTP:
    case PACKET_TOTP_VERIFY:
    case PACKET_KEY_BACKUP:
    case PACKET_DEVICE_LINK: {
        ErrCode err = net_v14_on_packet(t, p, &evt);
        if (err != ERR_OK) {
            net_event_release(&evt);
            return err;
        }
        break;
    }
    case PACKET_CHANNEL_DIRECTORY:
    case PACKET_CHANNEL_LIST_DONE:
    case PACKET_CHANNEL_REMOVED:
    case PACKET_DOC_SYNC_DONE:
    case PACKET_SIDEBAR_SYNC:
    case PACKET_DOC_OP: {
        ErrCode err = net_v15_on_packet(p, &evt);
        if (err != ERR_OK) {
            net_event_release(&evt);
            return err;
        }
        break;
    }
    case PACKET_BACKFILL_DONE:
        evt.type = NET_EVT_BACKFILL_DONE;
        evt.data.backfill_done.next_channel_id = p->data.backfill_done.next_channel_id;
        evt.data.backfill_done.next_after_id = p->data.backfill_done.next_after_id;
        evt.data.backfill_done.has_more = p->data.backfill_done.has_more;
        evt.data.backfill_done.channels_done = p->data.backfill_done.channels_done;
        evt.data.backfill_done.total_channels = p->data.backfill_done.total_channels;
        break;
    case PACKET_HUDDLE_PARTICIPANTS:
        evt.type = NET_EVT_HUDDLE_PARTICIPANTS;
        evt.data.huddle_participants.huddle_id = p->data.huddle_participants.huddle_id;
        evt.data.huddle_participants.channel_id = p->data.huddle_participants.channel_id;
        evt.data.huddle_participants.thread_id = p->data.huddle_participants.thread_id;
        evt.data.huddle_participants.relay_udp_port = p->data.huddle_participants.relay_udp_port;
        memcpy(evt.data.huddle_participants.relay_token, p->data.huddle_participants.relay_token,
               PROTO_RELAY_TOKEN_BYTES);
        evt.data.huddle_participants.count = p->data.huddle_participants.count;
        if (p->data.huddle_participants.count > 0) {
            memcpy(evt.data.huddle_participants.members, p->data.huddle_participants.members,
                   sizeof(ProtoHuddleMember) * p->data.huddle_participants.count);
        }
        break;
    case PACKET_HUDDLE_STATE:
        evt.type = NET_EVT_HUDDLE_STATE;
        evt.data.huddle_state.huddle_id = p->data.huddle_state.huddle_id;
        evt.data.huddle_state.user_id = p->data.huddle_state.user_id;
        evt.data.huddle_state.thread_id = p->data.huddle_state.thread_id;
        evt.data.huddle_state.state_flags = p->data.huddle_state.state_flags;
        break;
    case PACKET_HUDDLE_KEY:
        evt.type = NET_EVT_HUDDLE_KEY;
        evt.data.huddle_key.huddle_id = p->data.huddle_key.huddle_id;
        evt.data.huddle_key.sender_id = p->data.huddle_key.peer_user_id;
        evt.data.huddle_key.epoch = p->data.huddle_key.epoch;
        memcpy(evt.data.huddle_key.sealed_key, p->data.huddle_key.sealed_key,
               PROTO_HUDDLE_SEALED_KEY_BYTES);
        break;
    case PACKET_ADMIN_RESULT:
    case PACKET_ADMIN_USER:
    case PACKET_ADMIN_AUDIT:
    case PACKET_ADMIN_REPORT:
    case PACKET_ADMIN_STATS:
    case PACKET_ADMIN_LIST_DONE:
    case PACKET_MODERATION: {
        ErrCode err = net_v19_on_packet(p, &evt);
        if (err != ERR_OK) {
            net_event_release(&evt);
            return err;
        }
        break;
    }
    case PACKET_ADMIN:
    case PACKET_REPORT_MESSAGE:
    case PACKET_BACKFILL_ALL:
    case PACKET_HUDDLE_START:
    case PACKET_HUDDLE_JOIN:
    case PACKET_HUDDLE_LEAVE:
    case PACKET_FED:  // Hub-to-hub only: a hub never sends it to a client.
    case PACKET_CHANNEL_LIST_PUBLIC:
    case PACKET_CHANNEL_JOIN:
    case PACKET_CHANNEL_UPDATE:
    case PACKET_OPEN_GROUP_DM:
    case PACKET_CONVERT_GROUP_DM:
    case PACKET_GUEST_INVITE_CREATE:
    case PACKET_DOC_SYNC:
        return ERR_MALFORMED_PACKET;  // Unreachable: the decoder checks direction.
    case PACKET_SET_PRESENCE:
    case PACKET_USER_GROUP_SET:
    case PACKET_PIN_SET:
    case PACKET_SCHEDULED_CREATE:
    case PACKET_SCHEDULED_CANCEL:
    case PACKET_SCHEDULED_LIST:
    case PACKET_INVITE_LINK_CREATE:
    case PACKET_INVITE_LINK_REVOKE:
    case PACKET_INVITE_LINK_LIST:
    case PACKET_SET_PROFILE:
    case PACKET_SET_AVATAR:
    case PACKET_SIGN_OUT:
    case PACKET_OPEN_DM:
    case PACKET_CALL_START:
    case PACKET_CALL_ACCEPT:
    case PACKET_CALL_HANGUP:
    case PACKET_CALL_MEDIA_STATE:
    case PACKET_PUBLISH_IDENTITY:
    case PACKET_SEND_E2EE:
    case PACKET_LEAVE_CHANNEL:
    case PACKET_KICK:
    case PACKET_SEND_SENDER_KEY:
    case PACKET_REACT:
    case PACKET_EMOTE_ADD:
    case PACKET_AUTH:
    case PACKET_CREATE_CHANNEL:
    case PACKET_INVITE:
    case PACKET_SEND_TEXT:
    case PACKET_SYNC:
    case PACKET_SEND_ATTACHMENT:
    case PACKET_BLOB_PUT:
    case PACKET_BLOB_CHUNK:
    case PACKET_BLOB_GET:
        return ERR_MALFORMED_PACKET;  // Unreachable: the decoder checks direction.
    case PACKET_BLOB_PUT_READY:
    case PACKET_BLOB_PUT_DONE:
    case PACKET_BLOB_DATA:
    case PACKET_BLOB_ERROR:
        return ERR_MALFORMED_PACKET;  // Blob traffic belongs on the data link only.
    }
    // Only ERROR, WORKSPACE_INFO (public metadata the hub sends as soon as
    // the link is secured) and the v14 2FA challenge may arrive before WELCOME.
    bool is_pre_auth_ok =
        p->type == PACKET_ERROR || p->type == PACKET_WORKSPACE_INFO || p->type == PACKET_TOTP_VERIFY;
    if (!t->is_authenticated && !is_pre_auth_ok) {
        net_event_release(&evt);
        return ERR_MALFORMED_PACKET;
    }
    net_emit(t, &evt);
    return result;
}

// ===========================================================================
// Commands from the UI thread
// ===========================================================================

static Packet command_to_packet(const NetCommand *cmd) {
    Packet p = {0};
    switch (cmd->type) {
    case NET_CMD_SEND_TEXT:
        p.type = PACKET_SEND_TEXT;
        p.data.send_text.channel_id = cmd->data.send_text.channel_id;
        p.data.send_text.client_nonce = cmd->data.send_text.client_nonce;
        p.data.send_text.text = str_make(cmd->data.send_text.text, cmd->data.send_text.text_len);
        break;
    case NET_CMD_CREATE_CHANNEL:
        p.type = PACKET_CREATE_CHANNEL;
        p.data.create_channel.name = str_from_cstr(cmd->data.create_channel.name);
        p.data.create_channel.visibility = cmd->data.create_channel.visibility;
        break;
    case NET_CMD_INVITE:
        p.type = PACKET_INVITE;
        p.data.invite.channel_id = cmd->data.invite.channel_id;
        p.data.invite.user_name = str_from_cstr(cmd->data.invite.user_name);
        break;
    case NET_CMD_SYNC:
        p.type = PACKET_SYNC;
        p.data.sync.channel_id = cmd->data.sync.channel_id;
        p.data.sync.after_id = cmd->data.sync.after_id;
        p.data.sync.after_reaction_seq = cmd->data.sync.after_reaction_seq;
        break;
    case NET_CMD_REACT:
        p.type = PACKET_REACT;
        p.data.react.channel_id = cmd->data.react.channel_id;
        p.data.react.message_id = cmd->data.react.message_id;
        p.data.react.name = str_from_cstr(cmd->data.react.name);
        p.data.react.is_add = cmd->data.react.is_add;
        break;
    case NET_CMD_SET_PROFILE:
        p.type = PACKET_SET_PROFILE;
        p.data.set_profile.display_name = str_from_cstr(cmd->data.set_profile.display_name);
        p.data.set_profile.status = str_from_cstr(cmd->data.set_profile.status);
        p.data.set_profile.bio = str_from_cstr(cmd->data.set_profile.bio);
        p.data.set_profile.extras = profile_extras_view(&cmd->data.set_profile.extras);
        break;
    case NET_CMD_CLEAR_AVATAR:
        p.type = PACKET_SET_AVATAR;
        p.data.set_avatar.has_avatar = false;
        break;
    case NET_CMD_SIGN_OUT:
        p.type = PACKET_SIGN_OUT;
        break;
    case NET_CMD_OPEN_DM:
        p.type = PACKET_OPEN_DM;
        p.data.open_dm.user_id = cmd->data.open_dm.user_id;
        break;
    case NET_CMD_CALL_START:
        p.type = PACKET_CALL_START;
        p.data.call_start.channel_id = cmd->data.call_start.channel_id;
        p.data.call_start.want_video = cmd->data.call_start.want_video;
        p.data.call_start.relay_only = cmd->data.call_start.relay_only;
        memcpy(p.data.call_start.media_pubkey, cmd->data.call_start.media_pubkey, PROTO_KEY_BYTES);
        p.data.call_start.local_ip_be = cmd->data.call_start.local_ip_be;
        p.data.call_start.udp_port = cmd->data.call_start.udp_port;
        break;
    case NET_CMD_CALL_ACCEPT:
        p.type = PACKET_CALL_ACCEPT;
        p.data.call_accept.call_id = cmd->data.call_accept.call_id;
        p.data.call_accept.want_video = cmd->data.call_accept.want_video;
        p.data.call_accept.relay_only = cmd->data.call_accept.relay_only;
        memcpy(p.data.call_accept.media_pubkey, cmd->data.call_accept.media_pubkey, PROTO_KEY_BYTES);
        p.data.call_accept.local_ip_be = cmd->data.call_accept.local_ip_be;
        p.data.call_accept.udp_port = cmd->data.call_accept.udp_port;
        break;
    case NET_CMD_CALL_HANGUP:
        p.type = PACKET_CALL_HANGUP;
        p.data.call_hangup.call_id = cmd->data.call_hangup.call_id;
        p.data.call_hangup.reason = cmd->data.call_hangup.reason;
        break;
    case NET_CMD_CALL_MEDIA_STATE:
        p.type = PACKET_CALL_MEDIA_STATE;
        p.data.call_media_state.call_id = cmd->data.call_media_state.call_id;
        p.data.call_media_state.is_muted = cmd->data.call_media_state.is_muted;
        p.data.call_media_state.has_video = cmd->data.call_media_state.has_video;
        p.data.call_media_state.is_speaking = cmd->data.call_media_state.is_speaking;
        break;
    case NET_CMD_PUBLISH_IDENTITY:
        p.type = PACKET_PUBLISH_IDENTITY;
        memcpy(p.data.publish_identity.ed25519_pk, cmd->data.publish_identity.ed25519_pk,
               PROTO_IDENTITY_BYTES);
        memcpy(p.data.publish_identity.x25519_pk, cmd->data.publish_identity.x25519_pk,
               PROTO_KEY_BYTES);
        memcpy(p.data.publish_identity.signature, cmd->data.publish_identity.signature,
               PROTO_SIGNATURE_BYTES);
        break;
    case NET_CMD_SEND_E2EE:
        p.type = PACKET_SEND_E2EE;
        p.data.send_e2ee.channel_id = cmd->data.send_e2ee.channel_id;
        p.data.send_e2ee.client_nonce = cmd->data.send_e2ee.client_nonce;
        p.data.send_e2ee.msg_kind = cmd->data.send_e2ee.msg_kind;
        p.data.send_e2ee.parent_id = cmd->data.send_e2ee.parent_id;
        p.data.send_e2ee.target_message_id = cmd->data.send_e2ee.target_message_id;
        p.data.send_e2ee.broadcast_to_channel = cmd->data.send_e2ee.broadcast_to_channel;
        p.data.send_e2ee.has_blob = cmd->data.send_e2ee.has_blob;
        if (p.data.send_e2ee.has_blob) {
            memcpy(p.data.send_e2ee.blob_sha256, cmd->data.send_e2ee.blob_sha256,
                   PROTO_SHA256_BYTES);
            p.data.send_e2ee.blob_size = cmd->data.send_e2ee.blob_size;
        }
        p.data.send_e2ee.ciphertext =
            bytes_make(cmd->data.send_e2ee.ciphertext, cmd->data.send_e2ee.ciphertext_len);
        break;
    case NET_CMD_LEAVE_CHANNEL:
        p.type = PACKET_LEAVE_CHANNEL;
        p.data.leave_channel.channel_id = cmd->data.leave_channel.channel_id;
        break;
    case NET_CMD_KICK:
        p.type = PACKET_KICK;
        p.data.kick.channel_id = cmd->data.kick.channel_id;
        p.data.kick.user_id = cmd->data.kick.user_id;
        break;
    case NET_CMD_SEND_SENDER_KEY:
        p.type = PACKET_SEND_SENDER_KEY;
        p.data.send_sender_key.channel_id = cmd->data.send_sender_key.channel_id;
        p.data.send_sender_key.recipient_id = cmd->data.send_sender_key.recipient_id;
        p.data.send_sender_key.epoch = cmd->data.send_sender_key.epoch;
        p.data.send_sender_key.ciphertext =
            bytes_make(cmd->data.send_sender_key.ciphertext, cmd->data.send_sender_key.ciphertext_len);
        break;
    case NET_CMD_INVITE_LINK_CREATE:
        p.type = PACKET_INVITE_LINK_CREATE;
        p.data.invite_link_create.expires_in_ms = cmd->data.invite_link_create.expires_in_ms;
        p.data.invite_link_create.max_uses = cmd->data.invite_link_create.max_uses;
        break;
    case NET_CMD_INVITE_LINK_REVOKE:
        p.type = PACKET_INVITE_LINK_REVOKE;
        p.data.invite_link_revoke.invite_id = cmd->data.invite_link_revoke.invite_id;
        break;
    case NET_CMD_INVITE_LINK_LIST:
        p.type = PACKET_INVITE_LINK_LIST;
        break;
    case NET_CMD_PIN_SET:
        p.type = PACKET_PIN_SET;
        p.data.pin_set.channel_id = cmd->data.pin_set.channel_id;
        p.data.pin_set.message_id = cmd->data.pin_set.message_id;
        p.data.pin_set.is_pinned = cmd->data.pin_set.is_pinned;
        break;
    case NET_CMD_TYPING:
        p.type = PACKET_TYPING;
        p.data.typing.channel_id = cmd->data.typing.channel_id;
        break;
    case NET_CMD_READ_CURSOR:
        p.type = PACKET_READ_CURSOR;
        p.data.read_cursor.channel_id = cmd->data.read_cursor.channel_id;
        p.data.read_cursor.last_read_message_id = cmd->data.read_cursor.last_read_message_id;
        p.data.read_cursor.share_receipt = cmd->data.read_cursor.share_receipt;
        break;
    case NET_CMD_SCHEDULED_CREATE:
        p.type = PACKET_SCHEDULED_CREATE;
        p.data.scheduled_create.channel_id = cmd->data.scheduled_create.channel_id;
        p.data.scheduled_create.deliver_at_ms = cmd->data.scheduled_create.deliver_at_ms;
        p.data.scheduled_create.parent_id = cmd->data.scheduled_create.parent_id;
        p.data.scheduled_create.broadcast_to_channel = cmd->data.scheduled_create.broadcast_to_channel;
        p.data.scheduled_create.has_blob = cmd->data.scheduled_create.has_blob;
        if (p.data.scheduled_create.has_blob) {
            memcpy(p.data.scheduled_create.blob_sha256, cmd->data.scheduled_create.blob_sha256,
                   PROTO_SHA256_BYTES);
            p.data.scheduled_create.blob_size = cmd->data.scheduled_create.blob_size;
        }
        p.data.scheduled_create.ciphertext =
            bytes_make(cmd->data.scheduled_create.ciphertext, cmd->data.scheduled_create.ciphertext_len);
        break;
    case NET_CMD_SCHEDULED_CANCEL:
        p.type = PACKET_SCHEDULED_CANCEL;
        p.data.scheduled_cancel.scheduled_id = cmd->data.scheduled_cancel.scheduled_id;
        break;
    case NET_CMD_SCHEDULED_LIST:
        p.type = PACKET_SCHEDULED_LIST;
        break;
    case NET_CMD_BOOKMARK_SYNC:
        p.type = PACKET_BOOKMARK_SYNC;
        p.data.bookmark_sync.is_from_server = false;
        p.data.bookmark_sync.version = cmd->data.bookmark_sync.version;
        p.data.bookmark_sync.blob =
            bytes_make(cmd->data.bookmark_sync.blob, cmd->data.bookmark_sync.blob_len);
        break;
    case NET_CMD_SET_PRESENCE:
    case NET_CMD_USER_GROUP_SET:
    case NET_CMD_CHANGE_PASSWORD:
    case NET_CMD_DELETE_ACCOUNT:
    case NET_CMD_TOTP:
    case NET_CMD_TOTP_VERIFY:
    case NET_CMD_KEY_BACKUP:
    case NET_CMD_DEVICE_LINK:
        net_v14_command_to_packet(cmd, &p);
        break;
    case NET_CMD_CHANNEL_LIST_PUBLIC:
    case NET_CMD_CHANNEL_JOIN:
    case NET_CMD_CHANNEL_UPDATE:
    case NET_CMD_OPEN_GROUP_DM:
    case NET_CMD_CONVERT_GROUP_DM:
    case NET_CMD_GUEST_INVITE_CREATE:
    case NET_CMD_DOC_SYNC:
    case NET_CMD_SIDEBAR_SYNC:
    case NET_CMD_DOC_OP:
        net_v15_command_to_packet(cmd, &p);
        break;
    case NET_CMD_BACKFILL_ALL:
        p.type = PACKET_BACKFILL_ALL;
        p.data.backfill_all.cursor_channel_id = cmd->data.backfill_all.cursor_channel_id;
        p.data.backfill_all.cursor_after_id = cmd->data.backfill_all.cursor_after_id;
        p.data.backfill_all.max_messages = cmd->data.backfill_all.max_messages;
        break;
    case NET_CMD_HUDDLE_START:
        p.type = PACKET_HUDDLE_START;
        p.data.huddle_start.channel_id = cmd->data.huddle_start.channel_id;
        p.data.huddle_start.thread_id = cmd->data.huddle_start.thread_id;
        p.data.huddle_start.want_video = cmd->data.huddle_start.want_video;
        memcpy(p.data.huddle_start.media_pubkey, cmd->data.huddle_start.media_pubkey, PROTO_KEY_BYTES);
        break;
    case NET_CMD_HUDDLE_JOIN:
        p.type = PACKET_HUDDLE_JOIN;
        p.data.huddle_join.huddle_id = cmd->data.huddle_join.huddle_id;
        p.data.huddle_join.want_video = cmd->data.huddle_join.want_video;
        memcpy(p.data.huddle_join.media_pubkey, cmd->data.huddle_join.media_pubkey, PROTO_KEY_BYTES);
        break;
    case NET_CMD_HUDDLE_LEAVE:
        p.type = PACKET_HUDDLE_LEAVE;
        p.data.huddle_leave.huddle_id = cmd->data.huddle_leave.huddle_id;
        break;
    case NET_CMD_HUDDLE_STATE:
        p.type = PACKET_HUDDLE_STATE;
        p.data.huddle_state.huddle_id = cmd->data.huddle_state.huddle_id;
        p.data.huddle_state.user_id = 0;
        p.data.huddle_state.thread_id = cmd->data.huddle_state.thread_id;
        p.data.huddle_state.state_flags = cmd->data.huddle_state.state_flags;
        break;
    case NET_CMD_HUDDLE_KEY:
        p.type = PACKET_HUDDLE_KEY;
        p.data.huddle_key.huddle_id = cmd->data.huddle_key.huddle_id;
        p.data.huddle_key.peer_user_id = cmd->data.huddle_key.recipient_id;
        p.data.huddle_key.epoch = cmd->data.huddle_key.epoch;
        memcpy(p.data.huddle_key.sealed_key, cmd->data.huddle_key.sealed_key,
               PROTO_HUDDLE_SEALED_KEY_BYTES);
        break;
    case NET_CMD_ADMIN:
    case NET_CMD_REPORT_MESSAGE:
        net_v19_command_to_packet(cmd, &p);
        break;
    case NET_CMD_CONNECT:
    case NET_CMD_DISCONNECT:
    case NET_CMD_UPLOAD:
    case NET_CMD_FETCH_BLOB:
        break;  // Not chat packets; handled by command_handle.
    }
    return p;
}

static void command_send_packet(Transport *t, const NetCommand *cmd) {
    ErrCode err = ERR_NOT_CONNECTED;
    // The 2FA answer is the one command that travels before WELCOME.
    bool is_ready = t->is_authenticated || cmd->type == NET_CMD_TOTP_VERIFY;
    if (t->link != NULL && is_ready) {
        Packet packet = command_to_packet(cmd);
        err = link_send_packet(t->link, &packet);
    }
    // A lost SYNC is harmless: every reconnect re-announces channels and the
    // app syncs them again. TYPING is ephemeral and READ_CURSOR is resent on
    // the next change. Everything else is reported.
    bool is_best_effort = cmd->type == NET_CMD_SYNC || cmd->type == NET_CMD_TYPING ||
                          cmd->type == NET_CMD_READ_CURSOR || cmd->type == NET_CMD_SET_PRESENCE ||
                          cmd->type == NET_CMD_DOC_SYNC;
    if (err != ERR_OK && !is_best_effort) {
        uint64_t nonce = (cmd->type == NET_CMD_SEND_TEXT)   ? cmd->data.send_text.client_nonce
                         : (cmd->type == NET_CMD_SEND_E2EE) ? cmd->data.send_e2ee.client_nonce
                                                            : 0u;
        net_emit_send_failed(t, cmd->type, nonce, err);
    }
}

// A CONNECT names the hub and how to reach it. A TLS setup failure (no
// OpenSSL, unreadable CA file) is reported and the transport stays idle:
// it never silently falls back to plaintext.
static void command_connect(Transport *t, const NetCommand *cmd) {
    memcpy(t->remote_host, cmd->data.connect.host, sizeof(t->remote_host));
    t->remote_host[NET_MAX_HOST_BYTES] = '\0';
    t->remote_port = cmd->data.connect.port;
    tls_context_destroy(&t->tls_ctx);
    if (cmd->data.connect.use_tls) {
        char ca_file[NET_MAX_TLS_CA_PATH_BYTES];
        memcpy(ca_file, cmd->data.connect.tls_ca_file, sizeof(ca_file));
        ca_file[sizeof(ca_file) - 1u] = '\0';
        ErrCode err = tls_client_context_create(ca_file[0] != '\0' ? ca_file : NULL, &t->tls_ctx);
        if (err != ERR_OK) {
            LOG_ERROR("could not set up TLS: %s", err_str(err));
            t->should_reconnect = false;
            net_emit_send_failed(t, NET_CMD_CONNECT, 0, err);
            return;
        }
    }
    t->should_reconnect = true;
    t->next_connect_ms = link_now_ms();
}

static void command_handle(Transport *t, NetCommand *cmd) {
    switch (cmd->type) {
    case NET_CMD_CONNECT:
        command_connect(t, cmd);
        break;
    case NET_CMD_SEND_TEXT:
    case NET_CMD_CREATE_CHANNEL:
    case NET_CMD_INVITE:
    case NET_CMD_SYNC:
    case NET_CMD_REACT:
    case NET_CMD_SET_PROFILE:
    case NET_CMD_CLEAR_AVATAR:
    case NET_CMD_OPEN_DM:
    case NET_CMD_CALL_START:
    case NET_CMD_CALL_ACCEPT:
    case NET_CMD_CALL_HANGUP:
    case NET_CMD_CALL_MEDIA_STATE:
    case NET_CMD_PUBLISH_IDENTITY:
    case NET_CMD_SEND_E2EE:
    case NET_CMD_LEAVE_CHANNEL:
    case NET_CMD_KICK:
    case NET_CMD_SEND_SENDER_KEY:
    case NET_CMD_INVITE_LINK_CREATE:
    case NET_CMD_INVITE_LINK_REVOKE:
    case NET_CMD_INVITE_LINK_LIST:
    case NET_CMD_PIN_SET:
    case NET_CMD_TYPING:
    case NET_CMD_READ_CURSOR:
    case NET_CMD_SCHEDULED_CREATE:
    case NET_CMD_SCHEDULED_CANCEL:
    case NET_CMD_SCHEDULED_LIST:
    case NET_CMD_BOOKMARK_SYNC:
    case NET_CMD_SET_PRESENCE:
    case NET_CMD_USER_GROUP_SET:
    case NET_CMD_CHANGE_PASSWORD:
    case NET_CMD_TOTP:
    case NET_CMD_TOTP_VERIFY:
    case NET_CMD_KEY_BACKUP:
    case NET_CMD_DEVICE_LINK:
    case NET_CMD_CHANNEL_LIST_PUBLIC:
    case NET_CMD_CHANNEL_JOIN:
    case NET_CMD_CHANNEL_UPDATE:
    case NET_CMD_OPEN_GROUP_DM:
    case NET_CMD_CONVERT_GROUP_DM:
    case NET_CMD_GUEST_INVITE_CREATE:
    case NET_CMD_DOC_SYNC:
    case NET_CMD_SIDEBAR_SYNC:
    case NET_CMD_BACKFILL_ALL:
    case NET_CMD_HUDDLE_START:
    case NET_CMD_HUDDLE_JOIN:
    case NET_CMD_HUDDLE_LEAVE:
    case NET_CMD_HUDDLE_STATE:
    case NET_CMD_HUDDLE_KEY:
    case NET_CMD_DOC_OP:
    case NET_CMD_ADMIN:
    case NET_CMD_REPORT_MESSAGE:
        command_send_packet(t, cmd);
        break;
    case NET_CMD_DELETE_ACCOUNT:
        // Like SIGN_OUT: the hub answers and closes the link; the token dies.
        command_send_packet(t, cmd);
        break;
    case NET_CMD_SIGN_OUT:
        // The hub revokes the session and closes the link; we must not
        // come back with the now-dead token.
        command_send_packet(t, cmd);
        t->should_reconnect = false;
        crypto_wipe(t->creds.token, sizeof(t->creds.token));
        break;
    case NET_CMD_DISCONNECT:
        t->should_reconnect = false;
        conn_close(t, ERR_OK);
        break;
    case NET_CMD_UPLOAD:
        transfer_queue_upload(t, cmd);  // Takes the bytes.
        break;
    case NET_CMD_FETCH_BLOB:
        transfer_queue_fetch(t, cmd);
        break;
    }
    net_command_release(cmd);
}

// Pulls commands only while the TX buffer can absorb a worst-case packet.
// This bounds memory and naturally applies back-pressure to the UI.
static void commands_drain(Transport *t) {
    for (;;) {
        if (t->link != NULL && link_tx_free(t->link) < LINK_MAX_WIRE_PACKET_BYTES) {
            return;
        }
        NetCommand cmd = {0};
        if (queue_try_pop(t->commands, &cmd) != ERR_OK) {
            return;
        }
        command_handle(t, &cmd);
    }
}

// ===========================================================================
// Thread main loop
// ===========================================================================

static int loop_poll_timeout(const Transport *t) {
    int64_t now = link_now_ms();
    int64_t wait = POLL_MAX_WAIT_MS;
    if (t->link == NULL && t->connect_fd < 0 && t->should_reconnect) {
        wait = t->next_connect_ms - now;
    } else if (t->link != NULL && !link_is_secure(t->link)) {
        wait = link_handshake_deadline(t->link) - now;
    }
    if (link_has_buffered_rx(t->link)) {
        wait = 0;  // TLS holds decrypted bytes poll() cannot see.
    }
    int64_t transfer_wait = transfer_wait_ms(t, now);
    if (transfer_wait < wait) {
        wait = transfer_wait;
    }
    if (wait < 0) {
        wait = 0;
    }
    return (wait > POLL_MAX_WAIT_MS) ? POLL_MAX_WAIT_MS : (int)wait;
}

static void loop_handle_link(Transport *t, short revents) {
    LinkHandlers handlers = {.on_secured = on_secured, .on_packet = on_packet, .ctx = t};
    ErrCode err = ERR_OK;
    if ((revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        err = link_read(t->link, &handlers);
    }
    if (err == ERR_OK && link_has_pending_tx(t->link)) {
        err = link_flush(t->link);
    }
    if (err != ERR_OK) {
        conn_close(t, err);
    }
}

static void loop_handle_timers(Transport *t) {
    int64_t now = link_now_ms();
    if (t->link != NULL && link_handshake_expired(t->link, now)) {
        conn_close(t, ERR_TIMEOUT);
    }
    if (t->link == NULL && t->connect_fd < 0 && t->should_reconnect && now >= t->next_connect_ms) {
        conn_start_connect(t);
    }
}

static void loop_iterate(Transport *t) {
    PlatPollFd fds[3];
    size_t count = 0;
    fds[count++] = plat_pollfd(t->wake_read_fd, POLLIN);
    if (t->connect_fd >= 0) {
        fds[count++] = plat_pollfd(t->connect_fd, POLLOUT);
    } else if (t->link != NULL) {
        bool wants_out = link_has_pending_tx(t->link) || link_wants_write(t->link);
        short events = wants_out ? (POLLIN | POLLOUT) : POLLIN;
        fds[count++] = plat_pollfd(link_fd(t->link), events);
    }
    size_t chat_count = count;
    count += transfer_poll_fds(t, &fds[count]);
    if (plat_poll(fds, count, loop_poll_timeout(t)) < 0 && errno != EINTR) {
        LOG_ERROR("poll failed (errno %d)", errno);
        return;
    }
    if ((fds[0].revents & POLLIN) != 0) {
        plat_wake_drain(t->wake_read_fd);  // The bytes carry no data.
    }
    if (chat_count > 1 && fds[1].revents != 0) {
        if (plat_pollfd_is(&fds[1], t->connect_fd)) {
            conn_finish_connect(t);
        } else if (t->link != NULL && plat_pollfd_is(&fds[1], link_fd(t->link))) {
            loop_handle_link(t, fds[1].revents);
        }
    } else if (t->link != NULL && link_has_buffered_rx(t->link)) {
        loop_handle_link(t, POLLIN);
    }
    if (count > chat_count) {
        transfer_on_poll(t, &fds[chat_count]);
    }
    commands_drain(t);
    transfer_tick(t);
    // Flush right away so freshly queued packets do not wait for POLLOUT.
    if (t->link != NULL && link_has_pending_tx(t->link)) {
        ErrCode err = link_flush(t->link);
        if (err != ERR_OK) {
            conn_close(t, err);
        }
    }
    loop_handle_timers(t);
}

static void *net_thread_main(void *arg) {
    Transport *t = arg;
    while (!atomic_load(&t->should_stop)) {
        loop_iterate(t);
    }
    t->should_reconnect = false;
    conn_close(t, ERR_OK);
    return NULL;
}

// ===========================================================================
// Public API (UI thread)
// ===========================================================================

static void transport_wake(Transport *t) {
    plat_wake_signal(t->wake_write_fd);
}

static void transport_free(Transport *t) {
    NetCommand cmd = {0};
    while (t->commands != NULL && queue_try_pop(t->commands, &cmd) == ERR_OK) {
        net_command_release(&cmd);
    }
    NetEvent evt = {0};
    while (t->events != NULL && queue_try_pop(t->events, &evt) == ERR_OK) {
        net_event_release(&evt);
    }
    queue_destroy(&t->commands);
    queue_destroy(&t->events);
    slab_ring_destroy(&t->cmd_slab);
    slab_ring_destroy(&t->event_slab);
    plat_wake_close(&t->wake_read_fd, &t->wake_write_fd);
    plat_socket_close(t->connect_fd);
    t->connect_fd = -1;
    link_destroy(&t->link);
    transfer_free(t);
    tls_context_destroy(&t->tls_ctx);
    net_credentials_wipe(&t->creds);
    free(t);
}

static bool net_credentials_are_valid(const NetCredentials *c) {
    if (c == NULL || memchr(c->user_name, '\0', sizeof(c->user_name)) == NULL ||
        !proto_user_name_is_valid(str_from_cstr(c->user_name))) {
        return false;
    }
    if (c->method == NET_AUTH_TOKEN) {
        return true;
    }
    if (c->method == NET_AUTH_SSO) {
        return c->id_token_len >= 1 && c->id_token_len <= sizeof(c->id_token) &&
               memchr(c->sso_nonce, '\0', sizeof(c->sso_nonce)) != NULL && c->sso_nonce[0] != '\0';
    }
    if (c->method == NET_AUTH_RESET && !reset_code_is_valid(str_make(c->reset_code, RESET_CODE_CHARS))) {
        return false;
    }
    return c->password_len <= PASSWORD_MAX_BYTES && password_is_valid(str_make(c->password, c->password_len));
}

ErrCode transport_start(const NetCredentials *credentials, NetWakeFn wake_fn, void *wake_userdata,
                        Transport **out_transport) {
    if (out_transport == NULL || !net_credentials_are_valid(credentials)) {
        return ERR_INVALID_ARG;
    }
    Transport *t = calloc(1, sizeof(*t));
    if (t == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    t->wake_read_fd = -1;
    t->wake_write_fd = -1;
    t->connect_fd = -1;
    t->wake_fn = wake_fn;
    t->wake_userdata = wake_userdata;
    transfer_init(t);
    t->creds = *credentials;
    atomic_init(&t->should_stop, false);

    ErrCode err = queue_create(COMMAND_QUEUE_CAPACITY, sizeof(NetCommand), &t->commands);
    if (err == ERR_OK) {
        err = queue_create(EVENT_QUEUE_CAPACITY, sizeof(NetEvent), &t->events);
    }
    if (err == ERR_OK) {
        err = slab_ring_create(CMD_SLAB_BYTES, &t->cmd_slab);
    }
    if (err == ERR_OK) {
        err = slab_ring_create(EVENT_SLAB_BYTES, &t->event_slab);
    }
    if (err == ERR_OK) {
        err = plat_wake_open(&t->wake_read_fd, &t->wake_write_fd);
    }
    if (err == ERR_OK && pthread_create(&t->thread, NULL, net_thread_main, t) != 0) {
        err = ERR_THREAD;
    }
    if (err != ERR_OK) {
        transport_free(t);
        return err;
    }
    t->has_thread = true;
    *out_transport = t;
    return ERR_OK;
}

void transport_stop(Transport **transport) {
    if (transport == NULL || *transport == NULL) {
        return;
    }
    Transport *t = *transport;
    atomic_store(&t->should_stop, true);
    transport_wake(t);
    if (t->has_thread) {
        pthread_join(t->thread, NULL);
    }
    transport_free(t);
    *transport = NULL;
}

ErrCode transport_send_text(Transport *transport, uint64_t channel_id, uint64_t client_nonce,
                            StrSlice text) {
    if (transport == NULL || channel_id == 0 || !proto_text_is_valid(text)) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_SEND_TEXT;
    cmd.data.send_text.channel_id = channel_id;
    cmd.data.send_text.client_nonce = client_nonce;
    cmd.data.send_text.text_len = text.len;
    cmd.data.send_text.slab_offset = SLAB_RING_INVALID_OFFSET;
    if (transport->cmd_slab != NULL &&
        slab_ring_alloc_str(transport->cmd_slab, text, &cmd.data.send_text.text,
                            &cmd.data.send_text.slab_offset) == ERR_OK) {
        cmd.data.send_text.slab = transport->cmd_slab;
    } else {
        cmd.data.send_text.text = net_copy_text(text);
        if (cmd.data.send_text.text == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
    }
    ErrCode err = transport_send(transport, &cmd);
    if (err != ERR_OK) {
        net_command_release(&cmd);
    }
    return err;
}

ErrCode transport_send(Transport *transport, NetCommand *cmd) {
    if (transport == NULL || cmd == NULL) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = queue_try_push(transport->commands, cmd);
    if (err != ERR_OK) {
        return err;
    }
    memset(cmd, 0, sizeof(*cmd));
    transport_wake(transport);
    return ERR_OK;
}

bool transport_poll_event(Transport *transport, NetEvent *out_event) {
    if (transport == NULL || out_event == NULL) {
        return false;
    }
    return queue_try_pop(transport->events, out_event) == ERR_OK;
}
