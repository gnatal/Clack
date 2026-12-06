// Integration tests: a real hub on localhost with real client transports.
//
//   * Session tokens: first login issues one; reclaiming a name requires it.
//   * Authorization: non-members cannot post, sync or invite.
//   * Load: 50 concurrent clients posting to 5 channels; every client must see
//     every channel in the same, strictly increasing order with no gaps.
//   * Backfill: a client offline for a while gets exactly the missed messages
//     on reconnect, with no duplicates. Set CLACK_BACKFILL_GAP_S=60 to run
//     the full 60-second scenario from the plan (default: 1 s).
//   * Rate limiting, presence, and hostile raw-socket clients.

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "hub.h"
#include "net/link.h"
#include "net/transport.h"
#include "test_util.h"

#define WAIT_TIMEOUT_MS   60000
#define MAX_TRACKED       8u
#define LOAD_CLIENTS      50u
#define LOAD_CHANNELS     5u
#define LOAD_PER_CHANNEL  10u   // Messages each client posts to each channel.
#define BACKFILL_MESSAGES 600u  // More than two SYNC pages.

// ===========================================================================
// Hub runner
// ===========================================================================

typedef struct {
    Hub *hub;
    pthread_t thread;
    uint16_t port;
} HubRunner;

static void *hub_thread_main(void *arg) {
    hub_run(arg);
    return NULL;
}

static bool runner_start(HubRunner *r, uint32_t burst, uint32_t per_second) {
    HubConfig config = {0};
    config.port = 0;
    config.is_loopback_only = true;
    config.db_path = ":memory:";
    config.user_rate.burst = burst;
    config.user_rate.per_second = per_second;
    if (hub_create(&config, &r->hub) != ERR_OK) {
        return false;
    }
    r->port = hub_port(r->hub);
    return pthread_create(&r->thread, NULL, hub_thread_main, r->hub) == 0;
}

static void runner_stop(HubRunner *r) {
    hub_request_stop(r->hub);
    pthread_join(r->thread, NULL);
    hub_destroy(&r->hub);
}

// ===========================================================================
// Client harness (mirrors the app's sync/dedupe rules)
// ===========================================================================

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    uint64_t last_id;   // Dedupe watermark: ids <= this are duplicates.
    bool is_syncing;
    bool is_synced;
    uint32_t received;
    uint32_t duplicates;
    uint64_t order_hash;  // Fingerprint of the id sequence.
} Tracked;

typedef struct {
    Transport *transport;
    char name[PROTO_MAX_NAME_BYTES + 1];
    uint64_t user_id;
    bool has_token;
    uint8_t token[PROTO_TOKEN_BYTES];
    Tracked channels[MAX_TRACKED];
    size_t channel_count;
    uint32_t error_count;
    ErrCode last_error;
    uint32_t rate_limited;
    uint32_t disconnects;
    bool last_will_retry;
    uint64_t watch_user_id;  // Presence of this user is tracked below.
    int watch_online;        // -1 unknown, 0 offline, 1 online.
} Client;

