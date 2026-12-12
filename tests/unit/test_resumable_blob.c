#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blob_store.h"
#include "core/attachment.h"
#include "crypto/crypto.h"
#include "platform/plat_fs.h"
#include "test_util.h"

static void make_temp_dir(char *out, size_t cap, const char *tag) {
    uint8_t rnd[8] = {0};
    crypto_random_bytes(rnd, sizeof(rnd));
    char hex[17] = {0};
    for (size_t i = 0; i < sizeof(rnd); i++) {
        snprintf(hex + i * 2u, 3u, "%02x", rnd[i]);
    }
    snprintf(out, cap, "/tmp/clack_%s_%s", tag, hex);
}

static void remove_dir_tree(const char *dir) {
    PlatDir *d = NULL;
    if (plat_dir_open(dir, &d) == ERR_OK) {
        const char *name = NULL;
        while ((name = plat_dir_next(d)) != NULL) {
            char p[1024];
            snprintf(p, sizeof(p), "%s/%s", dir, name);
            plat_unlink(p);
        }
        plat_dir_close(&d);
    }
    plat_rmdir(dir);
}

static void test_resume_happy_path(void) {
    char dir[256];
    make_temp_dir(dir, sizeof(dir), "resume_ok");
    BlobStore *store = NULL;
    CHECK(blob_store_open(dir, &store) == ERR_OK);

    const size_t total = 81920u;
    uint8_t *payload = malloc(total);
    CHECK(payload != NULL);
    for (size_t i = 0; i < total; i++) {
        payload[i] = (uint8_t)((i * 37u + 13u) & 0xFFu);
    }
    uint8_t sha[ATTACH_SHA256_BYTES];
    crypto_sha256(bytes_make(payload, total), sha);

    // Session 1: upload first 32768 bytes, then disconnect (suspend).
    uint64_t resume_offset = 999u;
    BlobWriter *w = NULL;
    CHECK(blob_writer_begin_resumable(store, 42u, sha, total, &resume_offset, &w) == ERR_OK);
    CHECK(resume_offset == 0u);
    CHECK(blob_writer_append(w, 0u, bytes_make(payload, 32768u)) == ERR_OK);
    CHECK(blob_writer_written(w) == 32768u);
    blob_writer_suspend(&w);
    CHECK(w == NULL);

    // Not published yet.
    uint64_t stored_size = 0;
    CHECK(blob_store_stat(store, sha, &stored_size) == ERR_NOT_FOUND);

    // Session 2: reconnect and resume from 32768.
    CHECK(blob_writer_begin_resumable(store, 42u, sha, total, &resume_offset, &w) == ERR_OK);
    CHECK(resume_offset == 32768u);
    CHECK(blob_writer_written(w) == 32768u);
    // Out-of-order offset must be rejected.
    CHECK(blob_writer_append(w, 0u, bytes_make(payload, 1024u)) == ERR_INTEGRITY);
    // Send remaining chunks in order.
    CHECK(blob_writer_append(w, 32768u, bytes_make(payload + 32768u, 32768u)) == ERR_OK);
    CHECK(blob_writer_append(w, 65536u, bytes_make(payload + 65536u, total - 65536u)) == ERR_OK);
    CHECK(blob_writer_finish(&w) == ERR_OK);
    CHECK(w == NULL);

    CHECK(blob_store_stat(store, sha, &stored_size) == ERR_OK);
    CHECK(stored_size == total);

    free(payload);
    blob_store_close(&store);
    remove_dir_tree(dir);
}

static void test_resume_tampered_rejected(void) {
    char dir[256];
    make_temp_dir(dir, sizeof(dir), "resume_bad");
    BlobStore *store = NULL;
    CHECK(blob_store_open(dir, &store) == ERR_OK);

    uint8_t payload[4096];
    for (size_t i = 0; i < sizeof(payload); i++) {
        payload[i] = (uint8_t)(i & 0xFFu);
    }
    uint8_t sha[ATTACH_SHA256_BYTES];
    crypto_sha256(bytes_make(payload, sizeof(payload)), sha);

    uint64_t resume_offset = 0;
    BlobWriter *w = NULL;
    CHECK(blob_writer_begin_resumable(store, 7u, sha, sizeof(payload), &resume_offset, &w) == ERR_OK);
    CHECK(blob_writer_append(w, 0u, bytes_make(payload, 2048u)) == ERR_OK);
    blob_writer_suspend(&w);

    // Resume and flip one byte in the second half.
    CHECK(blob_writer_begin_resumable(store, 7u, sha, sizeof(payload), &resume_offset, &w) == ERR_OK);
    CHECK(resume_offset == 2048u);
    uint8_t bad_tail[2048];
    memcpy(bad_tail, payload + 2048u, sizeof(bad_tail));
    bad_tail[100] ^= 0x01u;
    CHECK(blob_writer_append(w, 2048u, bytes_make(bad_tail, sizeof(bad_tail))) == ERR_OK);
    CHECK(blob_writer_finish(&w) == ERR_INTEGRITY);
    CHECK(w == NULL);

    uint64_t stored_size = 0;
    CHECK(blob_store_stat(store, sha, &stored_size) == ERR_NOT_FOUND);

    blob_store_close(&store);
    remove_dir_tree(dir);
}

static void test_resume_per_user_isolation(void) {
    char dir[256];
    make_temp_dir(dir, sizeof(dir), "resume_iso");
    BlobStore *store = NULL;
    CHECK(blob_store_open(dir, &store) == ERR_OK);

    uint8_t payload[2048];
    memset(payload, 0x5A, sizeof(payload));
    uint8_t sha[ATTACH_SHA256_BYTES];
    crypto_sha256(bytes_make(payload, sizeof(payload)), sha);

    uint64_t off1 = 0, off2 = 0;
    BlobWriter *w1 = NULL, *w2 = NULL;
    CHECK(blob_writer_begin_resumable(store, 1u, sha, sizeof(payload), &off1, &w1) == ERR_OK);
    CHECK(blob_writer_append(w1, 0u, bytes_make(payload, 1024u)) == ERR_OK);
    blob_writer_suspend(&w1);

    // User 2 must start from 0 (proof of possession per user).
    CHECK(blob_writer_begin_resumable(store, 2u, sha, sizeof(payload), &off2, &w2) == ERR_OK);
    CHECK(off2 == 0u);
    blob_writer_abort(&w2);

    // User 1 still resumes at 1024.
    CHECK(blob_writer_begin_resumable(store, 1u, sha, sizeof(payload), &off1, &w1) == ERR_OK);
    CHECK(off1 == 1024u);
    blob_writer_abort(&w1);

    blob_store_close(&store);
    remove_dir_tree(dir);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    test_resume_happy_path();
    test_resume_tampered_rejected();
    test_resume_per_user_isolation();
    return test_finish("resumable_blob");
}
