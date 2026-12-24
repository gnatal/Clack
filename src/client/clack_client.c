#define CLACK_CLIENT_BUILD 1
#include "clack/clack_client.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/card.h"
#include "core/str.h"
#include "crypto/bot_auth.h"
#include "crypto/crypto.h"
#include "net/transport.h"

#define CLACK_SEEN_INTERACTIONS   128u
#define CLACK_INTERACTION_SKEW_MS (15ll * 60 * 1000)

struct ClackClient {
    Transport *transport;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    bool has_wake;
    bool has_token;
    uint8_t token[PROTO_TOKEN_BYTES];
    char *text;
    bool is_bot;
    uint8_t callback_key[BOT_CALLBACK_KEY_BYTES];
    uint64_t bot_id;
    bool has_interaction;
    ClackInteraction interaction;
    uint64_t seen[CLACK_SEEN_INTERACTIONS];
    uint32_t next_seen;
};

static pthread_once_t g_crypto_once = PTHREAD_ONCE_INIT;
static bool g_crypto_ok;

static void clack_client_init_crypto(void) {
    g_crypto_ok = crypto_init() == ERR_OK;
}

uint32_t clack_abi_version(void) {
    return CLACK_ABI_VERSION;
}

const char *clack_error_string(int32_t code) {
    switch (code) {
    case CLACK_OK:              return "ok";
    case CLACK_E_INVALID_ARG:   return "invalid argument";
    case CLACK_E_NO_MEMORY:     return "out of memory";
    case CLACK_E_NOT_CONNECTED: return "not connected";
    case CLACK_E_TOO_LARGE:     return "too large";
    case CLACK_E_INVALID_UTF8:  return "invalid UTF-8";
    case CLACK_E_BUSY:          return "busy";
    case CLACK_E_INTERNAL:      return "internal error";
    default:                    return (code > 0) ? "hub error" : "unknown error";
    }
}

static int32_t clack_from_err(ErrCode err) {
    switch (err) {
    case ERR_OK:             return CLACK_OK;
    case ERR_INVALID_ARG:    return CLACK_E_INVALID_ARG;
    case ERR_OUT_OF_MEMORY:  return CLACK_E_NO_MEMORY;
    case ERR_NOT_CONNECTED:  return CLACK_E_NOT_CONNECTED;
    case ERR_FRAME_TOO_LARGE:
    case ERR_TOO_LARGE:      return CLACK_E_TOO_LARGE;
    case ERR_INVALID_UTF8:   return CLACK_E_INVALID_UTF8;
    case ERR_QUEUE_FULL:
    case ERR_BUSY:           return CLACK_E_BUSY;
    default:                 return CLACK_E_INTERNAL;
    }
}

static void clack_client_wake(void *userdata) {
    ClackClient *c = userdata;
    pthread_mutex_lock(&c->lock);
    c->has_wake = true;
    pthread_cond_signal(&c->cond);
    pthread_mutex_unlock(&c->lock);
}

int32_t clack_client_create(ClackClient **out_client) {
    if (out_client == NULL) {
        return CLACK_E_INVALID_ARG;
    }
    pthread_once(&g_crypto_once, clack_client_init_crypto);
    if (!g_crypto_ok) {
        return CLACK_E_INTERNAL;
    }
    ClackClient *c = calloc(1, sizeof(*c));
    if (c == NULL) {
        return CLACK_E_NO_MEMORY;
    }
    pthread_mutex_init(&c->lock, NULL);
    pthread_cond_init(&c->cond, NULL);
    *out_client = c;
    return CLACK_OK;
}

void clack_client_destroy(ClackClient *client) {
    if (client == NULL) {
        return;
    }
    transport_stop(&client->transport);
    crypto_wipe(client->token, sizeof(client->token));
    crypto_wipe(client->callback_key, sizeof(client->callback_key));
    free(client->text);
    client->text = NULL;
    pthread_cond_destroy(&client->cond);
    pthread_mutex_destroy(&client->lock);
    free(client);
}

