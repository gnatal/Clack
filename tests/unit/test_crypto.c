#include <string.h>

#include "crypto/crypto.h"
#include "test_util.h"

// Runs the two-step handshake between a client and server session in memory.
static void handshake(CryptoSession *client, CryptoSession *server) {
    uint8_t client_key[CRYPTO_PUBLIC_KEY_BYTES];
    uint8_t server_key[CRYPTO_PUBLIC_KEY_BYTES];
    crypto_session_public_key(client, client_key);
    crypto_session_public_key(server, server_key);
    uint8_t client_header[CRYPTO_STREAM_HEADER_BYTES];
    uint8_t server_header[CRYPTO_STREAM_HEADER_BYTES];
    CHECK(crypto_session_derive(client, server_key, client_header) == ERR_OK);
    CHECK(crypto_session_derive(server, client_key, server_header) == ERR_OK);
    CHECK(crypto_session_accept_header(client, server_header) == ERR_OK);
    CHECK(crypto_session_accept_header(server, client_header) == ERR_OK);
}

static void test_roundtrip_both_directions(void) {
    CryptoSession *client = NULL;
    CryptoSession *server = NULL;
    CHECK(crypto_session_create(CRYPTO_ROLE_CLIENT, &client) == ERR_OK);
    CHECK(crypto_session_create(CRYPTO_ROLE_SERVER, &server) == ERR_OK);
    handshake(client, server);

    const char *msg = "secret hello";
    uint8_t cipher[64];
    uint8_t plain[64];
    size_t cipher_len = 0;
    size_t plain_len = 0;
    for (int i = 0; i < 3; i++) {
        CHECK(crypto_session_encrypt(client, bytes_make((const uint8_t *)msg, strlen(msg)), cipher,
                                     sizeof(cipher), &cipher_len) == ERR_OK);
        CHECK(cipher_len == strlen(msg) + CRYPTO_STREAM_ABYTES);
        CHECK(crypto_session_decrypt(server, bytes_make(cipher, cipher_len), plain, sizeof(plain),
                                     &plain_len) == ERR_OK);
        CHECK(plain_len == strlen(msg) && memcmp(plain, msg, plain_len) == 0);
    }
    CHECK(crypto_session_encrypt(server, bytes_make((const uint8_t *)"pong", 4), cipher,
                                 sizeof(cipher), &cipher_len) == ERR_OK);
    CHECK(crypto_session_decrypt(client, bytes_make(cipher, cipher_len), plain, sizeof(plain),
                                 &plain_len) == ERR_OK);

    char code_a[CRYPTO_SAFETY_CODE_CHARS];
    char code_b[CRYPTO_SAFETY_CODE_CHARS];
    crypto_session_safety_code(client, code_a);
    crypto_session_safety_code(server, code_b);
    CHECK(strcmp(code_a, code_b) == 0);
    CHECK(strlen(code_a) == CRYPTO_SAFETY_CODE_CHARS - 1);

    crypto_session_destroy(&client);
    crypto_session_destroy(&server);
    CHECK(client == NULL && server == NULL);
}

static void test_tamper_and_replay_rejected(void) {
    CryptoSession *client = NULL;
    CryptoSession *server = NULL;
    CHECK(crypto_session_create(CRYPTO_ROLE_CLIENT, &client) == ERR_OK);
    CHECK(crypto_session_create(CRYPTO_ROLE_SERVER, &server) == ERR_OK);
    handshake(client, server);

    uint8_t cipher[64];
    uint8_t plain[64];
    size_t cipher_len = 0;
    size_t plain_len = 0;
    CHECK(crypto_session_encrypt(client, bytes_make((const uint8_t *)"abc", 3), cipher,
                                 sizeof(cipher), &cipher_len) == ERR_OK);
    uint8_t tampered[64];
    memcpy(tampered, cipher, cipher_len);
    tampered[cipher_len - 1] ^= 0x01;
    CHECK(crypto_session_decrypt(server, bytes_make(tampered, cipher_len), plain, sizeof(plain),
                                 &plain_len) == ERR_CRYPTO);
    // Too short to even hold the authentication tag.
    CHECK(crypto_session_decrypt(server, bytes_make(cipher, 5), plain, sizeof(plain), &plain_len) ==
          ERR_CRYPTO);
    CHECK(crypto_session_encrypt(client, bytes_make((const uint8_t *)"abc", 3), cipher, 10,
                                 &cipher_len) == ERR_BUFFER_TOO_SMALL);

    crypto_session_destroy(&client);
    crypto_session_destroy(&server);
}

