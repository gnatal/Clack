#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "clack/clack_client.h"
#include "hub/hub.h"
#include "net/transport.h"
#include "test_util.h"

#define TEST_PASSWORD "companion-abi-password"
#define WAIT_STEPS    400

typedef struct {
    Hub *hub;
    pthread_t thread;
    uint16_t port;
    char dir[256];
    char db_path[300];
    char seg_dir[300];
    char blob_dir[300];
} LiveHub;

static void *hub_thread_fn(void *arg) {
    LiveHub *lh = arg;
    (void)hub_run(lh->hub);
    return NULL;
}

static void live_hub_start(LiveHub *lh) {
    memset(lh, 0, sizeof(*lh));
    snprintf(lh->dir, sizeof(lh->dir), "/tmp/clack-abi-XXXXXX");
    CHECK(mkdtemp(lh->dir) != NULL);
    snprintf(lh->db_path, sizeof(lh->db_path), "%s/server.db", lh->dir);
    snprintf(lh->seg_dir, sizeof(lh->seg_dir), "%s/server-segments", lh->dir);
    snprintf(lh->blob_dir, sizeof(lh->blob_dir), "%s/server-blobs", lh->dir);
    HubConfig cfg = {0};
    cfg.is_loopback_only = true;
    cfg.db_path = lh->db_path;
    cfg.blob_dir = lh->blob_dir;
    cfg.seg_dir = lh->seg_dir;
    cfg.live.user_rate = (RateLimit){.burst = 100u, .per_second = 100u};
    cfg.password_cost = AUTH_COST_MIN;
    CHECK(hub_create(&cfg, &lh->hub) == ERR_OK);
    lh->port = hub_port(lh->hub);
    CHECK(pthread_create(&lh->thread, NULL, hub_thread_fn, lh) == 0);
}

static void rm_tree_shallow(const char *dir) {
    DIR *d = opendir(dir);
    if (d == NULL) {
        return;
    }
    struct dirent *ent = NULL;
    char path[512];
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
            snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
            unlink(path);
        }
    }
    closedir(d);
    rmdir(dir);
}

static void live_hub_stop(LiveHub *lh) {
    hub_request_stop(lh->hub);
    pthread_join(lh->thread, NULL);
    hub_destroy(&lh->hub);
    rm_tree_shallow(lh->seg_dir);
    rm_tree_shallow(lh->blob_dir);
    rm_tree_shallow(lh->dir);
}

typedef struct {
    bool is_signed_in;
    bool is_secured;
    bool was_refused;
    uint8_t identity[CLACK_IDENTITY_BYTES];
    uint64_t general_id;
    uint32_t errors;
    int32_t last_error;
    char last_text[256];
} Seen;

static void pump(ClackClient *c, Seen *seen) {
    ClackEvent evt;
    while (clack_client_poll(c, &evt) == 1) {
        CHECK(evt.text != NULL);
        switch (evt.type) {
        case CLACK_EVENT_SECURED:
            seen->is_secured = true;
            memcpy(seen->identity, evt.identity, sizeof(seen->identity));
            break;
        case CLACK_EVENT_SIGNED_IN: seen->is_signed_in = true; break;
        case CLACK_EVENT_CHANNEL:
            if (strcmp(evt.name, "general") == 0) {
                seen->general_id = evt.channel_id;
            }
            break;
        case CLACK_EVENT_MESSAGE:
            snprintf(seen->last_text, sizeof(seen->last_text), "%s", evt.text);
            CHECK(strlen(evt.text) == evt.text_len);
            break;
        case CLACK_EVENT_ERROR:
            seen->errors++;
            seen->last_error = evt.error;
            break;
        case CLACK_EVENT_DISCONNECTED:
            seen->was_refused = seen->was_refused || !seen->is_signed_in;
            break;
        default: break;
        }
    }
}