static int64_t now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void sleep_ms(long ms) {
    struct timespec ts = {.tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

static void client_command(Client *c, NetCommand *cmd) {
    // A full command queue is back-pressure, not an error: retry.
    while (transport_send(c->transport, cmd) == ERR_QUEUE_FULL) {
        sleep_ms(1);
    }
}

static Tracked *client_channel(Client *c, uint64_t id) {
    for (size_t i = 0; i < c->channel_count; i++) {
        if (c->channels[i].id == id) {
            return &c->channels[i];
        }
    }
    return NULL;
}

static Tracked *client_channel_named(Client *c, const char *name) {
    for (size_t i = 0; i < c->channel_count; i++) {
        if (strcmp(c->channels[i].name, name) == 0) {
            return &c->channels[i];
        }
    }
    return NULL;
}

static void client_sync(Client *c, Tracked *ch, uint64_t after_id) {
    NetCommand cmd = {0};
    cmd.type = NET_CMD_SYNC;
    cmd.data.sync.channel_id = ch->id;
    cmd.data.sync.after_id = after_id;
    ch->is_syncing = true;
    client_command(c, &cmd);
}

static void client_on_channel(Client *c, const NetEvent *evt) {
    Tracked *ch = client_channel(c, evt->data.channel.channel_id);
    if (ch == NULL && c->channel_count < MAX_TRACKED) {
        ch = &c->channels[c->channel_count++];
        ch->id = evt->data.channel.channel_id;
        memcpy(ch->name, evt->data.channel.name, sizeof(ch->name));
    }
    // At most one sync in flight per channel (same rule as the app).
    if (ch != NULL && !ch->is_syncing) {
        client_sync(c, ch, ch->last_id);
    }
}

static void client_on_message(Client *c, const NetEvent *evt) {
    Tracked *ch = client_channel(c, evt->data.message.channel_id);
    if (ch == NULL) {
        return;
    }
    uint64_t id = evt->data.message.message_id;
    if (id <= ch->last_id) {
        ch->duplicates++;
        return;
    }
    ch->last_id = id;
    ch->received++;
    ch->order_hash = (ch->order_hash ^ id) * 1099511628211ull;  // FNV-1a step.
}

static void client_on_sync_done(Client *c, const NetEvent *evt) {
    Tracked *ch = client_channel(c, evt->data.sync_done.channel_id);
    if (ch == NULL) {
        return;
    }
    if (evt->data.sync_done.has_more) {
        client_sync(c, ch, evt->data.sync_done.up_to_id);
    } else {
        ch->is_syncing = false;
        ch->is_synced = true;
    }
}

static void client_on_disconnect(Client *c, const NetEvent *evt) {
    c->disconnects++;
    c->last_will_retry = evt->data.disconnected.will_retry;
    for (size_t i = 0; i < c->channel_count; i++) {
        c->channels[i].is_syncing = false;
        c->channels[i].is_synced = false;
    }
}

static void client_on_event(Client *c, const NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_WELCOME:
        c->user_id = evt->data.welcome.user_id;
        if (evt->data.welcome.has_new_token) {
            memcpy(c->token, evt->data.welcome.token, sizeof(c->token));
            c->has_token = true;
        }
        break;
    case NET_EVT_USER:
        if (evt->data.user.user_id == c->watch_user_id) {
            c->watch_online = evt->data.user.is_online ? 1 : 0;
        }
        break;
    case NET_EVT_CHANNEL:      client_on_channel(c, evt); break;
    case NET_EVT_MESSAGE:      client_on_message(c, evt); break;
    case NET_EVT_SYNC_DONE:    client_on_sync_done(c, evt); break;
    case NET_EVT_DISCONNECTED: client_on_disconnect(c, evt); break;
    case NET_EVT_SERVER_ERROR:
        c->error_count++;
        c->last_error = evt->data.server_error.code;
        c->rate_limited += (evt->data.server_error.code == ERR_RATE_LIMITED) ? 1u : 0u;
        break;
    case NET_EVT_SECURED:
    case NET_EVT_MEMBER:
    case NET_EVT_SEND_FAILED:
        break;
    }
}

static void client_pump(Client *c) {
    NetEvent evt = {0};
    while (c->transport != NULL && transport_poll_event(c->transport, &evt)) {
        client_on_event(c, &evt);
        net_event_release(&evt);
    }
}

static void client_connect(Client *c, uint16_t port) {
    const uint8_t *token = c->has_token ? c->token : NULL;
    CHECK(transport_start(str_from_cstr(c->name), token, NULL, NULL, &c->transport) == ERR_OK);
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CONNECT;
    snprintf(cmd.data.connect.host, sizeof(cmd.data.connect.host), "127.0.0.1");
    cmd.data.connect.port = port;
    client_command(c, &cmd);
}

static void client_init(Client *c, const char *name) {
    memset(c, 0, sizeof(*c));
    snprintf(c->name, sizeof(c->name), "%s", name);
    c->watch_online = -1;
}

static void client_stop(Client *c) {
    transport_stop(&c->transport);
}

static void client_send(Client *c, uint64_t channel_id, const char *text) {
    NetCommand cmd = {0};
    CHECK(net_command_make_send_text(channel_id, str_from_cstr(text), &cmd) == ERR_OK);
    client_command(c, &cmd);
}

static void client_create_channel(Client *c, const char *name) {
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CREATE_CHANNEL;
    snprintf(cmd.data.create_channel.name, sizeof(cmd.data.create_channel.name), "%s", name);
    client_command(c, &cmd);
}

static void client_invite(Client *c, uint64_t channel_id, const char *user) {
    NetCommand cmd = {0};
    cmd.type = NET_CMD_INVITE;
    cmd.data.invite.channel_id = channel_id;
    snprintf(cmd.data.invite.user_name, sizeof(cmd.data.invite.user_name), "%s", user);
    client_command(c, &cmd);
}

// Pumps every client until cond() holds or the timeout expires.
typedef bool (*Cond)(Client *clients, size_t count, const void *arg);

static bool wait_for(Client *clients, size_t count, Cond cond, const void *arg) {
    int64_t deadline = now_ms() + WAIT_TIMEOUT_MS;
    while (now_ms() < deadline) {
        for (size_t i = 0; i < count; i++) {
            client_pump(&clients[i]);
        }
        if (cond(clients, count, arg)) {
            return true;
        }
        sleep_ms(1);
    }
    return false;
}

static bool cond_all_welcomed(Client *cs, size_t n, const void *arg) {
    (void)arg;
    for (size_t i = 0; i < n; i++) {
        if (cs[i].user_id == 0) {
            return false;
        }
    }
    return true;
}

// arg: const size_t * = channels every client must have, all synced.
static bool cond_all_synced(Client *cs, size_t n, const void *arg) {
    size_t want = *(const size_t *)arg;
    for (size_t i = 0; i < n; i++) {
        if (cs[i].channel_count < want) {
            return false;
        }
        for (size_t k = 0; k < cs[i].channel_count; k++) {
            if (!cs[i].channels[k].is_synced) {
                return false;
            }
        }
    }
    return true;
}

static bool cond_error_count(Client *cs, size_t n, const void *arg) {
    (void)n;
    return cs[0].error_count >= *(const uint32_t *)arg;
}

static bool cond_disconnected(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    return cs[0].disconnects > 0;
}

// ===========================================================================
// Tests
// ===========================================================================

static void test_tokens_protect_names(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client alice = {0};
    client_init(&alice, "alice");
    client_connect(&alice, hub.port);
    CHECK(wait_for(&alice, 1, cond_all_welcomed, NULL));
    CHECK(alice.has_token);  // First login: server issued a token.
    client_stop(&alice);

    Client thief = {0};  // Same name, no token.
    client_init(&thief, "alice");
    client_connect(&thief, hub.port);
    CHECK(wait_for(&thief, 1, cond_disconnected, NULL));
    CHECK(thief.last_error == ERR_NAME_TAKEN && !thief.last_will_retry && thief.user_id == 0);
    client_stop(&thief);

    Client forger = {0};  // Same name, wrong token.
    client_init(&forger, "alice");
    forger.has_token = true;
    memset(forger.token, 0x5A, sizeof(forger.token));
    client_connect(&forger, hub.port);
    CHECK(wait_for(&forger, 1, cond_disconnected, NULL));
    CHECK(forger.last_error == ERR_AUTH_FAILED && forger.user_id == 0);
    client_stop(&forger);
    runner_stop(&hub);
}

// Full reclaim flow on a fresh hub, keeping the token in one Client struct.
static void test_token_reclaims_identity(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client alice = {0};
    client_init(&alice, "alice");
    client_connect(&alice, hub.port);
    CHECK(wait_for(&alice, 1, cond_all_welcomed, NULL));
    uint64_t first_id = alice.user_id;
    client_stop(&alice);

    alice.user_id = 0;
    client_connect(&alice, hub.port);  // has_token is still set.
    CHECK(wait_for(&alice, 1, cond_all_welcomed, NULL));
    CHECK(alice.user_id == first_id);
    client_stop(&alice);
    runner_stop(&hub);
}

static bool cond_bob_in_secret(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    Tracked *ch = client_channel_named(&cs[1], "secret");
    return ch != NULL && ch->is_synced;
}

static bool cond_owner_has(Client *cs, size_t n, const void *arg) {
    (void)n;
    return client_channel_named(&cs[0], arg) != NULL;
}

static bool cond_secret_received(Client *cs, size_t n, const void *arg) {
    (void)n;
    Tracked *ch = client_channel_named(&cs[0], "secret");
    return ch != NULL && ch->received >= *(const uint32_t *)arg;
}

static void test_membership_is_enforced_server_side(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client cs[2];
    client_init(&cs[0], "alice");
    client_init(&cs[1], "bob");
    client_connect(&cs[0], hub.port);
    client_connect(&cs[1], hub.port);
    CHECK(wait_for(cs, 2, cond_all_welcomed, NULL));
    client_create_channel(&cs[0], "secret");
    CHECK(wait_for(cs, 2, cond_owner_has, "secret"));
    uint64_t secret = client_channel_named(&cs[0], "secret")->id;
    client_send(&cs[0], secret, "for members only");

    // Bob is not a member: every channel operation is refused.
    client_send(&cs[1], secret, "let me in");
    client_invite(&cs[1], secret, "bob");
    NetCommand sync = {0};
    sync.type = NET_CMD_SYNC;
    sync.data.sync.channel_id = secret;
    client_command(&cs[1], &sync);
    uint32_t three = 3;
    CHECK(wait_for(&cs[1], 1, cond_error_count, &three));
    CHECK(cs[1].last_error == ERR_FORBIDDEN && cs[1].error_count == 3);
    CHECK(client_channel_named(&cs[1], "secret") == NULL);

    // After an invite he receives the channel and its history.
    client_invite(&cs[0], secret, "bob");
    CHECK(wait_for(cs, 2, cond_bob_in_secret, NULL));
    CHECK(client_channel_named(&cs[1], "secret")->received == 1);
    client_send(&cs[1], secret, "thanks");
    uint32_t two = 2;
    CHECK(wait_for(cs, 2, cond_secret_received, &two));
    client_stop(&cs[0]);
    client_stop(&cs[1]);
    runner_stop(&hub);
}

static bool cond_load_done(Client *cs, size_t n, const void *arg) {
    (void)arg;
    for (size_t i = 0; i < n; i++) {
        for (size_t k = 0; k < cs[i].channel_count; k++) {
            if (strncmp(cs[i].channels[k].name, "load-", 5) == 0 &&
                cs[i].channels[k].received < LOAD_CLIENTS * LOAD_PER_CHANNEL) {
                return false;
            }
        }
    }
    return true;
}

static void load_setup_channels(Client *cs, uint16_t port) {
    char name[PROTO_MAX_NAME_BYTES + 1];
    for (size_t i = 0; i < LOAD_CLIENTS; i++) {
        snprintf(name, sizeof(name), "user%02zu", i);
        client_init(&cs[i], name);
        client_connect(&cs[i], port);
    }
    CHECK(wait_for(cs, LOAD_CLIENTS, cond_all_welcomed, NULL));
    for (size_t k = 0; k < LOAD_CHANNELS; k++) {
        snprintf(name, sizeof(name), "load-%zu", k);
        client_create_channel(&cs[0], name);
        CHECK(wait_for(cs, 1, cond_owner_has, name));
        uint64_t id = client_channel_named(&cs[0], name)->id;
        for (size_t i = 1; i < LOAD_CLIENTS; i++) {
            client_invite(&cs[0], id, cs[i].name);
        }
    }
    size_t want = 1 + LOAD_CHANNELS;  // #general + the load channels.
    CHECK(wait_for(cs, LOAD_CLIENTS, cond_all_synced, &want));
}

static void load_check_identical_order(Client *cs) {
    for (size_t k = 0; k < LOAD_CHANNELS; k++) {
        char name[16];
        snprintf(name, sizeof(name), "load-%zu", k);
        Tracked *ref = client_channel_named(&cs[0], name);
        CHECK(ref != NULL && ref->received == LOAD_CLIENTS * LOAD_PER_CHANNEL);
        for (size_t i = 0; i < LOAD_CLIENTS && ref != NULL; i++) {
            Tracked *ch = client_channel_named(&cs[i], name);
            CHECK(ch != NULL && ch->received == ref->received && ch->duplicates == 0);
            CHECK(ch != NULL && ch->order_hash == ref->order_hash && ch->last_id == ref->last_id);
        }
    }
}

static void test_fifty_clients_five_channels(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 1000000, 1000000));
    static Client cs[LOAD_CLIENTS];
    load_setup_channels(cs, hub.port);

    uint64_t ids[LOAD_CHANNELS];
    for (size_t k = 0; k < LOAD_CHANNELS; k++) {
        char name[16];
        snprintf(name, sizeof(name), "load-%zu", k);
        ids[k] = client_channel_named(&cs[0], name)->id;
    }
    int64_t start = now_ms();
    char text[64];
    for (uint32_t round = 0; round < LOAD_PER_CHANNEL; round++) {
        for (size_t i = 0; i < LOAD_CLIENTS; i++) {
            for (size_t k = 0; k < LOAD_CHANNELS; k++) {
                snprintf(text, sizeof(text), "%s round %u", cs[i].name, (unsigned)round);
                client_send(&cs[i], ids[k], text);
            }
        }
        for (size_t i = 0; i < LOAD_CLIENTS; i++) {
            client_pump(&cs[i]);  // Keep event queues moving while posting.
        }
    }
    CHECK(wait_for(cs, LOAD_CLIENTS, cond_load_done, NULL));
    uint32_t total = LOAD_CLIENTS * LOAD_CHANNELS * LOAD_PER_CHANNEL;
    fprintf(stderr, "    %u posts fanned out to %u clients (%u deliveries) in %lld ms\n",
            (unsigned)total, (unsigned)LOAD_CLIENTS, (unsigned)(total * LOAD_CLIENTS),
            (long long)(now_ms() - start));
    load_check_identical_order(cs);
    for (size_t i = 0; i < LOAD_CLIENTS; i++) {
        CHECK(cs[i].error_count == 0);
        client_stop(&cs[i]);
    }
    runner_stop(&hub);
}

