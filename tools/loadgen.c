#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/bigbuf.h"
#include "core/emoji_data.h"
#include "core/grow.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "crypto/sender_keys.h"
#include "net/transport.h"

#define LG_MAX_BOTS       200u
#define LG_MAX_CHANNELS   32u
#define LG_MAX_PEERS      4096u
#define LG_MAX_PREFIX     16u
#define LG_POLL_MS        2
#define LG_REPORT_MS      5000
#define LG_DRAIN_MS       3000
#define LG_MAX_EMOTES     64u
#define LG_EMOTE_WALL     60u
#define LG_REACTORS       3u
#define LG_PATH_BYTES     1024u
#define LG_POST_CAP       1024u
#define LG_INNER_CAP      1200u
#define LG_ENV_CAP        1536u
#define LG_SKDM_BURST     480u
#define LG_SKDM_PER_SEC   60u
#define LG_INVITE_WAIT_MS 2000
#define LG_PASSWORD       "loadgen-bot-password"

typedef struct {
    char host[NET_MAX_HOST_BYTES + 1];
    uint16_t port;
    uint32_t bots;
    uint32_t channels;
    uint32_t interval_ms;
    uint32_t messages_per_bot;
    char prefix[LG_MAX_PREFIX + 1];
    char invite[PROTO_MAX_NAME_BYTES + 1];
    uint32_t emoji;
    uint32_t emotes;
    char emote_file[LG_PATH_BYTES];
} LgConfig;

typedef struct {
    uint64_t user_id;
    E2eePublicBundle bundle;
} LgPeerKey;

typedef struct {
    uint64_t id;
    uint64_t *members;
    size_t member_count;
    size_t member_cap;
} LgChannel;

typedef struct {
    SkChain chain;
    uint64_t *recipients;
    size_t recipient_count;
    size_t recipient_cap;
} LgSenderKey;

typedef struct {
    Transport *transport;
    char name[PROTO_MAX_NAME_BYTES + 1];
    uint64_t user_id;
    bool is_online;
    bool has_identity;
    bool identity_published;
    E2eeIdentity identity;
    uint64_t channel_ids[LG_MAX_CHANNELS];
    bool has_invited[LG_MAX_CHANNELS];
    LgSenderKey keys[LG_MAX_CHANNELS];
    uint32_t skdm_tokens;
    int64_t skdm_refill_ms;
    uint32_t sent;
    int64_t next_post_ms;
} LgBot;

typedef struct {
    LgConfig config;
    LgBot *bots;
    LgChannel channels[LG_MAX_CHANNELS];
    LgPeerKey *peers;
    size_t peer_count;
    size_t peer_cap;
    uint64_t invite_user_id;
    int64_t created_at_ms;
    uint64_t received;
    uint64_t errors;
    uint8_t *emote_data;
    size_t emote_len;
    uint32_t emotes_sent;
    bool is_emote_in_flight;
} Loadgen;

static void lg_usage(void) {
    fprintf(stderr,
            "Usage: clack_loadgen [--server host:port] [--bots N] [--channels M]\n"
            "                     [--interval-ms T] [--messages K] [--prefix p] [--invite user]\n"
            "  --server       hub address (default 127.0.0.1:7200)\n"
            "  --bots         bot accounts, 1-%u (default 20)\n"
            "  --channels     channels created by the first bot, 1-%u (default 5)\n"
            "  --interval-ms  delay between posts per bot (default 500)\n"
            "  --messages     posts per bot, then exit (default 0 = until Ctrl-C)\n"
            "  --prefix       lowercase name prefix for bots/channels (default: per run)\n"
            "  --invite       also invite this existing user to every channel\n"
            "  --emoji        1: emoji-heavy posts and reactions, 2: emote walls only (default 0)\n"
            "  --emote-file   image registered as custom emotes <prefix>_e0..\n"
            "  --emotes       how many emotes to register from it, 1-64 (default 8)\n",
            LG_MAX_BOTS, LG_MAX_CHANNELS);
}

static bool lg_parse_u32(const char *text, uint32_t min, uint32_t max, uint32_t *out) {
    errno = 0;
    char *end = NULL;
    long value = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < (long)min || value > (long)max) {
        return false;
    }
    *out = (uint32_t)value;
    return true;
}

static bool lg_parse_server(const char *text, LgConfig *config) {
    const char *colon = strrchr(text, ':');
    if (colon == NULL || colon == text || (size_t)(colon - text) > NET_MAX_HOST_BYTES) {
        return false;
    }
    uint32_t port = 0;
    if (!lg_parse_u32(colon + 1, 1, 65535, &port)) {
        return false;
    }
    size_t host_len = (size_t)(colon - text);
    memcpy(config->host, text, host_len);
    config->host[host_len] = '\0';
    config->port = (uint16_t)port;
    return true;
}

