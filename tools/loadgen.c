// clack_loadgen: mock clients for load-testing a hub with a real UI attached.
//
// Starts N bot accounts. The first bot creates M channels and invites every
// other bot (and optionally a human user via --invite); then every bot posts
// to the channels round-robin at a fixed interval. Watch the result in the
// real client, e.g. with --bench-frames to measure FPS under load.
//
// --emoji 1 makes the posts emoji-heavy (ZWJ families, flags, skin tones,
// right-to-left text, emoji-only "jumbo" posts, walls of custom emotes) and
// makes a few bots react. --emote-file registers that image as --emotes
// custom emotes named <prefix>_e0.. (Part 4 rendering benchmark).
//
// The hub's default rate limits are for humans; start the hub with higher
// limits for load tests, e.g. --rate-burst 1000 --rate-per-sec 1000
// --register-burst 1000 --register-per-sec 1000.
//
// Bots create their accounts (password LG_PASSWORD) on first use and sign in
// with it on later runs with the same --prefix.

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/bigbuf.h"
#include "core/emoji_data.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "net/transport.h"

#define LG_MAX_BOTS     200u
#define LG_MAX_CHANNELS 32u
#define LG_MAX_PREFIX   16u
#define LG_POLL_MS      2
#define LG_REPORT_MS    5000
#define LG_DRAIN_MS     3000  // Keep receiving this long after the last post.
#define LG_MAX_EMOTES   64u
#define LG_EMOTE_WALL   60u   // Emotes in one "wall" post.
#define LG_REACTORS     3u    // Bots 1..3 react (bounded volume).
#define LG_PATH_BYTES   1024u
// Bots are throwaway test accounts; never reuse this on a real hub.
#define LG_PASSWORD     "loadgen-bot-password"

typedef struct {
    char host[NET_MAX_HOST_BYTES + 1];
    uint16_t port;
    uint32_t bots;
    uint32_t channels;
    uint32_t interval_ms;
    uint32_t messages_per_bot;  // 0 = until interrupted.
    char prefix[LG_MAX_PREFIX + 1];
    char invite[PROTO_MAX_NAME_BYTES + 1];  // Optional human to invite.
    uint32_t emoji;   // 1: emoji-heavy posts and reactions.
    uint32_t emotes;  // Custom emotes to register from emote_file.
    char emote_file[LG_PATH_BYTES];
} LgConfig;

typedef struct {
    Transport *transport;
    char name[PROTO_MAX_NAME_BYTES + 1];
    bool is_online;
    uint64_t channel_ids[LG_MAX_CHANNELS];  // By channel index; 0 = not a member yet.
    bool has_invited[LG_MAX_CHANNELS];      // Bot 0 only.
    uint32_t sent;
    int64_t next_post_ms;
} LgBot;

typedef struct {
    LgConfig config;
    LgBot *bots;
    uint64_t received;
    uint64_t errors;
    // Emote registration: one upload at a time (the transport bounds
    // concurrent uploads per connection).
    uint8_t *emote_data;
    size_t emote_len;
    uint32_t emotes_sent;
    bool is_emote_in_flight;
} Loadgen;

// ===========================================================================
// Arguments
// ===========================================================================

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

// The prefix is used in both user and channel names, so it must satisfy the
// stricter (channel) alphabet and leave room for "-b199" / "-31".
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
    // A fresh prefix per run: bot accounts are registered by name, and a
    // previous run's names are protected by tokens this process never saw.
    snprintf(config->prefix, sizeof(config->prefix), "lg%ld", (long)(time(NULL) % 1000000));
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 >= argc || !lg_apply_option(argv[i], argv[i + 1], config)) {
            fprintf(stderr, "invalid or missing value for %s\n", argv[i]);
            return false;
        }
    }
    return true;
}

// ===========================================================================
// Bots
// ===========================================================================

static int64_t lg_now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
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

static void lg_invite(Loadgen *lg, LgBot *bot, uint64_t channel_id, const char *user) {
    NetCommand cmd = {0};
    cmd.type = NET_CMD_INVITE;
    cmd.data.invite.channel_id = channel_id;
    snprintf(cmd.data.invite.user_name, sizeof(cmd.data.invite.user_name), "%s", user);
    lg_send(lg, bot, &cmd);
}

// Bot 0 invites everyone the first time it sees each of its channels.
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

// The hub only streams a channel's live messages to a connection after that
// connection has synced it, exactly like the real client does.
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
            lg->bots[bot_index].channel_ids[k] = evt->data.channel.channel_id;
            if (bot_index == 0) {
                lg_invite_all(lg, k);
            }
            return;
        }
    }
}