static bool cond_general_count(Client *cs, size_t n, const void *arg) {
    (void)n;
    Tracked *ch = client_channel_named(&cs[0], "general");
    return ch != NULL && ch->is_synced && ch->received >= *(const uint32_t *)arg;
}

static long backfill_gap_ms(void) {
    const char *env = getenv("CLACK_BACKFILL_GAP_S");
    if (env == NULL) {
        return 1000;
    }
    char *end = NULL;
    long seconds = strtol(env, &end, 10);
    return (end != env && *end == '\0' && seconds >= 0 && seconds <= 3600) ? seconds * 1000 : 1000;
}

static void test_offline_client_backfills_without_duplicates(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 1000000, 1000000));
    Client alice = {0};
    Client bob = {0};
    client_init(&alice, "alice");
    client_init(&bob, "bob");
    client_connect(&alice, hub.port);
    client_connect(&bob, hub.port);
    size_t one = 1;
    CHECK(wait_for(&alice, 1, cond_all_welcomed, NULL));
    CHECK(wait_for(&bob, 1, cond_all_synced, &one));
    uint64_t general = client_channel_named(&bob, "general")->id;
    client_send(&alice, general, "before the outage");
    uint32_t want = 1;
    CHECK(wait_for(&bob, 1, cond_general_count, &want));
    client_stop(&bob);  // Bob goes offline, keeping his watermark and token.

    int64_t gap_start = now_ms();
    char text[48];
    for (uint32_t i = 0; i < BACKFILL_MESSAGES; i++) {
        snprintf(text, sizeof(text), "missed #%u", (unsigned)i);
        client_send(&alice, general, text);
    }
    long remaining = backfill_gap_ms() - (long)(now_ms() - gap_start);
    if (remaining > 0) {
        fprintf(stderr, "    bob offline for %ld ms more\n", remaining);
        sleep_ms(remaining);
    }
    // Reconnect: the server must send exactly what is above bob's watermark.
    Tracked *ch = client_channel_named(&bob, "general");
    uint64_t real_last = ch->last_id;
    client_connect(&bob, hub.port);
    want = 1 + BACKFILL_MESSAGES;
    CHECK(wait_for(&bob, 1, cond_general_count, &want));
    CHECK(ch->received == 1 + BACKFILL_MESSAGES);
    CHECK(ch->duplicates == 0);
    CHECK(ch->last_id > real_last);
    client_stop(&bob);
    client_stop(&alice);
    runner_stop(&hub);
}

