#include <stdlib.h>
#include <string.h>

#include "crypto/crypto.h"
#include "crypto/keychain.h"
#include "test_util.h"

#define TEST_SERVICE "app.clack.test"

static void test_keychain_rejects_bad_args(void) {
    uint8_t out[8];
    size_t len = 99;
    ByteSlice one = {(const uint8_t *)"s", 1};
    CHECK(keychain_save(NULL, str_from_cstr("a"), one) != ERR_OK);
    CHECK(keychain_save(TEST_SERVICE, str_from_cstr(""), one) != ERR_OK);
    CHECK(keychain_save(TEST_SERVICE, str_from_cstr("a"), (ByteSlice){NULL, 0}) != ERR_OK);
    uint8_t big[KEYCHAIN_MAX_SECRET_BYTES + 1u] = {0};
    CHECK(keychain_save(TEST_SERVICE, str_from_cstr("a"), (ByteSlice){big, sizeof(big)}) != ERR_OK);
    CHECK(keychain_load(TEST_SERVICE, str_from_cstr("a"), out, sizeof(out), NULL) != ERR_OK);
    CHECK(keychain_load(NULL, str_from_cstr("a"), out, sizeof(out), &len) != ERR_OK && len == 0);
}

static void test_keychain_roundtrip(void) {
    const char *skip = getenv("CLACK_SKIP_KEYCHAIN");
    if (skip != NULL && skip[0] == '1') {
        fprintf(stderr, "  (CLACK_SKIP_KEYCHAIN=1: skipped)\n");
        return;
    }
    if (!keychain_is_available()) {
        fprintf(stderr, "  (no keychain: skipped)\n");
        CHECK(keychain_save(TEST_SERVICE, str_from_cstr("x"), (ByteSlice){(const uint8_t *)"s", 1}) != ERR_OK);
        return;
    }
    uint8_t rnd[8];
    crypto_random_bytes(rnd, sizeof(rnd));
    char account[64];
    snprintf(account, sizeof(account), "test-%02x%02x%02x%02x@127.0.0.1:1", rnd[0], rnd[1], rnd[2], rnd[3]);
    StrSlice key = str_from_cstr(account);
    uint8_t secret[73];
    crypto_random_bytes(secret, sizeof(secret));
    uint8_t out[KEYCHAIN_MAX_SECRET_BYTES];
    size_t len = 0;
    CHECK(keychain_load(TEST_SERVICE, key, out, sizeof(out), &len) == ERR_NOT_FOUND);
    CHECK(keychain_save(TEST_SERVICE, key, (ByteSlice){secret, sizeof(secret)}) == ERR_OK);
    CHECK(keychain_load(TEST_SERVICE, key, out, sizeof(out), &len) == ERR_OK);
    CHECK(len == sizeof(secret) && memcmp(out, secret, len) == 0);

    secret[0] ^= 0xFF;
    CHECK(keychain_save(TEST_SERVICE, key, (ByteSlice){secret, sizeof(secret)}) == ERR_OK);
    CHECK(keychain_load(TEST_SERVICE, key, out, sizeof(out), &len) == ERR_OK && out[0] == secret[0]);
    CHECK(keychain_load(TEST_SERVICE, key, out, 8, &len) != ERR_OK);

    CHECK(keychain_delete(TEST_SERVICE, key) == ERR_OK);
    CHECK(keychain_load(TEST_SERVICE, key, out, sizeof(out), &len) == ERR_NOT_FOUND);
    CHECK(keychain_delete(TEST_SERVICE, key) == ERR_OK);
    crypto_wipe(out, sizeof(out));
}

int main(void) {
    if (crypto_init() != ERR_OK) {
        return 1;
    }
    RUN_TEST(test_keychain_rejects_bad_args);
    RUN_TEST(test_keychain_roundtrip);
    return test_finish("keychain");
}
