// Part 16: document keys, key shares, sealed+signed doc ops and the sealed
// personal sidebar layout.

#include <string.h>

#include "crypto/crypto.h"
#include "crypto/doc_keys.h"
#include "test_util.h"

static E2eeIdentity g_alice;
static E2eeIdentity g_bob;
static E2eeIdentity g_eve;

static void test_share_roundtrip_and_binding(void) {
    DocKey key;
    doc_key_generate(3, &key);
    CHECK(key.key_id != 0 && key.epoch == 3);
    uint8_t sealed[DOC_SHARE_SEALED_BYTES];
    size_t len = 0;
    CHECK(doc_share_seal(&g_alice, 1, &g_bob.pub, 2, 50, &key, sealed, sizeof(sealed), &len) == ERR_OK);
    CHECK(len == DOC_SHARE_SEALED_BYTES);
    DocKey got;
    CHECK(doc_share_open(&g_bob, 2, &g_alice.pub, 1, 50, key.key_id, bytes_make(sealed, len), &got) == ERR_OK);
    CHECK(got.key_id == key.key_id && got.epoch == 3 && memcmp(got.key, key.key, DOC_KEY_BYTES) == 0);
    // Bound to the channel, the key id, the recipient and the sender.
    CHECK(doc_share_open(&g_bob, 2, &g_alice.pub, 1, 51, key.key_id, bytes_make(sealed, len), &got) != ERR_OK);
    CHECK(doc_share_open(&g_bob, 2, &g_alice.pub, 1, 50, key.key_id + 1u, bytes_make(sealed, len), &got) != ERR_OK);
    CHECK(doc_share_open(&g_eve, 3, &g_alice.pub, 1, 50, key.key_id, bytes_make(sealed, len), &got) != ERR_OK);
    CHECK(doc_share_open(&g_bob, 2, &g_eve.pub, 3, 50, key.key_id, bytes_make(sealed, len), &got) != ERR_OK);
    sealed[len - 1u] ^= 1u;
    CHECK(doc_share_open(&g_bob, 2, &g_alice.pub, 1, 50, key.key_id, bytes_make(sealed, len), &got) != ERR_OK);
    doc_key_wipe(&key);
    doc_key_wipe(&got);
}

static void test_op_seal_open_and_tamper(void) {
    DocKey key;
    doc_key_generate(1, &key);
    DocOpContext ctx = {.channel_id = 9, .doc_id = 77, .doc_kind = 1, .author_id = 1};
    const char *plain = "\x01\x00\x01hello";
    static uint8_t sealed[16384];
    size_t len = 0;
    CHECK(doc_op_seal(&g_alice, &ctx, &key, bytes_make((const uint8_t *)plain, 8), sealed, sizeof(sealed), &len) ==
          ERR_OK);
    CHECK(len == 8u + DOC_OP_OVERHEAD);
    uint8_t out[64];
    size_t out_len = 0;
    CHECK(doc_op_open(&g_alice.pub, &ctx, &key, bytes_make(sealed, len), out, sizeof(out), &out_len) == ERR_OK);
    CHECK(out_len == 8 && memcmp(out, plain, 8) == 0);

    DocOpContext other = ctx;
    other.doc_id = 78;  // Replayed into another document.
    CHECK(doc_op_open(&g_alice.pub, &other, &key, bytes_make(sealed, len), out, sizeof(out), &out_len) != ERR_OK);
    other = ctx;
    other.author_id = 3;  // Claimed by someone else.
    CHECK(doc_op_open(&g_eve.pub, &other, &key, bytes_make(sealed, len), out, sizeof(out), &out_len) != ERR_OK);
    CHECK(doc_op_open(&g_bob.pub, &ctx, &key, bytes_make(sealed, len), out, sizeof(out), &out_len) != ERR_OK);
    // A key holder who is not the author cannot forge the author's ops.
    static uint8_t forged[16384];
    size_t forged_len = 0;
    CHECK(doc_op_seal(&g_eve, &ctx, &key, bytes_make((const uint8_t *)plain, 8), forged, sizeof(forged),
                      &forged_len) == ERR_OK);
    CHECK(doc_op_open(&g_alice.pub, &ctx, &key, bytes_make(forged, forged_len), out, sizeof(out), &out_len) !=
          ERR_OK);
    for (size_t i = 0; i < len; i += 7) {
        sealed[i] ^= 0x40u;
        CHECK(doc_op_open(&g_alice.pub, &ctx, &key, bytes_make(sealed, len), out, sizeof(out), &out_len) != ERR_OK);
        sealed[i] ^= 0x40u;
    }
    CHECK(doc_op_open(&g_alice.pub, &ctx, &key, bytes_make(sealed, len - 1u), out, sizeof(out), &out_len) != ERR_OK);
    DocKey wrong;
    doc_key_generate(1, &wrong);
    CHECK(doc_op_open(&g_alice.pub, &ctx, &wrong, bytes_make(sealed, len), out, sizeof(out), &out_len) != ERR_OK);
    static uint8_t huge[DOC_OP_MAX_PLAIN_BYTES + 1];
    CHECK(doc_op_seal(&g_alice, &ctx, &key, bytes_make(huge, sizeof(huge)), sealed, sizeof(sealed), &len) != ERR_OK);
    doc_key_wipe(&key);
    doc_key_wipe(&wrong);
}

static void test_sidebar_blob(void) {
    const uint8_t plain[] = {1, 0, 0, 0, 0, 0};
    uint8_t sealed[64];
    size_t len = 0;
    CHECK(doc_sidebar_seal(&g_alice, 1, 5, bytes_make(plain, sizeof(plain)), sealed, sizeof(sealed), &len) == ERR_OK);
    uint8_t out[64];
    size_t out_len = 0;
    CHECK(doc_sidebar_open(&g_alice, 1, 5, bytes_make(sealed, len), out, sizeof(out), &out_len) == ERR_OK);
    CHECK(out_len == sizeof(plain) && memcmp(out, plain, sizeof(plain)) == 0);
    CHECK(doc_sidebar_open(&g_alice, 1, 6, bytes_make(sealed, len), out, sizeof(out), &out_len) != ERR_OK);  // Rollback.
    CHECK(doc_sidebar_open(&g_bob, 1, 5, bytes_make(sealed, len), out, sizeof(out), &out_len) != ERR_OK);
    CHECK(doc_sidebar_open(&g_alice, 2, 5, bytes_make(sealed, len), out, sizeof(out), &out_len) != ERR_OK);
}

int main(void) {
    if (crypto_init() != ERR_OK) {
        return 1;
    }
    CHECK(e2ee_identity_generate(&g_alice) == ERR_OK);
    CHECK(e2ee_identity_generate(&g_bob) == ERR_OK);
    CHECK(e2ee_identity_generate(&g_eve) == ERR_OK);
    RUN_TEST(test_share_roundtrip_and_binding);
    RUN_TEST(test_op_seal_open_and_tamper);
    RUN_TEST(test_sidebar_blob);
    e2ee_identity_wipe(&g_alice);
    e2ee_identity_wipe(&g_bob);
    e2ee_identity_wipe(&g_eve);
    return test_finish("doc_keys");
}
