#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "crypto/crypto.h"
#include "crypto/page_cipher.h"
#include "db/db.h"
#include "test_tmpdir.h"
#include "test_util.h"

#define MARKER "zebra-plaintext-marker"

typedef struct {
    char dir[TEST_TMP_PATH_BYTES];
    char path[600];
    char wal[640];
} TempDb;

static void temp_db_init(TempDb *t, const char *name) {
    CHECK(test_tmp_make_dir("dbcrypt", t->dir));
    snprintf(t->path, sizeof(t->path), "%s/%s", t->dir, name);
    snprintf(t->wal, sizeof(t->wal), "%s-wal", t->path);
}

static void temp_db_remove(TempDb *t) {
    db_delete_files(t->path);
    test_tmp_remove_dir(t->dir);
}

static DbCipher make_cipher(PageCipherKey *key, uint8_t fill) {
    uint8_t master[PAGE_CIPHER_KEY_BYTES];
    memset(master, fill, sizeof(master));
    CHECK(page_cipher_derive(master, key) == ERR_OK);
    DbCipher cipher = {.seal = page_cipher_seal, .open = page_cipher_open, .ctx = key};
    return cipher;
}

static bool file_contains(const char *path, const char *needle) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    size_t needle_len = strlen(needle);
    static uint8_t buf[1u << 20];
    bool found = false;
    size_t carry = 0;
    size_t got = 0;
    while (!found && (got = fread(buf + carry, 1, sizeof(buf) - carry, f)) > 0) {
        size_t len = carry + got;
        for (size_t i = 0; i + needle_len <= len && !found; i++) {
            found = memcmp(buf + i, needle, needle_len) == 0;
        }
        carry = (len >= needle_len) ? needle_len - 1u : len;
        memmove(buf, buf + len - carry, carry);
    }
    fclose(f);
    return found;
}

static void insert_message(DbContext *db, uint64_t id, uint64_t channel, const char *body) {
    DbMessage msg = {0};
    msg.id = id;
    msg.channel_id = channel;
    msg.author_id = 7;
    msg.body = str_from_cstr(body);
    msg.sent_at_ms = (int64_t)id;
    CHECK(db_insert_message(db, &msg, 0, NULL) == ERR_OK);
}

static void count_visit(const DbMessage *msg, void *userdata) {
    (void)msg;
    (*(int *)userdata)++;
}

static int count_page(DbContext *db, uint64_t channel) {
    int count = 0;
    CHECK(db_load_page(db, channel, DB_PAGE_LATEST, 0, 1000, count_visit, &count) == ERR_OK);
    return count;
}

static void fill_history(DbContext *db, uint64_t first_id, uint64_t count) {
    CHECK(db_upsert_user(db, 7, str_from_cstr("alice")) == ERR_OK);
    CHECK(db_upsert_channel(db, 1, str_from_cstr("general")) == ERR_OK);
    CHECK(db_begin(db) == ERR_OK);
    char body[128];
    for (uint64_t i = 0; i < count; i++) {
        snprintf(body, sizeof(body), "%s number %llu", MARKER, (unsigned long long)(first_id + i));
        insert_message(db, first_id + i, 1, body);
    }
    CHECK(db_commit(db) == ERR_OK);
}

static void test_no_plaintext_on_disk(void) {
    TempDb t;
    temp_db_init(&t, "cache.db");
    PageCipherKey key;
    DbCipher cipher = make_cipher(&key, 0x11);
    DbContext *db = NULL;
    CHECK(db_open_encrypted(t.path, &cipher, &db) == ERR_OK);
    if (db == NULL) {
        return;
    }
    fill_history(db, 1, 3000);
    CHECK(!file_contains(t.wal, MARKER));
    CHECK(!file_contains(t.path, MARKER));
    CHECK(!file_contains(t.path, "SQLite format 3"));
    db_close(&db);
    CHECK(!file_contains(t.path, MARKER));
    CHECK(!file_contains(t.path, "alice"));

    CHECK(db_open_encrypted(t.path, &cipher, &db) == ERR_OK);
    CHECK(count_page(db, 1) == 1000);
    db_close(&db);
    temp_db_remove(&t);
}

static void test_wrong_key_is_refused(void) {
    TempDb t;
    temp_db_init(&t, "cache.db");
    PageCipherKey right;
    PageCipherKey wrong;
    DbCipher right_cipher = make_cipher(&right, 0x22);
    DbCipher wrong_cipher = make_cipher(&wrong, 0x23);
    DbContext *db = NULL;
    CHECK(db_open_encrypted(t.path, &right_cipher, &db) == ERR_OK);
    fill_history(db, 1, 10);
    db_close(&db);
    CHECK(db_open_encrypted(t.path, &wrong_cipher, &db) == ERR_CRYPTO);
    CHECK(db == NULL);
    CHECK(db_open(t.path, &db) != ERR_OK);
    CHECK(db_open_encrypted(t.path, &right_cipher, &db) == ERR_OK);
    CHECK(count_page(db, 1) == 10);
    db_close(&db);
    temp_db_remove(&t);
}

