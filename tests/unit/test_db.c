#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "db/db.h"
#include "db/store.h"
#include "test_util.h"

typedef struct {
    int count;
    char bodies[8][32];
    bool outgoing[8];
} Collected;

static void collect(const DbMessage *msg, void *userdata) {
    Collected *c = userdata;
    if (c->count < 8) {
        snprintf(c->bodies[c->count], sizeof(c->bodies[0]), "%.*s", (int)msg->body.len, msg->body.ptr);
        c->outgoing[c->count] = msg->is_outgoing;
    }
    c->count++;
}

static DbMessage make_msg(const char *body, bool is_outgoing, int64_t ts) {
    DbMessage msg = {0};
    msg.is_outgoing = is_outgoing;
    msg.author = str_from_cstr(is_outgoing ? "alice" : "bob");
    msg.body = str_from_cstr(body);
    msg.sent_at_ms = ts;
    msg.received_at_ms = ts + 1;
    return msg;
}

static void test_insert_and_load_recent(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    const char *bodies[] = {"one", "two", "three", "four", "five"};
    for (int i = 0; i < 5; i++) {
        DbMessage msg = make_msg(bodies[i], (i % 2) == 0, 1000 + i);
        CHECK(db_insert_message(db, &msg) == ERR_OK);
    }
    Collected got = {0};
    CHECK(db_load_recent_messages(db, 3, collect, &got) == ERR_OK);
    CHECK(got.count == 3);
    // Newest three, oldest first.
    CHECK(strcmp(got.bodies[0], "three") == 0);
    CHECK(strcmp(got.bodies[2], "five") == 0);
    CHECK(got.outgoing[0] && !got.outgoing[1]);
    db_close(&db);
    CHECK(db == NULL);
}

static void test_sql_metacharacters_are_data(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    DbMessage msg = make_msg("'); DROP TABLE messages; --", false, 1);
    CHECK(db_insert_message(db, &msg) == ERR_OK);
    Collected got = {0};
    CHECK(db_load_recent_messages(db, 10, collect, &got) == ERR_OK);
    CHECK(got.count == 1 && strcmp(got.bodies[0], "'); DROP TABLE messages; --") == 0);
    db_close(&db);
}

static void test_persists_across_reopen_via_store(void) {
    char path[] = "/tmp/clack_test_db_XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    close(fd);

    DbContext *db = NULL;
    CHECK(db_open(path, &db) == ERR_OK);
    Store *store = NULL;
    CHECK(store_start(&db, &store) == ERR_OK);
    CHECK(db == NULL);  // Ownership moved to the store.
    for (int i = 0; i < 500; i++) {
        DbMessage msg = make_msg("burst", true, i);
        CHECK(store_insert_message(store, &msg) == ERR_OK);
    }
    store_stop(&store);  // Must flush everything before returning.
    CHECK(store == NULL);

    CHECK(db_open(path, &db) == ERR_OK);
    Collected got = {0};
    CHECK(db_load_recent_messages(db, 1000, collect, &got) == ERR_OK);
    CHECK(got.count == 500);
    db_close(&db);

    char wal[64];
    char shm[64];
    snprintf(wal, sizeof(wal), "%s-wal", path);
    snprintf(shm, sizeof(shm), "%s-shm", path);
    unlink(path);
    unlink(wal);
    unlink(shm);
}

static void test_invalid_args(void) {
    DbContext *db = NULL;
    CHECK(db_open(NULL, &db) == ERR_INVALID_ARG);
    CHECK(db_open("/nonexistent-dir/x/y.db", &db) == ERR_DB);
    CHECK(db == NULL);
    CHECK(db_insert_message(NULL, NULL) == ERR_INVALID_ARG);
}

int main(void) {
    RUN_TEST(test_insert_and_load_recent);
    RUN_TEST(test_sql_metacharacters_are_data);
    RUN_TEST(test_persists_across_reopen_via_store);
    RUN_TEST(test_invalid_args);
    return test_finish("db");
}