static bool cond_echoes_settled(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    Tracked *ch = client_channel_named(&cs[0], "general");
    return ch != NULL && ch->received + cs[0].rate_limited >= 20;
}

static void test_rate_limit_per_user(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 5, 1));  // Burst of 5, then one per second.
    Client spammer = {0};
    client_init(&spammer, "spammer");
    client_connect(&spammer, hub.port);
    size_t one = 1;
    CHECK(wait_for(&spammer, 1, cond_all_synced, &one));
    uint64_t general = client_channel_named(&spammer, "general")->id;
    for (int i = 0; i < 20; i++) {
        client_send(&spammer, general, "spam");
    }
    CHECK(wait_for(&spammer, 1, cond_echoes_settled, NULL));
    Tracked *ch = client_channel_named(&spammer, "general");
    fprintf(stderr, "    accepted %u of 20, refused %u\n", (unsigned)ch->received,
            (unsigned)spammer.rate_limited);
    CHECK(ch->received >= 5 && ch->received <= 7);
    CHECK(spammer.rate_limited >= 13);
    client_stop(&spammer);
    runner_stop(&hub);
}

static bool cond_watch_offline(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    return cs[0].watch_online == 0;
}

static bool cond_watch_online(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    return cs[0].watch_online == 1;
}

static void test_presence(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client cs[2];
    client_init(&cs[0], "watcher");
    client_init(&cs[1], "walker");
    client_connect(&cs[1], hub.port);
    CHECK(wait_for(&cs[1], 1, cond_all_welcomed, NULL));
    cs[0].watch_user_id = cs[1].user_id;
    client_connect(&cs[0], hub.port);
    CHECK(wait_for(cs, 1, cond_watch_online, NULL));  // Bootstrap shows walker online.
    client_stop(&cs[1]);
    CHECK(wait_for(cs, 1, cond_watch_offline, NULL));  // Live presence update.
    client_stop(&cs[0]);
    runner_stop(&hub);
}

