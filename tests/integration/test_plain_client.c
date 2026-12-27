#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "crypto/crypto.h"
#include "test_util.h"
#include "ui/app/app_internal.h"
#include "ui/render/clay_util.h"

#define ALICE    1u
#define BOB      2u
#define BOT      3u
#define UNKNOWN  99u
#define NAMED_CH 10u
#define DM_CH    20u
#define GDM_CH   30u

typedef struct {
    uint32_t count;
    char last_body[64];
} StoredRows;

static AppState *open_bob(const char *path) {
    AppState *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    if (state == NULL) {
        exit(1);
    }
    DirChannel *ch = NULL;
    CHECK(dir_init(&state->dir) == ERR_OK);
    CHECK(mw_init(&state->window) == ERR_OK);
    CHECK(dir_upsert_user(&state->dir, ALICE, str_from_cstr("alice"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_user(&state->dir, BOB, str_from_cstr("bob"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_user(&state->dir, BOT, str_from_cstr("deploybot"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    dir_find_user(&state->dir, BOT)->is_bot = true;

    CHECK(dir_upsert_channel(&state->dir, NAMED_CH, str_from_cstr("team"), &ch) == ERR_OK);
    ch->is_muted = true;
    CHECK(dir_upsert_dm(&state->dir, DM_CH, ALICE, &ch) == ERR_OK);
    ch->is_muted = true;
    CHECK(dir_upsert_group_dm(&state->dir, GDM_CH, &ch) == ERR_OK);
    ch->is_muted = true;

    state->self_user_id = BOB;
    state->active_channel_id = NAMED_CH;
    DbContext *db = NULL;
    CHECK(db_open(path, &db) == ERR_OK);
    CHECK(store_start(&db, NULL, NULL, &state->store) == ERR_OK);
    return state;
}

static void close_bob(AppState *state) {
    store_stop(&state->store);
    mw_destroy(&state->window);
    dir_destroy(&state->dir);
    free(state);
}

static void deliver_plain(AppState *state, uint64_t channel_id, uint64_t author_id, uint64_t msg_id,
                          const char *body) {
    NetEvent evt = {.type = NET_EVT_MESSAGE};
    evt.data.message.channel_id = channel_id;
    evt.data.message.author_id = author_id;
    evt.data.message.message_id = msg_id;
    evt.data.message.sent_at_ms = 1700000000000ll;
    evt.data.message.text = (char *)body;
    evt.data.message.text_len = strlen(body);
    app_on_message(state, &evt);
    CHECK(dir_find_channel(&state->dir, channel_id)->last_message_id == msg_id);
}

static void collect_row(const DbMessage *msg, void *userdata) {
    StoredRows *rows = userdata;
    rows->count++;
    snprintf(rows->last_body, sizeof(rows->last_body), "%.*s", (int)msg->body.len, msg->body.ptr);
}

static StoredRows stored_rows(const char *path, uint64_t channel_id) {
    StoredRows rows = {0};
    DbContext *db = NULL;
    CHECK(db_open(path, &db) == ERR_OK);
    CHECK(db_load_page(db, channel_id, DB_PAGE_AFTER, 0, 100, collect_row, &rows) == ERR_OK);
    db_close(&db);
    return rows;
}

static void test_client_drops_non_bot_plaintext(const char *path) {
    AppState *bob = open_bob(path);

    deliver_plain(bob, NAMED_CH, ALICE, 1u, "spoofed human in named channel");
    deliver_plain(bob, NAMED_CH, UNKNOWN, 2u, "spoofed unknown in named channel");
    deliver_plain(bob, DM_CH, ALICE, 3u, "spoofed human in dm");
    deliver_plain(bob, DM_CH, BOT, 4u, "bot in dm is not allowed");
    deliver_plain(bob, GDM_CH, ALICE, 5u, "spoofed human in group dm");
    deliver_plain(bob, GDM_CH, BOT, 6u, "bot in group dm is not allowed");

    CHECK(bob->window.count == 0u);
    CHECK(dir_find_channel(&bob->dir, NAMED_CH)->unread_count == 0u);
    CHECK(dir_find_channel(&bob->dir, DM_CH)->unread_count == 0u);
    CHECK(dir_find_channel(&bob->dir, GDM_CH)->unread_count == 0u);

    deliver_plain(bob, NAMED_CH, BOT, 7u, "bot announcement");
    CHECK(bob->window.count == 1u);
    CHECK(bob->window.items[0].id == 7u && bob->window.items[0].author_id == BOT);

    close_bob(bob);

    StoredRows named = stored_rows(path, NAMED_CH);
    CHECK(named.count == 1u && strcmp(named.last_body, "bot announcement") == 0);
    CHECK(stored_rows(path, DM_CH).count == 0u);
    CHECK(stored_rows(path, GDM_CH).count == 0u);
}

int main(void) {
    char path[] = "clack_plain_client_XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    close(fd);
    CHECK(crypto_init() == ERR_OK);

    size_t clay_bytes = Clay_MinMemorySize();
    void *memory = malloc(clay_bytes);
    CHECK(memory != NULL);
    if (memory != NULL) {
        Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(clay_bytes, memory),
                        (Clay_Dimensions){800.0f, 600.0f}, (Clay_ErrorHandler){0});
        test_client_drops_non_bot_plaintext(path);
        Clay_SetCurrentContext(NULL);
    }
    free(memory);

    char extra[64];
    unlink(path);
    snprintf(extra, sizeof(extra), "%s-wal", path);
    unlink(extra);
    snprintf(extra, sizeof(extra), "%s-shm", path);
    unlink(extra);
    return test_finish("plain_client");
}