static void flip_byte(const char *path, long offset) {
    FILE *f = fopen(path, "r+b");
    CHECK(f != NULL);
    if (f == NULL) {
        return;
    }
    CHECK(fseek(f, offset, SEEK_SET) == 0);
    int c = fgetc(f);
    CHECK(fseek(f, offset, SEEK_SET) == 0);
    fputc(c ^ 0x01, f);
    fclose(f);
}

static void test_tampered_page_is_detected(void) {
    TempDb t;
    temp_db_init(&t, "cache.db");
    PageCipherKey key;
    DbCipher cipher = make_cipher(&key, 0x33);
    DbContext *db = NULL;
    CHECK(db_open_encrypted(t.path, &cipher, &db) == ERR_OK);
    fill_history(db, 1, 500);
    db_close(&db);
    flip_byte(t.path, 4096L * 3L + 100L);
    ErrCode err = db_open_encrypted(t.path, &cipher, &db);
    if (err == ERR_OK) {
        int count = 0;
        CHECK(db_load_page(db, 1, DB_PAGE_LATEST, 0, 1000, count_visit, &count) != ERR_OK || count < 500);
        db_close(&db);
    }
    temp_db_remove(&t);
}

static void test_legacy_file_is_migrated(void) {
    TempDb t;
    temp_db_init(&t, "legacy.db");
    DbContext *db = NULL;
    CHECK(db_open(t.path, &db) == ERR_OK);
    fill_history(db, 1, 200);
    db_close(&db);
    CHECK(file_contains(t.path, MARKER));

    PageCipherKey key;
    DbCipher cipher = make_cipher(&key, 0x44);
    CHECK(db_open_encrypted(t.path, &cipher, &db) == ERR_OK);
    CHECK(count_page(db, 1) == 200);
    int hits = 0;
    CHECK(db_search_messages(db, str_from_cstr("number 150"), 10, count_visit, &hits) == ERR_OK);
    CHECK(hits == 1);
    db_close(&db);
    CHECK(!file_contains(t.path, MARKER));
    char tmp[700];
    snprintf(tmp, sizeof(tmp), "%s.enc-tmp", t.path);
    CHECK(access(tmp, F_OK) != 0);
    temp_db_remove(&t);
}

typedef struct {
    int count;
    uint64_t ids[8];
} Hits;

static void collect_hit(const DbMessage *msg, void *userdata) {
    Hits *hits = userdata;
    if (hits->count < 8) {
        hits->ids[hits->count] = msg->id;
    }
    hits->count++;
}

static Hits search(DbContext *db, const char *query, ErrCode expected) {
    Hits hits = {0};
    CHECK(db_search_messages(db, str_from_cstr(query), 50, collect_hit, &hits) == expected);
    return hits;
}

static void test_search_semantics(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    CHECK(db_upsert_channel(db, 1, str_from_cstr("general")) == ERR_OK);
    insert_message(db, 1, 1, "The quick brown fox");
    insert_message(db, 2, 1, "jumps over the lazy dog");
    insert_message(db, 3, 1, "Crème brûlée recipe");
    insert_message(db, 4, 1, "say \"hello\" OR goodbye");
    Hits hits = search(db, "quick fox", ERR_OK);
    CHECK(hits.count == 1 && hits.ids[0] == 1);
    hits = search(db, "the", ERR_OK);
    CHECK(hits.count == 2 && hits.ids[0] == 2 && hits.ids[1] == 1);
    hits = search(db, "laz", ERR_OK);
    CHECK(hits.count == 1 && hits.ids[0] == 2);
    hits = search(db, "creme brulee", ERR_OK);
    CHECK(hits.count == 1 && hits.ids[0] == 3);
    hits = search(db, "fox OR dog", ERR_OK);
    CHECK(hits.count == 0);
    hits = search(db, "\"hello\" OR", ERR_OK);
    CHECK(hits.count == 1 && hits.ids[0] == 4);
    hits = search(db, "body:fox", ERR_OK);
    CHECK(hits.count == 0);
    search(db, "   ", ERR_INVALID_ARG);
    search(db, "", ERR_INVALID_ARG);
    char invalid[] = {'a', (char)0xC3, '\0'};
    search(db, invalid, ERR_INVALID_ARG);
    CHECK(db_delete_channel(db, 1) == ERR_OK);
    hits = search(db, "fox", ERR_OK);
    CHECK(hits.count == 0);
    db_close(&db);
}

typedef struct {
    int count;
    DbSenderKey last;
} Keys;

static void collect_key(const DbSenderKey *key, void *userdata) {
    Keys *keys = userdata;
    keys->count++;
    keys->last = *key;
}

