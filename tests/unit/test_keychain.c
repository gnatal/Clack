// The OS keychain wrapper (Part 5): a round trip under a throwaway account
// name. Skipped (passes) where no keychain is available, e.g. CI on Linux,
// or with CLACK_SKIP_KEYCHAIN=1 when the keychain is locked.

#include <stdlib.h>
#include <string.h>

#include "crypto/crypto.h"
#include "crypto/keychain.h"
#include "test_util.h"

#define TEST_SERVICE "app.clack.test"

static void test_keychain_roundtrip(void) {
    const char *skip = getenv("CLACK_SKIP_KEYCHAIN");
    if (!keychain_is_available() || (skip != NULL && skip[0] == '1')) {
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

    secret[0] ^= 0xFF;  // Saving again replaces the item.
    CHECK(keychain_save(TEST_SERVICE, key, (ByteSlice){secret, sizeof(secret)}) == ERR_OK);
    CHECK(keychain_load(TEST_SERVICE, key, out, sizeof(out), &len) == ERR_OK && out[0] == secret[0]);
    CHECK(keychain_load(TEST_SERVICE, key, out, 8, &len) != ERR_OK);  // Too small: never truncated.

    CHECK(keychain_delete(TEST_SERVICE, key) == ERR_OK);
    CHECK(keychain_load(TEST_SERVICE, key, out, sizeof(out), &len) == ERR_NOT_FOUND);
    CHECK(keychain_delete(TEST_SERVICE, key) == ERR_OK);  // Deleting nothing is not an error.
    crypto_wipe(out, sizeof(out));
}

int main(void) {
    if (crypto_init() != ERR_OK) {
        return 1;
    }
    RUN_TEST(test_keychain_roundtrip);
    return test_finish("keychain");
}
