#include <string.h>

#include "crypto/media_crypto.h"
#include "test_util.h"

static void make_pair(uint64_t call_id, MediaCrypto **out_a, MediaCrypto **out_b) {
    CHECK(media_crypto_create(CRYPTO_ROLE_CLIENT, out_a) == ERR_OK);
    CHECK(media_crypto_create(CRYPTO_ROLE_SERVER, out_b) == ERR_OK);
    uint8_t pk_a[CRYPTO_PUBLIC_KEY_BYTES];
    uint8_t pk_b[CRYPTO_PUBLIC_KEY_BYTES];
    media_crypto_public_key(*out_a, pk_a);
    media_crypto_public_key(*out_b, pk_b);
    CHECK(media_crypto_derive(*out_a, call_id, pk_b) == ERR_OK);
    CHECK(media_crypto_derive(*out_b, call_id, pk_a) == ERR_OK);
}

static void test_roundtrip_and_safety_code(void) {
    MediaCrypto *alice = NULL;
    MediaCrypto *bob = NULL;
    make_pair(42, &alice, &bob);

    char code_a[CRYPTO_SAFETY_CODE_CHARS];
    char code_b[CRYPTO_SAFETY_CODE_CHARS];
    media_crypto_safety_code(alice, code_a);
    media_crypto_safety_code(bob, code_b);
    CHECK(code_a[0] != '\0');
    CHECK(strcmp(code_a, code_b) == 0);

    const uint8_t msg[] = "hello encrypted opus frame";
    uint8_t wire[MEDIA_CRYPTO_MAX_DATAGRAM];
    size_t wire_len = 0;
    CHECK(media_crypto_seal(alice, MEDIA_FLAG_VIDEO, bytes_make(msg, sizeof(msg)),
                            wire, sizeof(wire), &wire_len) == ERR_OK);
    CHECK(wire_len == sizeof(msg) + MEDIA_CRYPTO_OVERHEAD);

    uint8_t plain[MEDIA_CRYPTO_MAX_PAYLOAD];
    size_t plain_len = 0;
    uint8_t flags = 0;
    uint64_t seq = 0;
    CHECK(media_crypto_open(bob, bytes_make(wire, wire_len), &flags, &seq,
                            plain, sizeof(plain), &plain_len) == ERR_OK);
    CHECK(flags == MEDIA_FLAG_VIDEO);
    CHECK(seq == 1);
    CHECK(plain_len == sizeof(msg) && memcmp(plain, msg, sizeof(msg)) == 0);

    media_crypto_destroy(&alice);
    media_crypto_destroy(&bob);
    CHECK(alice == NULL && bob == NULL);
}

static void test_tamper_and_wrong_call_id_rejected(void) {
    MediaCrypto *alice = NULL;
    MediaCrypto *bob = NULL;
    make_pair(99, &alice, &bob);

    const uint8_t msg[] = "voice packet";
    uint8_t wire[MEDIA_CRYPTO_MAX_DATAGRAM];
    size_t wire_len = 0;
    CHECK(media_crypto_seal(alice, 0, bytes_make(msg, sizeof(msg)),
                            wire, sizeof(wire), &wire_len) == ERR_OK);

    uint8_t out[MEDIA_CRYPTO_MAX_PAYLOAD];
    size_t out_len = 0;

    // Flip header flag (AAD tampering).
    uint8_t bad_aad[MEDIA_CRYPTO_MAX_DATAGRAM];
    memcpy(bad_aad, wire, wire_len);
    bad_aad[1] ^= 0x01u;
    CHECK(media_crypto_open(bob, bytes_make(bad_aad, wire_len), NULL, NULL,
                            out, sizeof(out), &out_len) == ERR_CRYPTO);

    // Flip ciphertext byte.
    uint8_t bad_ct[MEDIA_CRYPTO_MAX_DATAGRAM];
    memcpy(bad_ct, wire, wire_len);
    bad_ct[MEDIA_CRYPTO_HEADER_BYTES] ^= 0x80u;
    CHECK(media_crypto_open(bob, bytes_make(bad_ct, wire_len), NULL, NULL,
                            out, sizeof(out), &out_len) == ERR_CRYPTO);

    // Wrong call_id.
    uint8_t bad_id[MEDIA_CRYPTO_MAX_DATAGRAM];
    memcpy(bad_id, wire, wire_len);
    bad_id[9] ^= 0x01u;
    CHECK(media_crypto_open(bob, bytes_make(bad_id, wire_len), NULL, NULL,
                            out, sizeof(out), &out_len) == ERR_CRYPTO);

    // Truncated packet.
    CHECK(media_crypto_open(bob, bytes_make(wire, MEDIA_CRYPTO_OVERHEAD - 1), NULL, NULL,
                            out, sizeof(out), &out_len) == ERR_CRYPTO);

    // Original untouched packet still succeeds (failed attempts must not advance replay window).
    CHECK(media_crypto_open(bob, bytes_make(wire, wire_len), NULL, NULL,
                            out, sizeof(out), &out_len) == ERR_OK);

    media_crypto_destroy(&alice);
    media_crypto_destroy(&bob);
}

static void test_replay_window_and_reordering(void) {
    MediaCrypto *alice = NULL;
    MediaCrypto *bob = NULL;
    make_pair(7, &alice, &bob);

    uint8_t pkts[70][64];
    size_t lens[70];
    for (int i = 0; i < 70; i++) {
        uint8_t payload[4] = {(uint8_t)i, 1, 2, 3};
        CHECK(media_crypto_seal(alice, 0, bytes_make(payload, sizeof(payload)),
                                pkts[i], sizeof(pkts[i]), &lens[i]) == ERR_OK);
    }

    uint8_t out[64];
    size_t out_len = 0;
    // Out-of-order delivery within 64-packet window succeeds.
    CHECK(media_crypto_open(bob, bytes_make(pkts[2], lens[2]), NULL, NULL, out, sizeof(out), &out_len) == ERR_OK);
    CHECK(media_crypto_open(bob, bytes_make(pkts[0], lens[0]), NULL, NULL, out, sizeof(out), &out_len) == ERR_OK);
    CHECK(media_crypto_open(bob, bytes_make(pkts[1], lens[1]), NULL, NULL, out, sizeof(out), &out_len) == ERR_OK);
    // Replay of already-accepted packet is rejected.
    CHECK(media_crypto_open(bob, bytes_make(pkts[1], lens[1]), NULL, NULL, out, sizeof(out), &out_len) == ERR_CRYPTO);
    // Jump ahead past 64 packets -> seq 4 falls outside window and must be rejected.
    CHECK(media_crypto_open(bob, bytes_make(pkts[69], lens[69]), NULL, NULL, out, sizeof(out), &out_len) == ERR_OK);
    CHECK(media_crypto_open(bob, bytes_make(pkts[4], lens[4]), NULL, NULL, out, sizeof(out), &out_len) == ERR_CRYPTO);
    // Packet inside window (69 - 10 = 59) still accepted once, then rejected on replay.
    CHECK(media_crypto_open(bob, bytes_make(pkts[59], lens[59]), NULL, NULL, out, sizeof(out), &out_len) == ERR_OK);
    CHECK(media_crypto_open(bob, bytes_make(pkts[59], lens[59]), NULL, NULL, out, sizeof(out), &out_len) == ERR_CRYPTO);

    media_crypto_destroy(&alice);
    media_crypto_destroy(&bob);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_roundtrip_and_safety_code);
    RUN_TEST(test_tamper_and_wrong_call_id_rejected);
    RUN_TEST(test_replay_window_and_reordering);
    return test_finish("media_crypto");
}