static int32_t clack_fill_credentials(const ClackConnectOptions *o, NetCredentials *creds) {
    size_t name_len = strlen(o->user_name);
    if (name_len == 0 || name_len > PROTO_MAX_NAME_BYTES || !utf8_is_valid(o->user_name, name_len)) {
        return CLACK_E_INVALID_ARG;
    }
    memcpy(creds->user_name, o->user_name, name_len);
    if (o->session_token != NULL) {
        creds->method = NET_AUTH_TOKEN;
        memcpy(creds->token, o->session_token, PROTO_TOKEN_BYTES);
    } else {
        size_t pw_len = (o->password != NULL) ? strlen(o->password) : 0u;
        if (pw_len == 0 || pw_len > PASSWORD_MAX_BYTES) {
            return CLACK_E_INVALID_ARG;
        }
        creds->method = o->create_account ? NET_AUTH_REGISTER : NET_AUTH_LOGIN;
        memcpy(creds->password, o->password, pw_len);
        creds->password_len = pw_len;
    }
    if (o->pinned_identity != NULL) {
        creds->has_pinned_identity = true;
        memcpy(creds->pinned_identity, o->pinned_identity, AUTH_IDENTITY_PUBLIC_BYTES);
    }
    return CLACK_OK;
}

int32_t clack_client_connect(ClackClient *client, const ClackConnectOptions *options) {
    if (client == NULL || options == NULL || options->struct_size < sizeof(ClackConnectOptions) ||
        options->host == NULL || options->user_name == NULL || options->port == 0) {
        return CLACK_E_INVALID_ARG;
    }
    if (client->transport != NULL) {
        return CLACK_E_BUSY;
    }
    size_t host_len = strlen(options->host);
    if (host_len == 0 || host_len > NET_MAX_HOST_BYTES) {
        return CLACK_E_INVALID_ARG;
    }
    NetCredentials creds = {0};
    int32_t rc = clack_fill_credentials(options, &creds);
    if (rc == CLACK_OK) {
        rc = clack_from_err(transport_start(&creds, clack_client_wake, client, &client->transport));
    }
    net_credentials_wipe(&creds);
    if (rc != CLACK_OK) {
        return rc;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CONNECT;
    memcpy(cmd.data.connect.host, options->host, host_len);
    cmd.data.connect.port = options->port;
    cmd.data.connect.use_tls = options->use_tls != 0;
    return clack_from_err(transport_send(client->transport, &cmd));
}

int32_t clack_client_send_text(ClackClient *client, uint64_t channel_id, const char *utf8, size_t len) {
    if (client == NULL || utf8 == NULL || channel_id == 0 || len == 0) {
        return CLACK_E_INVALID_ARG;
    }
    if (client->transport == NULL) {
        return CLACK_E_NOT_CONNECTED;
    }
    if (len > PROTO_MAX_TEXT_BYTES) {
        return CLACK_E_TOO_LARGE;
    }
    if (!utf8_is_valid(utf8, len)) {
        return CLACK_E_INVALID_UTF8;
    }
    NetCommand cmd = {0};
    ErrCode err = net_command_make_send_text(channel_id, str_make(utf8, len), &cmd);
    if (err == ERR_OK) {
        err = transport_send(client->transport, &cmd);
        if (err != ERR_OK) {
            net_command_release(&cmd);
        }
    }
    return clack_from_err(err);
}

int32_t clack_client_request_history(ClackClient *client, uint64_t channel_id, uint64_t after_message_id) {
    if (client == NULL || channel_id == 0) {
        return CLACK_E_INVALID_ARG;
    }
    if (client->transport == NULL) {
        return CLACK_E_NOT_CONNECTED;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_SYNC;
    cmd.data.sync.channel_id = channel_id;
    cmd.data.sync.after_id = after_message_id;
    return clack_from_err(transport_send(client->transport, &cmd));
}

static void clack_copy_name(ClackEvent *out, const char *name) {
    size_t len = strlen(name);
    if (len >= sizeof(out->name)) {
        len = sizeof(out->name) - 1u;
    }
    memcpy(out->name, name, len);
    out->name[len] = '\0';
}

static bool clack_keep_text(ClackClient *c, ClackEvent *out, const char *text, size_t len) {
    free(c->text);
    c->text = malloc(len + 1u);
    if (c->text == NULL) {
        return false;
    }
    memcpy(c->text, text, len);
    c->text[len] = '\0';
    out->text = c->text;
    out->text_len = (uint32_t)len;
    return true;
}

static void clack_on_welcome(ClackClient *c, const NetEvent *evt, ClackEvent *out) {
    out->type = CLACK_EVENT_SIGNED_IN;
    out->user_id = evt->data.welcome.user_id;
    c->bot_id = out->user_id;
    if (evt->data.welcome.has_new_token) {
        memcpy(c->token, evt->data.welcome.token, sizeof(c->token));
        c->has_token = true;
    }
}

static void clack_on_secured(const NetEvent *evt, ClackEvent *out) {
    out->type = CLACK_EVENT_SECURED;
    out->is_new_identity = evt->data.secured.is_new_identity;
    memcpy(out->identity, evt->data.secured.identity, sizeof(out->identity));
    clack_copy_name(out, evt->data.secured.fingerprint);
}

static void clack_on_channel(ClackClient *c, const NetEvent *evt, ClackEvent *out) {
    out->type = CLACK_EVENT_CHANNEL;
    out->channel_id = evt->data.channel.channel_id;
    out->is_dm = evt->data.channel.is_dm;
    clack_copy_name(out, evt->data.channel.name);
    if (!c->is_bot) {
        (void)clack_client_request_history(c, out->channel_id, 0);
    }
}

static bool clack_interaction_is_fresh(ClackClient *c, uint64_t id, int64_t issued_at_ms) {
    struct timespec now = {0};
    clock_gettime(CLOCK_REALTIME, &now);
    int64_t now_ms = (int64_t)now.tv_sec * 1000 + (int64_t)now.tv_nsec / 1000000;
    if (issued_at_ms < now_ms - CLACK_INTERACTION_SKEW_MS || issued_at_ms > now_ms + CLACK_INTERACTION_SKEW_MS) {
        return false;
    }
    for (uint32_t i = 0; i < CLACK_SEEN_INTERACTIONS; i++) {
        if (c->seen[i] == id) {
            return false;
        }
    }
    c->seen[c->next_seen] = id;
    c->next_seen = (c->next_seen + 1u) % CLACK_SEEN_INTERACTIONS;
    return true;
}

static bool clack_interaction_is_signed(const ClackClient *c, const NetEvent *evt) {
    Packet p = {0};
    p.type = PACKET_BOT_EVENT;
    p.data.bot_event.kind = evt->data.bot_event.kind;
    p.data.bot_event.interaction_id = evt->data.bot_event.interaction_id;
    p.data.bot_event.user_id = evt->data.bot_event.user_id;
    p.data.bot_event.channel_id = evt->data.bot_event.channel_id;
    p.data.bot_event.message_id = evt->data.bot_event.message_id;
    p.data.bot_event.issued_at_ms = evt->data.bot_event.issued_at_ms;
    p.data.bot_event.name = str_from_cstr(evt->data.bot_event.name);
    p.data.bot_event.user_name = str_from_cstr(evt->data.bot_event.user_name);
    p.data.bot_event.value = str_make(evt->data.bot_event.value, evt->data.bot_event.value_len);
    uint8_t bytes[PROTO_BOT_EVENT_SIGNED_MAX_BYTES];
    size_t len = 0;
    return c->is_bot && proto_bot_event_signed_bytes(&p, c->bot_id, bytes, sizeof(bytes), &len) == ERR_OK &&
           bot_callback_verify(c->callback_key, bytes_make(bytes, len), evt->data.bot_event.signature);
}

static bool clack_on_bot_event(ClackClient *c, const NetEvent *evt, ClackEvent *out) {
    if (!clack_interaction_is_signed(c, evt) ||
        !clack_interaction_is_fresh(c, evt->data.bot_event.interaction_id, evt->data.bot_event.issued_at_ms) ||
        !clack_keep_text(c, out, evt->data.bot_event.value, evt->data.bot_event.value_len)) {
        return false;
    }
    ClackInteraction *it = &c->interaction;
    memset(it, 0, sizeof(*it));
    it->struct_size = (uint32_t)sizeof(*it);
    it->kind = (evt->data.bot_event.kind == PROTO_BOT_EVENT_COMMAND) ? (uint32_t)CLACK_INTERACTION_COMMAND
                                                                     : (uint32_t)CLACK_INTERACTION_ACTION;
    it->interaction_id = evt->data.bot_event.interaction_id;
    it->user_id = evt->data.bot_event.user_id;
    it->channel_id = evt->data.bot_event.channel_id;
    it->message_id = evt->data.bot_event.message_id;
    it->issued_at_ms = evt->data.bot_event.issued_at_ms;
    str_copy_truncated(it->name, sizeof(it->name), str_from_cstr(evt->data.bot_event.name));
    str_copy_truncated(it->user_name, sizeof(it->user_name), str_from_cstr(evt->data.bot_event.user_name));
    it->value = out->text;
    it->value_len = out->text_len;
    c->has_interaction = true;
    out->type = CLACK_EVENT_INTERACTION;
    out->channel_id = it->channel_id;
    out->message_id = it->message_id;
    out->user_id = it->user_id;
    out->sent_at_ms = it->issued_at_ms;
    clack_copy_name(out, it->name);
    return true;
}

static bool clack_map_event(ClackClient *c, const NetEvent *evt, ClackEvent *out) {
    switch (evt->type) {
    case NET_EVT_SECURED: clack_on_secured(evt, out); return true;
    case NET_EVT_WELCOME: clack_on_welcome(c, evt, out); return true;
    case NET_EVT_CHANNEL: clack_on_channel(c, evt, out); return true;
    case NET_EVT_USER:
        out->type = CLACK_EVENT_USER;
        out->user_id = evt->data.user.user_id;
        out->is_online = evt->data.user.is_online;
        clack_copy_name(out, evt->data.user.name);
        return true;
    case NET_EVT_MESSAGE:
        out->type = CLACK_EVENT_MESSAGE;
        out->message_id = evt->data.message.message_id;
        out->channel_id = evt->data.message.channel_id;
        out->user_id = evt->data.message.author_id;
        out->sent_at_ms = evt->data.message.sent_at_ms;
        return clack_keep_text(c, out, evt->data.message.text, evt->data.message.text_len);
    case NET_EVT_SYNC_DONE:
        out->type = CLACK_EVENT_SYNC_DONE;
        out->channel_id = evt->data.sync_done.channel_id;
        out->message_id = evt->data.sync_done.up_to_id;
        out->has_more = evt->data.sync_done.has_more;
        return true;
    case NET_EVT_DISCONNECTED:
        out->type = CLACK_EVENT_DISCONNECTED;
        out->error = clack_from_err(evt->data.disconnected.reason);
        out->will_retry = evt->data.disconnected.will_retry;
        return true;
    case NET_EVT_SERVER_ERROR:
        out->type = CLACK_EVENT_ERROR;
        out->error = (int32_t)evt->data.server_error.code;
        out->channel_id = evt->data.server_error.channel_id;
        return true;
    case NET_EVT_BOT_EVENT:
        return clack_on_bot_event(c, evt, out);
    case NET_EVT_EPHEMERAL:
        out->type = CLACK_EVENT_EPHEMERAL;
        out->channel_id = evt->data.ephemeral.channel_id;
        out->user_id = evt->data.ephemeral.bot_id;
        out->sent_at_ms = evt->data.ephemeral.sent_at_ms;
        return clack_keep_text(c, out, evt->data.ephemeral.text, evt->data.ephemeral.text_len);
    case NET_EVT_SEND_FAILED:
        out->type = CLACK_EVENT_ERROR;
        out->error = clack_from_err(evt->data.send_failed.reason);
        return true;
    default:
        return false;
    }
}

int32_t clack_client_poll(ClackClient *client, ClackEvent *out_event) {
    if (client == NULL || out_event == NULL) {
        return CLACK_E_INVALID_ARG;
    }
    if (client->transport == NULL) {
        return 0;
    }
    client->has_interaction = false;
    NetEvent evt = {0};
    while (transport_poll_event(client->transport, &evt)) {
        memset(out_event, 0, sizeof(*out_event));
        out_event->text = "";
        bool is_mapped = clack_map_event(client, &evt, out_event);
        net_event_release(&evt);
        if (is_mapped) {
            return 1;
        }
    }
    return 0;
}

void clack_client_wait(ClackClient *client, int32_t timeout_ms) {
    if (client == NULL) {
        return;
    }
    pthread_mutex_lock(&client->lock);
    if (!client->has_wake) {
        if (timeout_ms < 0) {
            pthread_cond_wait(&client->cond, &client->lock);
        } else {
            struct timespec deadline = {0};
            clock_gettime(CLOCK_REALTIME, &deadline);
            deadline.tv_sec += timeout_ms / 1000;
            deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
            if (deadline.tv_nsec >= 1000000000L) {
                deadline.tv_sec++;
                deadline.tv_nsec -= 1000000000L;
            }
            (void)pthread_cond_timedwait(&client->cond, &client->lock, &deadline);
        }
    }
    client->has_wake = false;
    pthread_mutex_unlock(&client->lock);
}

int32_t clack_client_session_token(ClackClient *client, uint8_t out[CLACK_SESSION_TOKEN_BYTES]) {
    if (client == NULL || out == NULL) {
        return CLACK_E_INVALID_ARG;
    }
    if (!client->has_token) {
        return CLACK_E_NOT_CONNECTED;
    }
    memcpy(out, client->token, PROTO_TOKEN_BYTES);
    crypto_wipe(client->token, sizeof(client->token));
    client->has_token = false;
    return CLACK_OK;
}

int32_t clack_client_connect_bot(ClackClient *client, const ClackConnectOptions *options, const char *bot_token) {
    if (client == NULL || options == NULL || bot_token == NULL ||
        options->struct_size < sizeof(ClackConnectOptions)) {
        return CLACK_E_INVALID_ARG;
    }
    uint8_t token[AUTH_TOKEN_BYTES];
    if (bot_token_parse(str_from_cstr(bot_token), token) != ERR_OK) {
        return CLACK_E_INVALID_ARG;
    }
    ClackConnectOptions with_token = *options;
    with_token.session_token = token;
    with_token.password = NULL;
    with_token.create_account = 0;
    if (client->transport == NULL) {
        client->is_bot = true;
        bot_callback_key_from_token(token, client->callback_key);
    }
    int32_t rc = clack_client_connect(client, &with_token);
    crypto_wipe(token, sizeof(token));
    return rc;
}

static int32_t clack_submit(ClackClient *client, ErrCode err, NetCommand *cmd) {
    if (err != ERR_OK) {
        return clack_from_err(err);
    }
    err = transport_send(client->transport, cmd);
    if (err != ERR_OK) {
        net_command_release(cmd);
    }
    return clack_from_err(err);
}

static int32_t clack_change_command(ClackClient *client, const char *name, const char *usage,
                                    const char *description, bool is_delete) {
    if (client == NULL || name == NULL) {
        return CLACK_E_INVALID_ARG;
    }
    if (client->transport == NULL) {
        return CLACK_E_NOT_CONNECTED;
    }
    StrSlice hint = str_from_cstr((usage != NULL) ? usage : "");
    StrSlice about = str_from_cstr((description != NULL) ? description : "");
    NetCommand cmd = {0};
    ErrCode err = net_command_make_command_register(str_from_cstr(name), hint, about, is_delete, &cmd);
    return clack_submit(client, err, &cmd);
}

int32_t clack_client_register_command(ClackClient *client, const char *name, const char *usage,
                                      const char *description) {
    return clack_change_command(client, name, usage, description, false);
}

int32_t clack_client_remove_command(ClackClient *client, const char *name) {
    return clack_change_command(client, name, NULL, NULL, true);
}

int32_t clack_client_interaction(ClackClient *client, ClackInteraction *out) {
    if (client == NULL || out == NULL || out->struct_size < sizeof(ClackInteraction)) {
        return CLACK_E_INVALID_ARG;
    }
    if (!client->has_interaction) {
        return 0;
    }
    *out = client->interaction;
    return 1;
}

static ErrCode clack_card_body(const char *utf8, const char *card_json, char *out, size_t cap, size_t *out_len) {
    StrSlice fallback = str_from_cstr((utf8 != NULL) ? utf8 : "");
    if (card_json == NULL) {
        if (fallback.len >= cap) {
            return ERR_TOO_LARGE;
        }
        memcpy(out, fallback.ptr, fallback.len);
        *out_len = fallback.len;
        return utf8_is_valid(out, fallback.len) ? ERR_OK : ERR_INVALID_UTF8;
    }
    Card *card = calloc(1, sizeof(*card));
    if (card == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = card_parse(str_from_cstr(card_json), card);
    if (err == ERR_OK) {
        err = card_make_body(fallback, card, out, cap, out_len);
    } else if (err == ERR_MALFORMED_PACKET) {
        err = ERR_INVALID_ARG;
    }
    free(card);
    card = NULL;
    return err;
}

int32_t clack_client_respond(ClackClient *client, uint64_t interaction_id, int32_t is_public, const char *utf8,
                             const char *card_json) {
    if (client == NULL || (utf8 == NULL && card_json == NULL)) {
        return CLACK_E_INVALID_ARG;
    }
    if (client->transport == NULL) {
        return CLACK_E_NOT_CONNECTED;
    }
    char body[PROTO_MAX_TEXT_BYTES + 1u];
    size_t len = 0;
    NetCommand cmd = {0};
    ErrCode err = clack_card_body(utf8, card_json, body, sizeof(body), &len);
    if (err == ERR_OK) {
        err = net_command_make_bot_respond(interaction_id, is_public != 0, str_make(body, len), &cmd);
    }
    return clack_submit(client, err, &cmd);
}

int32_t clack_client_send_card(ClackClient *client, uint64_t channel_id, const char *fallback,
                               const char *card_json) {
    if (client == NULL || card_json == NULL) {
        return CLACK_E_INVALID_ARG;
    }
    char body[PROTO_MAX_TEXT_BYTES + 1u];
    size_t len = 0;
    ErrCode err = clack_card_body(fallback, card_json, body, sizeof(body), &len);
    return (err == ERR_OK) ? clack_client_send_text(client, channel_id, body, len) : clack_from_err(err);
}

_Static_assert(CLACK_SESSION_TOKEN_BYTES == PROTO_TOKEN_BYTES, "ABI token size");
_Static_assert(CLACK_IDENTITY_BYTES == AUTH_IDENTITY_PUBLIC_BYTES, "ABI identity size");
_Static_assert(CLACK_NAME_BYTES > PROTO_MAX_NAME_BYTES, "ABI name size");