static bool lg_set_prefix(const char *text, LgConfig *config) {
    size_t len = strlen(text);
    if (len == 0 || len > LG_MAX_PREFIX || !proto_channel_name_is_valid(str_make(text, len))) {
        return false;
    }
    memcpy(config->prefix, text, len + 1);
    return true;
}

static bool lg_apply_option(const char *flag, const char *value, LgConfig *config) {
    if (strcmp(flag, "--server") == 0)      return lg_parse_server(value, config);
    if (strcmp(flag, "--bots") == 0)        return lg_parse_u32(value, 1, LG_MAX_BOTS, &config->bots);
    if (strcmp(flag, "--channels") == 0)    return lg_parse_u32(value, 1, LG_MAX_CHANNELS, &config->channels);
    if (strcmp(flag, "--interval-ms") == 0) return lg_parse_u32(value, 1, 600000, &config->interval_ms);
    if (strcmp(flag, "--messages") == 0)    return lg_parse_u32(value, 0, 1000000, &config->messages_per_bot);
    if (strcmp(flag, "--prefix") == 0)      return lg_set_prefix(value, config);
    if (strcmp(flag, "--emoji") == 0)       return lg_parse_u32(value, 0, 2, &config->emoji);
    if (strcmp(flag, "--emotes") == 0)      return lg_parse_u32(value, 1, LG_MAX_EMOTES, &config->emotes);
    if (strcmp(flag, "--emote-file") == 0) {
        int n = snprintf(config->emote_file, sizeof(config->emote_file), "%s", value);
        return n > 0 && (size_t)n < sizeof(config->emote_file);
    }
    if (strcmp(flag, "--invite") == 0) {
        size_t len = strlen(value);
        if (!proto_user_name_is_valid(str_make(value, len))) {
            return false;
        }
        memcpy(config->invite, value, len + 1);
        return true;
    }
    return false;
}

static bool lg_parse_args(int argc, char **argv, LgConfig *config) {
    snprintf(config->host, sizeof(config->host), "127.0.0.1");
    config->port = 7200;
    config->bots = 20;
    config->channels = 5;
    config->interval_ms = 500;
    config->emotes = 8;
    snprintf(config->prefix, sizeof(config->prefix), "lg%ld", (long)(time(NULL) % 1000000));
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 >= argc || !lg_apply_option(argv[i], argv[i + 1], config)) {
            fprintf(stderr, "invalid or missing value for %s\n", argv[i]);
            return false;
        }
    }
    return true;
}

static int64_t lg_now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int64_t lg_wall_clock_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void lg_sleep_ms(int ms) {
    struct timespec ts = {0, (long)ms * 1000000L};
    nanosleep(&ts, NULL);
}

static void lg_channel_name(const LgConfig *config, uint32_t index, char *out, size_t cap) {
    snprintf(out, cap, "%s-%u", config->prefix, (unsigned)index);
}

static void lg_send(Loadgen *lg, LgBot *bot, NetCommand *cmd) {
    if (transport_send(bot->transport, cmd) != ERR_OK) {
        net_command_release(cmd);
        lg->errors++;
    }
}

static bool lg_u64_list_has(const uint64_t *items, size_t count, uint64_t value) {
    for (size_t i = 0; i < count; i++) {
        if (items[i] == value) {
            return true;
        }
    }
    return false;
}

static void lg_u64_list_add(uint64_t **items, size_t *count, size_t *cap, uint64_t value) {
    if (value == 0 || lg_u64_list_has(*items, *count, value)) {
        return;
    }
    void *ptr = *items;
    if (grow_reserve(&ptr, cap, *count + 1u, sizeof(uint64_t), LG_MAX_PEERS) != ERR_OK) {
        return;
    }
    *items = ptr;
    (*items)[(*count)++] = value;
}

static void lg_u64_list_remove(uint64_t *items, size_t *count, uint64_t value) {
    for (size_t i = 0; i < *count; i++) {
        if (items[i] == value) {
            items[i] = items[*count - 1u];
            (*count)--;
            return;
        }
    }
}

static const E2eePublicBundle *lg_find_peer(const Loadgen *lg, uint64_t user_id) {
    for (size_t i = 0; i < lg->peer_count; i++) {
        if (lg->peers[i].user_id == user_id) {
            return &lg->peers[i].bundle;
        }
    }
    return NULL;
}