// A few bots react to every third message, toggling now and then.
static void lg_maybe_react(Loadgen *lg, uint32_t bot_index, const NetEvent *evt) {
    uint64_t id = evt->data.message.message_id;
    if (lg->config.emoji == 0 || bot_index == 0 || bot_index > LG_REACTORS || id % 3u != 0) {
        return;
    }
    static const char *const names[] = {"+1", "heart", "joy", "tada", "fire", "eyes"};
    NetCommand cmd = {0};
    cmd.type = NET_CMD_REACT;
    cmd.data.react.channel_id = evt->data.message.channel_id;
    cmd.data.react.message_id = id;
    snprintf(cmd.data.react.name, sizeof(cmd.data.react.name), "%s", names[(id + bot_index) % 6u]);
    cmd.data.react.is_add = true;
    lg_send(lg, &lg->bots[bot_index], &cmd);
}

static void lg_restart_bot(Loadgen *lg, uint32_t index);

static void lg_handle_event(Loadgen *lg, uint32_t bot_index, const NetEvent *evt) {
    LgBot *bot = &lg->bots[bot_index];
    switch (evt->type) {
    case NET_EVT_WELCOME:      bot->is_online = true; break;
    case NET_EVT_CHANNEL:      lg_on_channel(lg, bot_index, evt); break;
    case NET_EVT_MESSAGE:
        lg->received++;
        lg_maybe_react(lg, bot_index, evt);
        break;
    case NET_EVT_DISCONNECTED: bot->is_online = false; break;
    case NET_EVT_SERVER_ERROR:
        if (evt->data.server_error.code == ERR_NAME_TAKEN && !bot->is_online) {
            lg_restart_bot(lg, bot_index);  // Created on an earlier run: sign in instead.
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
    case NET_EVT_SECURED:
    case NET_EVT_USER:
    case NET_EVT_MEMBER:
    case NET_EVT_TRANSFER_PROGRESS:
    case NET_EVT_UPLOAD_DONE:
    case NET_EVT_UPLOAD_FAILED:
        if (bot_index == 0) {
            lg->is_emote_in_flight = false;
        }
        break;
    case NET_EVT_BLOB_FETCHED:
    case NET_EVT_BLOB_FAILED:  break;  // Bots never transfer files.
    case NET_EVT_EMOTE:
    case NET_EVT_REACTION:
    case NET_EVT_PROFILE:
    case NET_EVT_CALL_RING:
    case NET_EVT_CALL_ANSWERED:
    case NET_EVT_CALL_ENDED:
    case NET_EVT_CALL_STATE:
    case NET_EVT_MESSAGE_ACK:
    case NET_EVT_IDENTITY_KEY:
    case NET_EVT_E2EE_MESSAGE:
    case NET_EVT_MEMBER_LEFT:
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
    return lg_connect_bot(lg, bot, NET_AUTH_REGISTER);
}

// Reads the emote image once; it is uploaded under every name.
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

// Bot 0 registers the next emote once the previous upload settled.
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
    bigbuf_free(copy);  // NULL once moved into the command.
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

// "Wall" of LG_EMOTE_WALL custom emotes, cycling through the registered ones.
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
        // ZWJ family, flags, skin tones, then Hebrew and Arabic with digits.
        return snprintf(out, cap,
                        "post %u: family \xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D"
                        "\xF0\x9F\x91\xA7 flags \xF0\x9F\x87\xA7\xF0\x9F\x87\xB7\xF0\x9F\x87\xAF"
                        "\xF0\x9F\x87\xB5 thumbs \xF0\x9F\x91\x8D\xF0\x9F\x8F\xBF\xF0\x9F\x91\x8D"
                        "\xF0\x9F\x8F\xBB :tada: \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D \xD7\xA2\xD7\x95"
                        "\xD7\x9C\xD7\x9D 2026 and \xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7 back to "
                        "English",
                        n);
    case 2:
        return snprintf(out, cap, "\xF0\x9F\x8E\x89\xF0\x9F\x94\xA5\xF0\x9F\x98\x82");  // Jumbo.
    default:
        return snprintf(out, cap, "load message %u from %s :smile: :%s_e%u: :+1:", n, bot->name,
                        lg->config.prefix, n % lg->config.emotes);
    }
}

// Posts from one bot if its interval has elapsed. Returns true if it is done.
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
    if (bot->channel_ids[k] == 0) {
        return false;  // Not invited yet.
    }
    char text[1024];
    int len = lg_format_post(lg, bot, text, sizeof(text));
    NetCommand cmd = {0};
    if (len > 0 && net_command_make_send_text(bot->channel_ids[k], str_make(text, (size_t)len), &cmd) == ERR_OK) {
        lg_send(lg, bot, &cmd);
    }
    bot->sent++;
    bot->next_post_ms = now + lg->config.interval_ms;
    return false;
}

static bool lg_all_online(const Loadgen *lg) {
    for (uint32_t i = 0; i < lg->config.bots; i++) {
        if (!lg->bots[i].is_online) {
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
        // Invites only succeed once every bot account exists.
        if (!has_created && lg_all_online(lg)) {
            lg_create_channels(lg);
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
    for (uint32_t i = 0; i < lg.config.bots; i++) {
        transport_stop(&lg.bots[i].transport);
    }
    free(lg.bots);
    lg.bots = NULL;
    bigbuf_free(lg.emote_data);
    lg.emote_data = NULL;
    return (err == ERR_OK) ? 0 : 1;
}