// --- Hostile clients ---------------------------------------------------------

static int raw_connect(uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

// True once the server has closed the socket (EOF), skipping its HELLO.
static bool raw_expect_closed(int fd) {
    int64_t deadline = now_ms() + 5000;
    uint8_t sink[256];
    while (now_ms() < deadline) {
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        if (poll(&pfd, 1, 100) > 0) {
            ssize_t n = recv(fd, sink, sizeof(sink), 0);
            if (n <= 0) {
                return true;
            }
        }
    }
    return false;
}

static void hostile_case(uint16_t port, const uint8_t *bytes, size_t len) {
    int fd = raw_connect(port);
    CHECK(fd >= 0);
    CHECK(send(fd, bytes, len, 0) == (ssize_t)len);
    CHECK(raw_expect_closed(fd));
    close(fd);
}

static ErrCode on_any_packet(void *ctx, const Packet *p) {
    (void)ctx;
    (void)p;
    return ERR_OK;
}

// Completes the encrypted handshake, then skips AUTH and posts directly.
static void test_packets_before_auth_are_rejected(uint16_t port) {
    int fd = raw_connect(port);
    CHECK(fd >= 0 && link_configure_socket(fd) == ERR_OK);
    Link *link = NULL;
    CHECK(link_create(fd, CRYPTO_ROLE_CLIENT, PROTO_DIR_TO_CLIENT, 64 * 1024, link_now_ms(), &link) ==
          ERR_OK);
    LinkHandlers handlers = {.on_secured = NULL, .on_packet = on_any_packet, .ctx = NULL};
    bool has_sent = false;
    ErrCode err = ERR_OK;
    int64_t deadline = now_ms() + 5000;
    while (err == ERR_OK && now_ms() < deadline) {
        link_flush(link);
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        if (poll(&pfd, 1, 50) > 0) {
            err = link_read(link, &handlers);
        }
        if (link_is_secure(link) && !has_sent) {
            Packet p = {0};
            p.type = PACKET_SEND_TEXT;
            p.data.send_text.channel_id = 1;
            p.data.send_text.text = str_from_cstr("no auth");
            CHECK(link_send_packet(link, &p) == ERR_OK);
            has_sent = true;
        }
    }
    CHECK(has_sent && err == ERR_PEER_CLOSED);
    link_destroy(&link);
}

static void test_hostile_clients_are_dropped(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    const uint8_t huge[] = {0xFF, 0xFF, 0xFF, 0xFF, 'A', 'A'};  // 4 GiB length prefix.
    hostile_case(hub.port, huge, sizeof(huge));
    const uint8_t empty[] = {0, 0, 0, 0};
    hostile_case(hub.port, empty, sizeof(empty));
    uint8_t bad_hello[4 + PROTO_HELLO_BYTES] = {0, 0, 0, PROTO_HELLO_BYTES, 'H', 'T', 'T', 'P'};
    hostile_case(hub.port, bad_hello, sizeof(bad_hello));
    uint8_t weak_key[4 + PROTO_HELLO_BYTES] = {0, 0, 0, PROTO_HELLO_BYTES, 'C', 'L', 'K', '1',
                                               PROTO_VERSION};
    hostile_case(hub.port, weak_key, sizeof(weak_key));  // All-zero (low-order) X25519 key.
    test_packets_before_auth_are_rejected(hub.port);

    // After all that abuse an honest client still gets in.
    Client honest = {0};
    client_init(&honest, "honest");
    client_connect(&honest, hub.port);
    CHECK(wait_for(&honest, 1, cond_all_welcomed, NULL));
    client_stop(&honest);
    runner_stop(&hub);
}

int main(void) {
    if (crypto_init() != ERR_OK) {
        return 1;
    }
    RUN_TEST(test_tokens_protect_names);
    RUN_TEST(test_token_reclaims_identity);
    RUN_TEST(test_membership_is_enforced_server_side);
    RUN_TEST(test_presence);
    RUN_TEST(test_rate_limit_per_user);
    RUN_TEST(test_hostile_clients_are_dropped);
    RUN_TEST(test_offline_client_backfills_without_duplicates);
    RUN_TEST(test_fifty_clients_five_channels);
    return test_finish("hub");
}