static void lg_upsert_peer(Loadgen *lg, uint64_t user_id, const E2eePublicBundle *bundle) {
    for (size_t i = 0; i < lg->peer_count; i++) {
        if (lg->peers[i].user_id == user_id) {
            lg->peers[i].bundle = *bundle;
            return;
        }
    }
    void *ptr = lg->peers;
    if (grow_reserve(&ptr, &lg->peer_cap, lg->peer_count + 1u, sizeof(LgPeerKey), LG_MAX_PEERS) != ERR_OK) {
        return;
    }
    lg->peers = ptr;
    lg->peers[lg->peer_count++] = (LgPeerKey){.user_id = user_id, .bundle = *bundle};
}

static int32_t lg_find_channel_index(const Loadgen *lg, uint64_t channel_id) {
    for (uint32_t k = 0; k < lg->config.channels; k++) {
        if (lg->channels[k].id == channel_id && channel_id != 0) {
            return (int32_t)k;
        }
    }
    return -1;
}

static void lg_reset_channel_keys(Loadgen *lg, uint32_t k) {
    for (uint32_t i = 0; i < lg->config.bots; i++) {
        sk_chain_wipe(&lg->bots[i].keys[k].chain);
        lg->bots[i].keys[k].recipient_count = 0;
    }
}

static void lg_publish_identity(Loadgen *lg, LgBot *bot) {
    NetCommand cmd = {.type = NET_CMD_PUBLISH_IDENTITY};
    memcpy(cmd.data.publish_identity.ed25519_pk, bot->identity.pub.ed25519_pk, E2EE_ED25519_PK_BYTES);
    memcpy(cmd.data.publish_identity.x25519_pk, bot->identity.pub.x25519_pk, E2EE_X25519_PK_BYTES);
    memcpy(cmd.data.publish_identity.signature, bot->identity.pub.signature, E2EE_SIG_BYTES);
    lg_send(lg, bot, &cmd);
}

static void lg_on_identity_key(Loadgen *lg, const NetEvent *evt) {
    E2eePublicBundle bundle = {0};
    memcpy(bundle.ed25519_pk, evt->data.identity_key.ed25519_pk, E2EE_ED25519_PK_BYTES);
    memcpy(bundle.x25519_pk, evt->data.identity_key.x25519_pk, E2EE_X25519_PK_BYTES);
    memcpy(bundle.signature, evt->data.identity_key.signature, E2EE_SIG_BYTES);
    if (!e2ee_bundle_verify(&bundle)) {
        return;
    }
    uint64_t uid = evt->data.identity_key.user_id;
    lg_upsert_peer(lg, uid, &bundle);
    for (uint32_t i = 0; i < lg->config.bots; i++) {
        LgBot *bot = &lg->bots[i];
        if (bot->user_id == uid && memcmp(&bot->identity.pub, &bundle, sizeof(bundle)) == 0) {
            bot->identity_published = true;
        }
    }
}

static void lg_invite(Loadgen *lg, LgBot *bot, uint64_t channel_id, const char *user) {
    NetCommand cmd = {0};
    cmd.type = NET_CMD_INVITE;
    cmd.data.invite.channel_id = channel_id;
    snprintf(cmd.data.invite.user_name, sizeof(cmd.data.invite.user_name), "%s", user);
    lg_send(lg, bot, &cmd);
}

static void lg_invite_all(Loadgen *lg, uint32_t channel_index) {
    LgBot *owner = &lg->bots[0];
    if (owner->has_invited[channel_index]) {
        return;
    }
    owner->has_invited[channel_index] = true;
    uint64_t channel_id = owner->channel_ids[channel_index];
    for (uint32_t i = 1; i < lg->config.bots; i++) {
        lg_invite(lg, owner, channel_id, lg->bots[i].name);
    }
    if (lg->config.invite[0] != '\0') {
        lg_invite(lg, owner, channel_id, lg->config.invite);
    }
}

static void lg_sync(Loadgen *lg, LgBot *bot, uint64_t channel_id, uint64_t after_id, uint64_t after_reaction_seq) {
    NetCommand cmd = {0};
    cmd.type = NET_CMD_SYNC;
    cmd.data.sync.channel_id = channel_id;
    cmd.data.sync.after_id = after_id;
    cmd.data.sync.after_reaction_seq = after_reaction_seq;
    lg_send(lg, bot, &cmd);
}

static void lg_on_channel(Loadgen *lg, uint32_t bot_index, const NetEvent *evt) {
    lg_sync(lg, &lg->bots[bot_index], evt->data.channel.channel_id, 0, 0);
    char name[PROTO_MAX_NAME_BYTES + 1];
    for (uint32_t k = 0; k < lg->config.channels; k++) {
        lg_channel_name(&lg->config, k, name, sizeof(name));
        if (strcmp(name, evt->data.channel.name) == 0) {
            uint64_t ch_id = evt->data.channel.channel_id;
            lg->bots[bot_index].channel_ids[k] = ch_id;
            lg->channels[k].id = ch_id;
            lg_u64_list_add(&lg->channels[k].members, &lg->channels[k].member_count,
                            &lg->channels[k].member_cap, lg->bots[bot_index].user_id);
            if (bot_index == 0) {
                lg_invite_all(lg, k);
            }
            return;
        }
    }
}