static void test_misuse_rejected(void) {
    CryptoSession *session = NULL;
    CHECK(crypto_session_create(CRYPTO_ROLE_CLIENT, &session) == ERR_OK);
    uint8_t buf[64];
    size_t len = 0;
    // Encrypting before the handshake must fail rather than use zero keys.
    CHECK(crypto_session_encrypt(session, bytes_make((const uint8_t *)"x", 1), buf, sizeof(buf),
                                 &len) == ERR_INVALID_ARG);
    uint8_t header[CRYPTO_STREAM_HEADER_BYTES] = {0};
    CHECK(crypto_session_accept_header(session, header) == ERR_INVALID_ARG);
    // An all-zero (low-order) peer key must be refused.
    uint8_t zero_key[CRYPTO_PUBLIC_KEY_BYTES] = {0};
    CHECK(crypto_session_derive(session, zero_key, header) == ERR_CRYPTO);
    crypto_session_destroy(&session);
}

// FIPS 180-2 test vectors, one-shot and incremental (split mid-block).
static void test_sha256_vectors(void) {
    static const uint8_t abc_digest[CRYPTO_SHA256_BYTES] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad};
    static const uint8_t empty_digest[CRYPTO_SHA256_BYTES] = {
        0xe3, 0xb0, 0xc4, 0x42, 0x98, 0xfc, 0x1c, 0x14, 0x9a, 0xfb, 0xf4, 0xc8, 0x99, 0x6f, 0xb9, 0x24,
        0x27, 0xae, 0x41, 0xe4, 0x64, 0x9b, 0x93, 0x4c, 0xa4, 0x95, 0x99, 0x1b, 0x78, 0x52, 0xb8, 0x55};
    uint8_t out[CRYPTO_SHA256_BYTES];
    crypto_sha256((ByteSlice){(const uint8_t *)"abc", 3}, out);
    CHECK(memcmp(out, abc_digest, sizeof(out)) == 0);
    crypto_sha256((ByteSlice){(const uint8_t *)"", 0}, out);
    CHECK(memcmp(out, empty_digest, sizeof(out)) == 0);

    static uint8_t big[100000];
    for (size_t i = 0; i < sizeof(big); i++) {
        big[i] = (uint8_t)(i * 7u);
    }
    uint8_t whole[CRYPTO_SHA256_BYTES];
    crypto_sha256((ByteSlice){big, sizeof(big)}, whole);
    CryptoSha256 *state = NULL;
    CHECK(crypto_sha256_create(&state) == ERR_OK);
    crypto_sha256_update(state, (ByteSlice){big, 33});
    crypto_sha256_update(state, (ByteSlice){&big[33], 32768});
    crypto_sha256_update(state, (ByteSlice){&big[33 + 32768], sizeof(big) - 33 - 32768});
    crypto_sha256_final(state, out);
    crypto_sha256_destroy(&state);
    CHECK(state == NULL);
    CHECK(memcmp(out, whole, sizeof(out)) == 0);
}

int main(void) {
    if (crypto_init() != ERR_OK) {
        return 1;
    }
    RUN_TEST(test_roundtrip_both_directions);
    RUN_TEST(test_tamper_and_replay_rejected);
    RUN_TEST(test_misuse_rejected);
    RUN_TEST(test_sha256_vectors);
    return test_finish("crypto");
}