static void test_sender_keys_table(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    DbSenderKey key = {.channel_id = 5, .sender_id = 9, .epoch = 77, .iteration = 10};
    memset(key.chain_key, 0xAB, sizeof(key.chain_key));
    CHECK(db_save_sender_key(db, &key, 100) == ERR_OK);
    key.iteration = 4;
    memset(key.chain_key, 0xCD, sizeof(key.chain_key));
    CHECK(db_save_sender_key(db, &key, 100) == ERR_OK);
    Keys keys = {0};
    CHECK(db_load_sender_keys(db, collect_key, &keys) == ERR_OK);
    CHECK(keys.count == 1 && keys.last.iteration == 10 && keys.last.chain_key[0] == 0xAB);
    for (uint32_t e = 1; e <= DB_SENDER_KEEP_EPOCHS + 2u; e++) {
        DbSenderKey next = key;
        next.epoch = 1000u + e;
        CHECK(db_save_sender_key(db, &next, 200 + (int64_t)e) == ERR_OK);
    }
    memset(&keys, 0, sizeof(keys));
    CHECK(db_load_sender_keys(db, collect_key, &keys) == ERR_OK);
    CHECK(keys.count == (int)DB_SENDER_KEEP_EPOCHS && keys.last.epoch == 1000u + DB_SENDER_KEEP_EPOCHS + 2u);
    CHECK(db_insert_member(db, 5, 9) == ERR_OK);
    CHECK(db_delete_member(db, 5, 9) == ERR_OK);
    memset(&keys, 0, sizeof(keys));
    CHECK(db_load_sender_keys(db, collect_key, &keys) == ERR_OK);
    CHECK(keys.count == 0);
    key.epoch = 0;
    CHECK(db_save_sender_key(db, &key, 1) == ERR_INVALID_ARG);
    db_close(&db);
}

static void copy_file(const char *from, const char *to) {
    FILE *in = fopen(from, "rb");
    FILE *out = fopen(to, "wb");
    CHECK(in != NULL && out != NULL);
    static uint8_t buf[1u << 16];
    size_t got = 0;
    while (in != NULL && out != NULL && (got = fread(buf, 1, sizeof(buf), in)) > 0) {
        CHECK(fwrite(buf, 1, got, out) == got);
    }
    if (in != NULL) {
        fclose(in);
    }
    if (out != NULL) {
        fclose(out);
    }
}

static void test_wal_replay_after_crash(void) {
    TempDb t;
    temp_db_init(&t, "live.db");
    PageCipherKey key;
    DbCipher cipher = make_cipher(&key, 0x55);
    DbContext *db = NULL;
    CHECK(db_open_encrypted(t.path, &cipher, &db) == ERR_OK);
    if (db == NULL) {
        return;
    }
    fill_history(db, 1, 50);
    char copy[700];
    char copy_wal[720];
    snprintf(copy, sizeof(copy), "%s/crashed.db", t.dir);
    snprintf(copy_wal, sizeof(copy_wal), "%s-wal", copy);
    copy_file(t.path, copy);
    copy_file(t.wal, copy_wal);
    db_close(&db);

    DbContext *recovered = NULL;
    CHECK(db_open_encrypted(copy, &cipher, &recovered) == ERR_OK);
    if (recovered != NULL) {
        CHECK(count_page(recovered, 1) == 50);
        db_close(&recovered);
    }
    db_delete_files(copy);
    temp_db_remove(&t);
}

static void test_generation_orders_copies(void) {
    TempDb t;
    temp_db_init(&t, "guard.db");
    PageCipherKey key;
    DbCipher cipher = make_cipher(&key, 0x66);
    DbContext *db = NULL;
    uint64_t generation = 99;
    bool is_older = true;
    CHECK(db_open_encrypted(t.path, &cipher, &db) == ERR_OK);
    CHECK(db_file_path(db).len > 0);
    CHECK(db_get_generation(db, &generation) == ERR_OK && generation == 0);
    CHECK(db_is_older_copy(db, 10, &is_older) == ERR_OK && !is_older);
    db_close(&db);

    CHECK(db_open_encrypted(t.path, &cipher, &db) == ERR_OK);
    CHECK(db_is_older_copy(db, 1, &is_older) == ERR_OK && is_older);
    CHECK(db_advance_generation(db, 0, &generation) == ERR_OK && generation == 1);
    CHECK(db_advance_generation(db, 10, &generation) == ERR_OK && generation == 11);
    CHECK(db_advance_generation(db, 3, &generation) == ERR_OK && generation == 12);
    CHECK(db_advance_generation(db, (uint64_t)INT64_MAX, &generation) == ERR_LIMIT_REACHED);
    db_close(&db);

    CHECK(db_open_encrypted(t.path, &cipher, &db) == ERR_OK);
    CHECK(db_get_generation(db, &generation) == ERR_OK && generation == 12);
    CHECK(db_is_older_copy(db, 11, &is_older) == ERR_OK && !is_older);
    CHECK(db_is_older_copy(db, 12, &is_older) == ERR_OK && !is_older);
    CHECK(db_is_older_copy(db, 13, &is_older) == ERR_OK && is_older);
    db_close(&db);
    temp_db_remove(&t);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_no_plaintext_on_disk);
    RUN_TEST(test_wrong_key_is_refused);
    RUN_TEST(test_tampered_page_is_detected);
    RUN_TEST(test_wal_replay_after_crash);
    RUN_TEST(test_legacy_file_is_migrated);
    RUN_TEST(test_generation_orders_copies);
    RUN_TEST(test_search_semantics);
    RUN_TEST(test_sender_keys_table);
    return test_finish("test_db_crypt");
}
