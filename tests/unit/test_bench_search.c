#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "crypto/crypto.h"
#include "crypto/page_cipher.h"
#include "db/db.h"
#include "test_util.h"

// Part 10 acceptance: local full-text search over 100,000 messages answers
// in under 15 ms, on the real (encrypted) storage path.

#define BENCH_MESSAGES   100000u
#define BENCH_BUDGET_MS  15.0
#define BENCH_RUNS       7
#define BENCH_VOCABULARY 4096u

static uint64_t g_rng = 0x9E3779B97F4A7C15ull;

static uint32_t bench_rand(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)(g_rng >> 32);
}

// Synthetic words "w<n>": a Zipf-like skew (low ids common) gives both very
// frequent and very rare terms, the cases where search cost differs most.
static void bench_word(char *out, size_t cap) {
    uint32_t a = bench_rand() % BENCH_VOCABULARY;
    uint32_t b = bench_rand() % BENCH_VOCABULARY;
    snprintf(out, cap, "w%u", (a < b) ? a : b);
}

static void bench_body(char *out, size_t cap, uint64_t id) {
    size_t at = 0;
    uint32_t words = 4u + bench_rand() % 16u;
    for (uint32_t i = 0; i < words && at + 16u < cap; i++) {
        char word[16];
        bench_word(word, sizeof(word));
        int n = snprintf(out + at, cap - at, "%s ", word);
        at += (n > 0) ? (size_t)n : 0u;
    }
    if (id % 1000u == 0u) {
        snprintf(out + at, cap - at, "needle%llu", (unsigned long long)(id / 1000u));  // Rare, known term.
    } else if (at > 0) {
        out[at - 1u] = '\0';
    }
}

static void bench_fill(DbContext *db) {
    CHECK(db_upsert_user(db, 1, str_from_cstr("alice")) == ERR_OK);
    CHECK(db_upsert_channel(db, 1, str_from_cstr("general")) == ERR_OK);
    CHECK(db_begin(db) == ERR_OK);
    char body[256];
    for (uint64_t id = 1; id <= BENCH_MESSAGES; id++) {
        bench_body(body, sizeof(body), id);
        DbMessage msg = {0};
        msg.id = id;
        msg.channel_id = 1u + id % 8u;
        msg.author_id = 1;
        msg.body = str_from_cstr(body);
        msg.sent_at_ms = (int64_t)id;
        CHECK(db_insert_message(db, &msg, 0, NULL) == ERR_OK);
    }
    CHECK(db_commit(db) == ERR_OK);
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void count_hit(const DbMessage *msg, void *userdata) {
    (void)msg;
    (*(int *)userdata)++;
}

static int compare_double(const void *a, const void *b) {
    double x = *(const double *)a;
    double y = *(const double *)b;
    return (x > y) - (x < y);
}

// Median of BENCH_RUNS runs (the first warms the page cache, like the
// second keystroke in a real search box).
static void bench_query(DbContext *db, const char *query, int expect_min_hits) {
    double runs[BENCH_RUNS];
    int hits = 0;
    for (int i = 0; i < BENCH_RUNS; i++) {
        hits = 0;
        double start = now_ms();
        CHECK(db_search_messages(db, str_from_cstr(query), 50, count_hit, &hits) == ERR_OK);
        runs[i] = now_ms() - start;
    }
    qsort(runs, BENCH_RUNS, sizeof(runs[0]), compare_double);
    double median = runs[BENCH_RUNS / 2];
    fprintf(stderr, "  %-22s %3d hits  median %.3f ms  worst %.3f ms\n", query, hits, median, runs[BENCH_RUNS - 1]);
    CHECK(hits >= expect_min_hits);
    CHECK(median < BENCH_BUDGET_MS);
}

static void test_search_100k(void) {
    char dir[512];
    const char *base = getenv("TMPDIR");
    snprintf(dir, sizeof(dir), "%s/clack-bench-XXXXXX", (base != NULL && base[0] != '\0') ? base : "/tmp");
    CHECK(mkdtemp(dir) != NULL);
    char path[600];
    snprintf(path, sizeof(path), "%s/bench.db", dir);

    uint8_t master[PAGE_CIPHER_KEY_BYTES];
    crypto_random_bytes(master, sizeof(master));
    PageCipherKey key;
    CHECK(page_cipher_derive(master, &key) == ERR_OK);
    DbCipher cipher = {.seal = page_cipher_seal, .open = page_cipher_open, .ctx = &key};
    DbContext *db = NULL;
    CHECK(db_open_encrypted(path, &cipher, &db) == ERR_OK);
    if (db != NULL) {
        double start = now_ms();
        bench_fill(db);
        fprintf(stderr, "  indexed %u messages in %.0f ms\n", BENCH_MESSAGES, now_ms() - start);
        bench_query(db, "w1", 50);           // In a large share of all messages.
        bench_query(db, "w4000", 1);         // Rare.
        bench_query(db, "w2 w3", 50);        // Two common terms (AND).
        bench_query(db, "needle42", 1);      // Exactly one message.
        bench_query(db, "w40", 50);          // Prefix of the last word.
        bench_query(db, "nothinglikethis", 0);
        db_close(&db);
    }
    page_cipher_wipe(&key);
    db_delete_files(path);
    rmdir(dir);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_search_100k);
    return test_finish("test_bench_search");
}