static void lg_on_member(Loadgen *lg, const NetEvent *evt) {
    int32_t k = lg_find_channel_index(lg, evt->data.member.channel_id);
    if (k >= 0) {
        lg_u64_list_add(&lg->channels[k].members, &lg->channels[k].member_count,
                        &lg->channels[k].member_cap, evt->data.member.user_id);
    }
}

static void lg_on_member_left(Loadgen *lg, const NetEvent *evt) {
    int32_t k = lg_find_channel_index(lg, evt->data.member_left.channel_id);
    if (k >= 0) {
        lg_u64_list_remove(lg->channels[k].members, &lg->channels[k].member_count,
                           evt->data.member_left.user_id);
        lg_reset_channel_keys(lg, (uint32_t)k);
    }
}

static void lg_maybe_react(Loadgen *lg, uint32_t bot_index, uint64_t channel_id, uint64_t message_id) {
    if (lg->config.emoji == 0 || bot_index == 0 || bot_index > LG_REACTORS || message_id % 3u != 0) {
        return;
    }
    static const char *const names[] = {"+1", "heart", "joy", "tada", "fire", "eyes"};
    NetCommand cmd = {0};
    cmd.type = NET_CMD_REACT;
    cmd.data.react.channel_id = channel_id;
    cmd.data.react.message_id = message_id;
    snprintf(cmd.data.react.name, sizeof(cmd.data.react.name), "%s", names[(message_id + bot_index) % 6u]);
    cmd.data.react.is_add = true;
    lg_send(lg, &lg->bots[bot_index], &cmd);
}

static void lg_restart_bot(Loadgen *lg, uint32_t index);

static void lg_on_welcome(Loadgen *lg, LgBot *bot, const NetEvent *evt) {
    bot->user_id = evt->data.welcome.user_id;
    bot->is_online = true;
    lg_publish_identity(lg, bot);
}

static void lg_on_user(Loadgen *lg, const NetEvent *evt) {
    if (lg->config.invite[0] != '\0' && strcmp(evt->data.user.name, lg->config.invite) == 0) {
        lg->invite_user_id = evt->data.user.user_id;
    }
}