static void create_bot_in_general(const LiveHub *lh, uint64_t general_id, char out_token[PROTO_MAX_ADMIN_TEXT_BYTES + 1]) {
    Transport *t = NULL;
    NetCredentials creds = {.method = NET_AUTH_LOGIN, .password_len = sizeof(TEST_PASSWORD) - 1u};
    snprintf(creds.user_name, sizeof(creds.user_name), "alice");
    memcpy(creds.password, TEST_PASSWORD, creds.password_len);
    CHECK(transport_start(&creds, NULL, NULL, &t) == ERR_OK);
    NetCommand conn = {.type = NET_CMD_CONNECT};
    snprintf(conn.data.connect.host, sizeof(conn.data.connect.host), "127.0.0.1");
    conn.data.connect.port = lh->port;
    CHECK(transport_send(t, &conn) == ERR_OK);

    bool welcomed = false;
    uint64_t bot_id = 0;
    bool added = false;
    out_token[0] = '\0';
    for (int i = 0; i < WAIT_STEPS && !added; i++) {
        NetEvent evt = {0};
        while (transport_poll_event(t, &evt)) {
            if (evt.type == NET_EVT_WELCOME && !welcomed) {
                welcomed = true;
                NetCommand cmd = {0};
                CHECK(net_command_make_admin(PROTO_ADMIN_BOT_CREATE, 0, 0, (uint32_t)PROTO_SCOPE_MASK,
                                             str_from_cstr("abibot"), &cmd) == ERR_OK);
                CHECK(transport_send(t, &cmd) == ERR_OK);
            } else if (evt.type == NET_EVT_ADMIN_RESULT && bot_id == 0) {
                CHECK(evt.data.admin_result.error == ERR_OK);
                bot_id = evt.data.admin_result.target_id;
                snprintf(out_token, PROTO_MAX_ADMIN_TEXT_BYTES + 1u, "%s", evt.data.admin_result.text);
                NetCommand cmd = {0};
                CHECK(net_command_make_admin(PROTO_ADMIN_BOT_CHANNEL, bot_id, general_id, 1,
                                             str_make("", 0), &cmd) == ERR_OK);
                CHECK(transport_send(t, &cmd) == ERR_OK);
            } else if (evt.type == NET_EVT_ADMIN_RESULT && bot_id != 0) {
                CHECK(evt.data.admin_result.error == ERR_OK);
                added = true;
            }
            net_event_release(&evt);
        }
        test_sleep_us(5000);
    }
    CHECK(added && out_token[0] != '\0');
    transport_stop(&t);
}

static ClackClient *connect_as(const LiveHub *lh, const char *name, bool is_new, const uint8_t *token,
                               const uint8_t *pin) {
    ClackClient *c = NULL;
    CHECK(clack_client_create(&c) == CLACK_OK);
    ClackConnectOptions o = {
        .struct_size = sizeof(o),
        .host = "127.0.0.1",
        .port = lh->port,
        .create_account = is_new ? 1u : 0u,
        .user_name = name,
        .password = (token == NULL) ? TEST_PASSWORD : NULL,
        .session_token = token,
        .pinned_identity = pin,
    };
    CHECK(clack_client_connect(c, &o) == CLACK_OK);
    CHECK(clack_client_connect(c, &o) == CLACK_E_BUSY);
    return c;
}

static void wait_until(ClackClient *c, Seen *seen, const bool *flag) {
    for (int i = 0; i < WAIT_STEPS && !*flag; i++) {
        clack_client_wait(c, 25);
        pump(c, seen);
    }
}

static void test_abi_basics(void) {
    CHECK(clack_abi_version() == CLACK_ABI_VERSION);
    CHECK(strcmp(clack_error_string(CLACK_E_INVALID_UTF8), "invalid UTF-8") == 0);
    CHECK(clack_client_create(NULL) == CLACK_E_INVALID_ARG);
    ClackClient *c = NULL;
    CHECK(clack_client_create(&c) == CLACK_OK);
    ClackEvent evt;
    CHECK(clack_client_poll(c, &evt) == 0);
    CHECK(clack_client_send_text(c, 1, "hi", 2) == CLACK_E_NOT_CONNECTED);
    ClackConnectOptions bad = {.struct_size = 4, .host = "127.0.0.1", .port = 1, .user_name = "x"};
    CHECK(clack_client_connect(c, &bad) == CLACK_E_INVALID_ARG);
    uint8_t token[CLACK_SESSION_TOKEN_BYTES];
    CHECK(clack_client_session_token(c, token) == CLACK_E_NOT_CONNECTED);
    clack_client_destroy(c);
    clack_client_destroy(NULL);
}

