#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "crypto/crypto.h"
#include "test_util.h"
#include "ui/app/app_internal.h"

#define DM_CHANNEL 42u
#define ALICE      1u
#define BOB        2u

typedef struct {
    uint8_t bytes[E2EE_MAX_ENVELOPE_BYTES];
    size_t len;
} Envelope;

typedef struct {
    uint32_t count;
    char last_body[64];
} StoredRows;

static E2eeIdentity g_alice;
static E2eeIdentity g_bob;

static AppState *open_bob(const char *path) {
    AppState *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    if (state == NULL) {
        exit(1);
    }
    DirChannel *channel = NULL;
    bool changed = false;
    CHECK(dir_init(&state->dir) == ERR_OK);
    CHECK(mw_init(&state->window) == ERR_OK);
    CHECK(dir_upsert_user(&state->dir, ALICE, str_from_cstr("alice"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_dm(&state->dir, DM_CHANNEL, ALICE, &channel) == ERR_OK);
    CHECK(dir_set_e2ee_key(&state->dir, ALICE, &g_alice.pub, &changed) == ERR_OK);
    channel->is_muted = true;
    state->self_user_id = BOB;
    state->e2ee.identity = g_bob;
    state->e2ee.has_identity = true;

    DbContext *db = NULL;
    CHECK(db_open(path, &db) == ERR_OK);
    CHECK(db_load_dm_replay(db, app_e2ee_on_stored_replay, state) == ERR_OK);
    CHECK(store_start(&db, NULL, NULL, &state->store) == ERR_OK);
    return state;
}

static void close_bob(AppState *state) {
    store_stop(&state->store);
    app_e2ee_shutdown(state);
    CHECK(state->dm_replay.entries == NULL);
    mw_destroy(&state->window);
    dir_destroy(&state->dir);
    free(state);
}

static Envelope seal_from_alice(E2eeMsgKind kind, uint64_t target_id, const char *text) {
    Envelope env = {0};
    uint8_t key[E2EE_KEY_BYTES];
    uint8_t inner[E2EE_MAX_INNER_PAYLOAD];
    size_t inner_len = 0;
    E2eePayloadInput in = {.kind = kind, .target_message_id = target_id, .text = str_from_cstr(text)};
    CHECK(e2ee_payload_encode_v2(&in, inner, sizeof(inner), &inner_len) == ERR_OK);
    CHECK(e2ee_derive_dm_key(&g_alice, ALICE, &g_bob.pub, BOB, DM_CHANNEL, key) == ERR_OK);
    CHECK(e2ee_dm_seal_v2(&g_alice, key, DM_CHANNEL, ALICE, 1u, 1000, kind, target_id,
                          bytes_make(inner, inner_len), env.bytes, sizeof(env.bytes), &env.len) == ERR_OK);
    return env;
}

static void deliver(AppState *state, Envelope *env, uint64_t message_id, E2eeMsgKind kind, uint64_t target_id) {
    NetEvent evt = {0};
    evt.type = NET_EVT_E2EE_MESSAGE;
    evt.data.e2ee_message.message_id = message_id;
    evt.data.e2ee_message.channel_id = DM_CHANNEL;
    evt.data.e2ee_message.author_id = ALICE;
    evt.data.e2ee_message.sent_at_ms = 1000;
    evt.data.e2ee_message.msg_kind = (ProtoMsgKind)kind;
    evt.data.e2ee_message.target_message_id = target_id;
    evt.data.e2ee_message.ciphertext = env->bytes;
    evt.data.e2ee_message.ciphertext_len = env->len;
    app_e2ee_on_message(state, &evt);
    CHECK(dir_find_channel(&state->dir, DM_CHANNEL)->last_message_id == message_id);
}

static uint32_t unread(AppState *state) {
    return dir_find_channel(&state->dir, DM_CHANNEL)->unread_count;
}

static void collect(const DbMessage *msg, void *userdata) {
    StoredRows *rows = userdata;
    rows->count++;
    snprintf(rows->last_body, sizeof(rows->last_body), "%.*s", (int)msg->body.len, msg->body.ptr);
}

static StoredRows stored_rows(const char *path) {
    StoredRows rows = {0};
    DbContext *db = NULL;
    CHECK(db_open(path, &db) == ERR_OK);
    CHECK(db_load_page(db, DM_CHANNEL, DB_PAGE_AFTER, 0, 100, collect, &rows) == ERR_OK);
    db_close(&db);
    return rows;
}

static void test_replays_are_dropped_across_restart(const char *path) {
    Envelope post = seal_from_alice(E2EE_MSG_POST, 0, "original");
    Envelope same_text = seal_from_alice(E2EE_MSG_POST, 0, "original");

    AppState *bob = open_bob(path);
    deliver(bob, &post, 10u, E2EE_MSG_POST, 0);
    CHECK(unread(bob) == 1u);
    deliver(bob, &post, 11u, E2EE_MSG_POST, 0);
    CHECK(unread(bob) == 1u);
    deliver(bob, &same_text, 12u, E2EE_MSG_POST, 0);
    CHECK(unread(bob) == 2u);
    for (uint64_t id = 13u; id < 113u; id++) {
        Envelope filler = seal_from_alice(E2EE_MSG_DELETE, 9999u, "");
        deliver(bob, &filler, id, E2EE_MSG_DELETE, 9999u);
    }
    deliver(bob, &post, 113u, E2EE_MSG_POST, 0);
    CHECK(unread(bob) == 2u);
    close_bob(bob);

    bob = open_bob(path);
    deliver(bob, &post, 114u, E2EE_MSG_POST, 0);
    CHECK(unread(bob) == 0);
    close_bob(bob);
    CHECK(stored_rows(path).count == 2u);
}

static void test_old_edit_cannot_be_reapplied(const char *path) {
    Envelope first = seal_from_alice(E2EE_MSG_EDIT, 12u, "first edit");
    Envelope second = seal_from_alice(E2EE_MSG_EDIT, 12u, "second edit");
    AppState *bob = open_bob(path);
    deliver(bob, &first, 200u, E2EE_MSG_EDIT, 12u);
    deliver(bob, &second, 201u, E2EE_MSG_EDIT, 12u);
    deliver(bob, &first, 202u, E2EE_MSG_EDIT, 12u);
    close_bob(bob);
    CHECK(strcmp(stored_rows(path).last_body, "second edit") == 0);

    bob = open_bob(path);
    deliver(bob, &second, 201u, E2EE_MSG_EDIT, 12u);
    close_bob(bob);
    CHECK(strcmp(stored_rows(path).last_body, "second edit") == 0);
}

static void test_forgery_does_not_burn_the_original(const char *path) {
    Envelope post = seal_from_alice(E2EE_MSG_POST, 0, "genuine");
    AppState *bob = open_bob(path);
    size_t known = bob->dm_replay.count;
    post.bytes[post.len - 1u] ^= 1u;
    deliver(bob, &post, 300u, E2EE_MSG_POST, 0);
    CHECK(known > 0 && bob->dm_replay.count == known);
    post.bytes[post.len - 1u] ^= 1u;
    deliver(bob, &post, 301u, E2EE_MSG_POST, 0);
    close_bob(bob);
    CHECK(strcmp(stored_rows(path).last_body, "genuine") == 0);
}

int main(void) {
    char path[] = "clack_dm_replay_XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    close(fd);
    CHECK(crypto_init() == ERR_OK);
    CHECK(e2ee_identity_generate(&g_alice) == ERR_OK);
    CHECK(e2ee_identity_generate(&g_bob) == ERR_OK);

    test_replays_are_dropped_across_restart(path);
    test_old_edit_cannot_be_reapplied(path);
    test_forgery_does_not_burn_the_original(path);

    char extra[64];
    unlink(path);
    snprintf(extra, sizeof(extra), "%s-wal", path);
    unlink(extra);
    snprintf(extra, sizeof(extra), "%s-shm", path);
    unlink(extra);
    return test_finish("dm_replay");
}