static void lg_handle_event(Loadgen *lg, uint32_t bot_index, const NetEvent *evt) {
    LgBot *bot = &lg->bots[bot_index];
    switch (evt->type) {
    case NET_EVT_WELCOME:      lg_on_welcome(lg, bot, evt); break;
    case NET_EVT_USER:         lg_on_user(lg, evt); break;
    case NET_EVT_CHANNEL:      lg_on_channel(lg, bot_index, evt); break;
    case NET_EVT_MEMBER:       lg_on_member(lg, evt); break;
    case NET_EVT_MEMBER_LEFT:  lg_on_member_left(lg, evt); break;
    case NET_EVT_IDENTITY_KEY: lg_on_identity_key(lg, evt); break;
    case NET_EVT_MESSAGE:
        lg->received++;
        lg_maybe_react(lg, bot_index, evt->data.message.channel_id, evt->data.message.message_id);
        break;
    case NET_EVT_E2EE_MESSAGE:
        lg->received++;
        lg_maybe_react(lg, bot_index, evt->data.e2ee_message.channel_id, evt->data.e2ee_message.message_id);
        break;
    case NET_EVT_DISCONNECTED: bot->is_online = false; break;
    case NET_EVT_SERVER_ERROR:
        if (evt->data.server_error.code == ERR_NAME_TAKEN && !bot->is_online) {
            lg_restart_bot(lg, bot_index);
            break;
        }
        lg->errors++;
        LOG_WARN("%s: hub refused a request: %s", bot->name, err_str(evt->data.server_error.code));
        break;
    case NET_EVT_SEND_FAILED:  lg->errors++; break;
    case NET_EVT_SYNC_DONE:
        if (evt->data.sync_done.has_more) {
            lg_sync(lg, bot, evt->data.sync_done.channel_id, evt->data.sync_done.up_to_id,
                    evt->data.sync_done.up_to_reaction_seq);
        }
        break;
    case NET_EVT_UPLOAD_DONE:
    case NET_EVT_UPLOAD_FAILED:
        if (bot_index == 0) {
            lg->is_emote_in_flight = false;
        }
        break;
    case NET_EVT_SECURED:
    case NET_EVT_TRANSFER_PROGRESS:
    case NET_EVT_BLOB_FETCHED:
    case NET_EVT_BLOB_FAILED:
    case NET_EVT_EMOTE:
    case NET_EVT_REACTION:
    case NET_EVT_PROFILE:
    case NET_EVT_CALL_RING:
    case NET_EVT_CALL_ANSWERED:
    case NET_EVT_CALL_ENDED:
    case NET_EVT_CALL_STATE:
    case NET_EVT_MESSAGE_ACK:
    case NET_EVT_PIN_UPDATE:
    case NET_EVT_TYPING:
    case NET_EVT_READ_CURSOR:
    case NET_EVT_SENDER_KEY:
    case NET_EVT_WORKSPACE_INFO:
    case NET_EVT_INVITE_LINK:
    case NET_EVT_INVITE_LIST_DONE:
    case NET_EVT_SCHEDULED_ITEM:
    case NET_EVT_SCHEDULED_LIST_DONE:
    case NET_EVT_USER_GROUP:
    case NET_EVT_PASSWORD_CHANGED:
    case NET_EVT_ACCOUNT_DELETED:
    case NET_EVT_TOTP:
    case NET_EVT_TOTP_CHALLENGE:
    case NET_EVT_KEY_BACKUP:
    case NET_EVT_CHANNEL_DIRECTORY:
    case NET_EVT_CHANNEL_LIST_DONE:
    case NET_EVT_CHANNEL_REMOVED:
    case NET_EVT_DOC_OP:
    case NET_EVT_DOC_SYNC_DONE:
    case NET_EVT_BACKFILL_DONE:
    case NET_EVT_BLOB_QUOTA:
    case NET_EVT_HUDDLE_PARTICIPANTS:
    case NET_EVT_HUDDLE_STATE:
    case NET_EVT_HUDDLE_KEY:
    case NET_EVT_ADMIN_RESULT:
    case NET_EVT_ADMIN_USER:
    case NET_EVT_ADMIN_AUDIT:
    case NET_EVT_ADMIN_REPORT:
    case NET_EVT_ADMIN_STATS:
    case NET_EVT_ADMIN_LIST_DONE:
    case NET_EVT_COMMAND:
    case NET_EVT_EPHEMERAL:
    case NET_EVT_BOT_EVENT:
    case NET_EVT_ADMIN_BOT:
    case NET_EVT_ADMIN_WEBHOOK:
    case NET_EVT_ADMIN_DELIVERY:
    case NET_EVT_MODERATION:
    case NET_EVT_SIDEBAR_SYNC:
    case NET_EVT_DEVICE_LINK:
    case NET_EVT_BOOKMARK_SYNC: break;
    }
}

static void lg_drain(Loadgen *lg) {
    for (uint32_t i = 0; i < lg->config.bots; i++) {
        NetEvent evt = {0};
        while (transport_poll_event(lg->bots[i].transport, &evt)) {
            lg_handle_event(lg, i, &evt);
            net_event_release(&evt);
        }
    }
}