static void test_message_round_trip(const LiveHub *lh) {
    Seen a = {0};
    Seen b = {0};
    ClackClient *alice = connect_as(lh, "alice", true, NULL, NULL);
    wait_until(alice, &a, &a.is_signed_in);
    ClackClient *bob = connect_as(lh, "bob", true, NULL, NULL);
    wait_until(bob, &b, &b.is_signed_in);
    CHECK(a.is_secured && a.is_signed_in && b.is_signed_in);
    for (int i = 0; i < WAIT_STEPS && (a.general_id == 0 || b.general_id == 0); i++) {
        clack_client_wait(alice, 10);
        pump(alice, &a);
        pump(bob, &b);
    }
    CHECK(a.general_id != 0 && a.general_id == b.general_id);

    CHECK(clack_client_send_text(alice, a.general_id, "\xff\xfe", 2) == CLACK_E_INVALID_UTF8);
    static const char hello[] = "hello from the C ABI \xf0\x9f\x91\x8b";
    CHECK(clack_client_send_text(alice, a.general_id, hello, sizeof(hello) - 1u) == CLACK_OK);
    for (int i = 0; i < WAIT_STEPS && a.errors == 0; i++) {
        clack_client_wait(alice, 10);
        pump(alice, &a);
    }
    CHECK(a.errors == 1u && a.last_error == (int32_t)ERR_FORBIDDEN);

    char bot_token[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
    create_bot_in_general(lh, a.general_id, bot_token);
    ClackClient *bot = NULL;
    Seen bot_seen = {0};
    CHECK(clack_client_create(&bot) == CLACK_OK);
    ClackConnectOptions bo = {.struct_size = sizeof(bo), .host = "127.0.0.1", .port = lh->port,
                              .user_name = "abibot"};
    CHECK(clack_client_connect_bot(bot, &bo, bot_token) == CLACK_OK);
    wait_until(bot, &bot_seen, &bot_seen.is_signed_in);
    for (int i = 0; i < WAIT_STEPS && bot_seen.general_id == 0; i++) {
        clack_client_wait(bot, 10);
        pump(bot, &bot_seen);
    }
    CHECK(bot_seen.general_id == a.general_id);
    CHECK(clack_client_send_text(bot, bot_seen.general_id, hello, sizeof(hello) - 1u) == CLACK_OK);
    for (int i = 0; i < WAIT_STEPS && strcmp(b.last_text, hello) != 0; i++) {
        clack_client_wait(bob, 10);
        pump(bob, &b);
    }
    CHECK(strcmp(b.last_text, hello) == 0);
    clack_client_destroy(bot);
    clack_client_destroy(bob);

    uint8_t token[CLACK_SESSION_TOKEN_BYTES];
    CHECK(clack_client_session_token(alice, token) == CLACK_OK);
    CHECK(clack_client_session_token(alice, token) == CLACK_E_NOT_CONNECTED);
    clack_client_destroy(alice);
    Seen again = {0};
    ClackClient *resumed = connect_as(lh, "alice", false, token, a.identity);
    wait_until(resumed, &again, &again.is_signed_in);
    CHECK(again.is_signed_in);
    clack_client_destroy(resumed);

    uint8_t wrong[CLACK_IDENTITY_BYTES];
    memcpy(wrong, a.identity, sizeof(wrong));
    wrong[0] ^= 0x01u;
    Seen spoofed = {0};
    ClackClient *victim = connect_as(lh, "alice", false, NULL, wrong);
    wait_until(victim, &spoofed, &spoofed.was_refused);
    CHECK(spoofed.was_refused && !spoofed.is_signed_in);
    clack_client_destroy(victim);
    memset(token, 0, sizeof(token));
}

int main(void) {
    RUN_TEST(test_abi_basics);
    LiveHub lh;
    live_hub_start(&lh);
    test_message_round_trip(&lh);
    live_hub_stop(&lh);
    return test_finish("client_abi");
}
