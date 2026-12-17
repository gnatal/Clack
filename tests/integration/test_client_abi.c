// Part 22: libclack_client through its public header only, against a real
// in-process hub: register, receive #general, message another client,
// resume with the session token, and refuse a hub with the wrong identity.
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "clack/clack_client.h"
#include "hub.h"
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

// What one companion has seen so far.
typedef struct {
    bool is_signed_in;
    bool is_secured;
    bool was_refused;
    uint8_t identity[CLACK_IDENTITY_BYTES];
    uint64_t general_id;
    char last_text[256];
    uint64_t last_author;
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
            seen->last_author = evt.user_id;
            break;
        case CLACK_EVENT_DISCONNECTED:
            seen->was_refused = seen->was_refused || !seen->is_signed_in;
            break;
        default: break;
        }
    }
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
    CHECK(clack_client_connect(c, &bad) == CLACK_E_INVALID_ARG);  // Old / wrong struct_size.
    uint8_t token[CLACK_SESSION_TOKEN_BYTES];
    CHECK(clack_client_session_token(c, token) == CLACK_E_NOT_CONNECTED);
    clack_client_destroy(c);
    clack_client_destroy(NULL);
}

static void test_message_round_trip(const LiveHub *lh) {
    Seen a = {0};
    Seen b = {0};
    ClackClient *alice = connect_as(lh, "alice", true, NULL, NULL);
    ClackClient *bob = connect_as(lh, "bob", true, NULL, NULL);
    wait_until(alice, &a, &a.is_signed_in);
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
    for (int i = 0; i < WAIT_STEPS && strcmp(b.last_text, hello) != 0; i++) {
        clack_client_wait(bob, 10);
        pump(bob, &b);
    }
    CHECK(strcmp(b.last_text, hello) == 0);
    clack_client_destroy(bob);

    // Resume with the session token, pinning the identity seen first.
    uint8_t token[CLACK_SESSION_TOKEN_BYTES];
    CHECK(clack_client_session_token(alice, token) == CLACK_OK);
    CHECK(clack_client_session_token(alice, token) == CLACK_E_NOT_CONNECTED);  // Handed over once.
    clack_client_destroy(alice);
    Seen again = {0};
    ClackClient *resumed = connect_as(lh, "alice", false, token, a.identity);
    wait_until(resumed, &again, &again.is_signed_in);
    CHECK(again.is_signed_in);
    clack_client_destroy(resumed);

    // A different pinned identity: the hub is refused before signing in.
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