static ErrCode lg_connect_bot(Loadgen *lg, LgBot *bot, NetAuthMethod method) {
    NetCredentials creds = {0};
    snprintf(creds.user_name, sizeof(creds.user_name), "%s", bot->name);
    creds.method = method;
    memcpy(creds.password, LG_PASSWORD, sizeof(LG_PASSWORD));
    creds.password_len = sizeof(LG_PASSWORD) - 1u;
    ErrCode err = transport_start(&creds, NULL, NULL, &bot->transport);
    net_credentials_wipe(&creds);
    if (err != ERR_OK) {
        return err;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CONNECT;
    memcpy(cmd.data.connect.host, lg->config.host, sizeof(cmd.data.connect.host));
    cmd.data.connect.port = lg->config.port;
    return transport_send(bot->transport, &cmd);
}

static void lg_restart_bot(Loadgen *lg, uint32_t index) {
    LgBot *bot = &lg->bots[index];
    transport_stop(&bot->transport);
    if (lg_connect_bot(lg, bot, NET_AUTH_LOGIN) != ERR_OK) {
        lg->errors++;
    }
}

static ErrCode lg_start_bot(Loadgen *lg, uint32_t index) {
    LgBot *bot = &lg->bots[index];
    snprintf(bot->name, sizeof(bot->name), "%s-b%u", lg->config.prefix, (unsigned)index);
    ErrCode err = e2ee_identity_generate(&bot->identity);
    if (err != ERR_OK) {
        return err;
    }
    bot->has_identity = true;
    bot->skdm_tokens = LG_SKDM_BURST;
    bot->skdm_refill_ms = lg_now_ms();
    return lg_connect_bot(lg, bot, NET_AUTH_REGISTER);
}

static void lg_load_emote_file(Loadgen *lg) {
    if (lg->config.emote_file[0] == '\0') {
        return;
    }
    FILE *f = fopen(lg->config.emote_file, "rb");
    uint8_t *data = bigbuf_alloc(EMOTE_MAX_BYTES + 1u);
    size_t len = (f != NULL && data != NULL) ? fread(data, 1, EMOTE_MAX_BYTES + 1u, f) : 0u;
    if (f != NULL) {
        fclose(f);
    }
    if (len == 0 || len > EMOTE_MAX_BYTES) {
        LOG_ERROR("emote file missing, empty or over %u bytes", EMOTE_MAX_BYTES);
        bigbuf_free(data);
        return;
    }
    lg->emote_data = data;
    lg->emote_len = len;
}

static void lg_register_next_emote(Loadgen *lg) {
    if (lg->emote_data == NULL || lg->is_emote_in_flight || lg->emotes_sent >= lg->config.emotes) {
        return;
    }
    Attachment att = {0};
    crypto_sha256(bytes_make(lg->emote_data, lg->emote_len), att.sha256);
    att.size = lg->emote_len;
    att.kind = ATTACH_KIND_IMAGE;
    attachment_set_name(&att, str_from_cstr("emote"));
    char name[PROTO_MAX_NAME_BYTES + 1];
    int n = snprintf(name, sizeof(name), "%s_e%u", lg->config.prefix, (unsigned)lg->emotes_sent);
    uint8_t *copy = bigbuf_alloc(lg->emote_len);
    NetCommand cmd = {0};
    lg->emotes_sent++;
    if (n <= 0 || copy == NULL) {
        bigbuf_free(copy);
        return;
    }
    memcpy(copy, lg->emote_data, lg->emote_len);
    if (net_command_make_emote_upload(str_make(name, (size_t)n), &att, &copy, &cmd) == ERR_OK) {
        lg_send(lg, &lg->bots[0], &cmd);
        lg->is_emote_in_flight = true;
    }
    bigbuf_free(copy);
}

static void lg_create_channels(Loadgen *lg) {
    for (uint32_t k = 0; k < lg->config.channels; k++) {
        NetCommand cmd = {0};
        cmd.type = NET_CMD_CREATE_CHANNEL;
        lg_channel_name(&lg->config, k, cmd.data.create_channel.name,
                        sizeof(cmd.data.create_channel.name));
        lg_send(lg, &lg->bots[0], &cmd);
    }
}

static int lg_format_wall(const Loadgen *lg, uint32_t seed, char *out, size_t cap) {
    size_t used = 0;
    for (uint32_t i = 0; i < LG_EMOTE_WALL; i++) {
        unsigned e = (unsigned)((seed + i) % lg->config.emotes);
        int n = snprintf(&out[used], cap - used, ":%s_e%u: ", lg->config.prefix, e);
        if (n <= 0 || (size_t)n >= cap - used) {
            break;
        }
        used += (size_t)n;
    }
    return (int)used;
}

static int lg_format_post(const Loadgen *lg, const LgBot *bot, char *out, size_t cap) {
    unsigned n = (unsigned)bot->sent;
    if (lg->config.emoji == 0) {
        return snprintf(out, cap, "load message %u from %s", n, bot->name);
    }
    uint32_t kind = (lg->config.emoji == 2) ? 0u : n % 4u;
    switch (kind) {
    case 0:
        if (lg->config.emote_file[0] != '\0') {
            return lg_format_wall(lg, n, out, cap);
        }
        return snprintf(out, cap, "emote-free wall %u :fire::fire::fire:", n);
    case 1:
        return snprintf(out, cap,
                        "post %u: family \xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D"
                        "\xF0\x9F\x91\xA7 flags \xF0\x9F\x87\xA7\xF0\x9F\x87\xB7\xF0\x9F\x87\xAF"
                        "\xF0\x9F\x87\xB5 thumbs \xF0\x9F\x91\x8D\xF0\x9F\x8F\xBF\xF0\x9F\x91\x8D"
                        "\xF0\x9F\x8F\xBB :tada: \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D \xD7\xA2\xD7\x95"
                        "\xD7\x9C\xD7\x9D 2026 and \xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7 back to "
                        "English",
                        n);
    case 2:
        return snprintf(out, cap, "\xF0\x9F\x8E\x89\xF0\x9F\x94\xA5\xF0\x9F\x98\x82");
    default:
        return snprintf(out, cap, "load message %u from %s :smile: :%s_e%u: :+1:", n, bot->name,
                        lg->config.prefix, n % lg->config.emotes);
    }
}

static void lg_refill_skdm_tokens(LgBot *bot, int64_t now) {
    if (now <= bot->skdm_refill_ms) {
        return;
    }
    uint64_t add = ((uint64_t)(now - bot->skdm_refill_ms) * LG_SKDM_PER_SEC) / 1000u;
    if (add == 0) {
        return;
    }
    uint64_t total = (uint64_t)bot->skdm_tokens + add;
    bot->skdm_tokens = (total > LG_SKDM_BURST) ? LG_SKDM_BURST : (uint32_t)total;
    bot->skdm_refill_ms = now;
}

static bool lg_send_skdm(Loadgen *lg, LgBot *bot, uint64_t ch_id, const SkChain *chain, uint64_t uid,
                         const E2eePublicBundle *peer) {
    uint8_t sealed[SK_DIST_SEALED_BYTES];
    size_t len = 0;
    ErrCode err = sk_dist_seal(&bot->identity, bot->user_id, peer, uid, ch_id, chain,
                               sealed, sizeof(sealed), &len);
    NetCommand cmd = {0};
    if (err == ERR_OK) {
        err = net_command_make_send_sender_key(ch_id, uid, chain->epoch, bytes_make(sealed, len), &cmd);
    }
    crypto_wipe(sealed, sizeof(sealed));
    if (err != ERR_OK) {
        lg->errors++;
        return false;
    }
    lg_send(lg, bot, &cmd);
    return true;
}

static bool lg_prepare_channel_key(Loadgen *lg, LgBot *bot, uint32_t k, int64_t now) {
    LgSenderKey *sk = &bot->keys[k];
    if (sk->chain.epoch == 0 || sk->chain.iteration == UINT32_MAX) {
        sk_chain_wipe(&sk->chain);
        sk->recipient_count = 0;
        if (sk_chain_generate(&sk->chain) != ERR_OK) {
            lg->errors++;
            return false;
        }
    }
    lg_refill_skdm_tokens(bot, now);
    const LgChannel *ch = &lg->channels[k];
    for (size_t i = 0; i < ch->member_count; i++) {
        uint64_t uid = ch->members[i];
        if (lg_u64_list_has(sk->recipients, sk->recipient_count, uid)) {
            continue;
        }
        const E2eePublicBundle *peer = lg_find_peer(lg, uid);
        if (peer == NULL) {
            continue;
        }
        if (bot->skdm_tokens == 0) {
            return false;
        }
        if (!lg_send_skdm(lg, bot, ch->id, &sk->chain, uid, peer)) {
            return false;
        }
        bot->skdm_tokens--;
        lg_u64_list_add(&sk->recipients, &sk->recipient_count, &sk->recipient_cap, uid);
    }
    return true;
}

static bool lg_invite_ready(const Loadgen *lg, uint32_t k, int64_t now) {
    if (lg->config.invite[0] == '\0' || lg->invite_user_id == 0 ||
        now - lg->created_at_ms >= LG_INVITE_WAIT_MS) {
        return true;
    }
    return lg_u64_list_has(lg->channels[k].members, lg->channels[k].member_count, lg->invite_user_id);
}

static void lg_send_e2ee_post(Loadgen *lg, LgBot *bot, uint32_t k, StrSlice text) {
    uint8_t inner[LG_INNER_CAP];
    uint8_t env[LG_ENV_CAP];
    size_t inner_len = 0;
    size_t env_len = 0;
    E2eePayloadInput in = {.kind = E2EE_MSG_POST, .text = text};
    ErrCode err = e2ee_payload_encode_v2(&in, inner, sizeof(inner), &inner_len);
    if (err == ERR_OK) {
        err = sk_group_seal_v2(&bot->identity, &bot->keys[k].chain, bot->channel_ids[k], bot->user_id,
                               (uint64_t)bot->sent + 1u, lg_wall_clock_ms(), E2EE_MSG_POST, 0u,
                               bytes_make(inner, inner_len), env, sizeof(env), &env_len);
    }
    crypto_wipe(inner, sizeof(inner));
    NetCommand cmd = {0};
    if (err == ERR_OK) {
        err = net_command_make_send_e2ee_ex(bot->channel_ids[k], 0u, PROTO_MSG_POST, 0u, 0u, false,
                                            bytes_make(env, env_len), &cmd);
    }
    if (err == ERR_OK) {
        lg_send(lg, bot, &cmd);
    } else {
        lg->errors++;
    }
}

static bool lg_post(Loadgen *lg, uint32_t bot_index, int64_t now) {
    LgBot *bot = &lg->bots[bot_index];
    uint32_t limit = lg->config.messages_per_bot;
    if (limit > 0 && bot->sent >= limit) {
        return true;
    }
    if (!bot->is_online || now < bot->next_post_ms) {
        return false;
    }
    uint32_t k = (bot->sent + bot_index) % lg->config.channels;
    if (bot->channel_ids[k] == 0 || !lg_invite_ready(lg, k, now) || !lg_prepare_channel_key(lg, bot, k, now)) {
        return false;
    }
    char text[LG_POST_CAP];
    int len = lg_format_post(lg, bot, text, sizeof(text));
    if (len > 0) {
        size_t n = ((size_t)len < sizeof(text)) ? (size_t)len : sizeof(text) - 1u;
        lg_send_e2ee_post(lg, bot, k, str_make(text, n));
    }
    bot->sent++;
    bot->next_post_ms = now + lg->config.interval_ms;
    return false;
}

static bool lg_all_ready(const Loadgen *lg) {
    for (uint32_t i = 0; i < lg->config.bots; i++) {
        if (!lg->bots[i].is_online || !lg->bots[i].identity_published) {
            return false;
        }
    }
    return true;
}

static uint64_t lg_total_sent(const Loadgen *lg) {
    uint64_t total = 0;
    for (uint32_t i = 0; i < lg->config.bots; i++) {
        total += lg->bots[i].sent;
    }
    return total;
}

static void lg_run(Loadgen *lg) {
    bool has_created = false;
    int64_t next_report = lg_now_ms() + LG_REPORT_MS;
    int64_t done_at = 0;
    for (;;) {
        lg_drain(lg);
        int64_t now = lg_now_ms();
        if (!has_created && lg_all_ready(lg)) {
            lg_create_channels(lg);
            lg->created_at_ms = now;
            has_created = true;
        }
        if (has_created) {
            lg_register_next_emote(lg);
        }
        bool is_done = has_created && (lg->emote_data == NULL || lg->emotes_sent >= lg->config.emotes);
        for (uint32_t i = 0; i < lg->config.bots && has_created; i++) {
            is_done = lg_post(lg, i, now) && is_done;
        }
        if (now >= next_report) {
            LOG_INFO("sent %llu, received %llu deliveries, errors %llu",
                     (unsigned long long)lg_total_sent(lg), (unsigned long long)lg->received,
                     (unsigned long long)lg->errors);
            next_report = now + LG_REPORT_MS;
        }
        if (is_done && done_at == 0) {
            done_at = now + LG_DRAIN_MS;
        }
        if (done_at != 0 && now >= done_at) {
            return;
        }
        lg_sleep_ms(LG_POLL_MS);
    }
}

static void lg_cleanup(Loadgen *lg) {
    for (uint32_t i = 0; lg->bots != NULL && i < lg->config.bots; i++) {
        transport_stop(&lg->bots[i].transport);
        for (uint32_t k = 0; k < LG_MAX_CHANNELS; k++) {
            sk_chain_wipe(&lg->bots[i].keys[k].chain);
            free(lg->bots[i].keys[k].recipients);
            lg->bots[i].keys[k].recipients = NULL;
        }
        if (lg->bots[i].has_identity) {
            e2ee_identity_wipe(&lg->bots[i].identity);
        }
    }
    free(lg->bots);
    lg->bots = NULL;
    for (uint32_t k = 0; k < LG_MAX_CHANNELS; k++) {
        free(lg->channels[k].members);
        lg->channels[k].members = NULL;
    }
    free(lg->peers);
    lg->peers = NULL;
    bigbuf_free(lg->emote_data);
    lg->emote_data = NULL;
}

int main(int argc, char **argv) {
    Loadgen lg = {0};
    if (!lg_parse_args(argc, argv, &lg.config)) {
        lg_usage();
        return 2;
    }
    if (crypto_init() != ERR_OK) {
        return 1;
    }
    lg.bots = calloc(lg.config.bots, sizeof(LgBot));
    if (lg.bots == NULL) {
        return 1;
    }
    LOG_INFO("%u bots, %u channels, prefix '%s', posting every %u ms", (unsigned)lg.config.bots,
             (unsigned)lg.config.channels, lg.config.prefix, (unsigned)lg.config.interval_ms);
    lg_load_emote_file(&lg);
    ErrCode err = ERR_OK;
    for (uint32_t i = 0; i < lg.config.bots && err == ERR_OK; i++) {
        err = lg_start_bot(&lg, i);
    }
    if (err == ERR_OK) {
        lg_run(&lg);
        LOG_INFO("finished: sent %llu, received %llu deliveries, errors %llu",
                 (unsigned long long)lg_total_sent(&lg), (unsigned long long)lg.received,
                 (unsigned long long)lg.errors);
    } else {
        LOG_ERROR("could not start bots: %s", err_str(err));
    }
    lg_cleanup(&lg);
    return (err == ERR_OK) ? 0 : 1;
}
