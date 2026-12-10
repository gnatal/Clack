// Part 15 unit tests: TOTP two-factor codes (crypto/totp.h) against the
// RFC 4226 / RFC 6238 test vectors, replay protection, base32, the
// provisioning URI, and the QR encoder that shows it (core/qr.h).
//
// HMAC-SHA1 needs OpenSSL: without it the code tests are skipped (and the
// hub does not offer 2FA), the rest still run.

#include <stdio.h>
#include <string.h>

#include "core/qr.h"
#include "core/str.h"
#include "crypto/totp.h"
#include "test_util.h"

static const uint8_t RFC_SECRET[20] = {'1', '2', '3', '4', '5', '6', '7', '8', '9', '0',
                                       '1', '2', '3', '4', '5', '6', '7', '8', '9', '0'};

static void test_hotp_rfc4226(void) {
    static const uint32_t EXPECTED[10] = {755224, 287082, 359152, 969429, 338314,
                                          254676, 287922, 162583, 399871, 520489};
    for (uint64_t counter = 0; counter < 10u; counter++) {
        uint32_t code = 0;
        CHECK(totp_hotp(RFC_SECRET, sizeof(RFC_SECRET), counter, 6, &code) == ERR_OK);
        CHECK(code == EXPECTED[counter]);
    }
    uint32_t code = 0;
    CHECK(totp_hotp(RFC_SECRET, sizeof(RFC_SECRET), 0, 5, &code) == ERR_INVALID_ARG);
    CHECK(totp_hotp(RFC_SECRET, sizeof(RFC_SECRET), 0, 9, &code) == ERR_INVALID_ARG);
    CHECK(totp_hotp(NULL, 0, 0, 6, &code) == ERR_INVALID_ARG);
}

static void test_totp_rfc6238(void) {
    // Appendix B, SHA1 column (8 digits).
    static const struct {
        int64_t unix_seconds;
        uint32_t code;
    } VECTORS[] = {
        {59, 94287082u},         {1111111109, 7081804u},  {1111111111, 14050471u},
        {1234567890, 89005924u}, {2000000000, 69279037u}, {20000000000, 65353130u},
    };
    for (size_t i = 0; i < sizeof(VECTORS) / sizeof(VECTORS[0]); i++) {
        uint32_t code = 0;
        uint64_t step = totp_step_at(VECTORS[i].unix_seconds);
        CHECK(totp_hotp(RFC_SECRET, sizeof(RFC_SECRET), step, 8, &code) == ERR_OK);
        CHECK(code == VECTORS[i].code);
    }
    CHECK(totp_step_at(59) == 1u);
    CHECK(totp_step_at(0) == 0u);
    CHECK(totp_step_at(-5) == 0u);
}

static void test_verify_window_and_replay(void) {
    const int64_t now = 1111111111;
    uint64_t step_now = totp_step_at(now);
    uint32_t code_now = 0;
    uint32_t code_prev = 0;
    uint32_t code_far = 0;
    CHECK(totp_code(RFC_SECRET, step_now, &code_now) == ERR_OK);
    CHECK(totp_code(RFC_SECRET, step_now - 1u, &code_prev) == ERR_OK);
    CHECK(totp_code(RFC_SECRET, step_now + 5u, &code_far) == ERR_OK);

    uint64_t used = 0;
    CHECK(totp_verify(RFC_SECRET, code_now, now, 0, &used) == ERR_OK);
    CHECK(used == step_now);
    // The same code cannot be used twice.
    uint64_t again = 0;
    CHECK(totp_verify(RFC_SECRET, code_now, now, used, &again) == ERR_AUTH_FAILED);
    // One step of drift is accepted, five are not.
    CHECK(totp_verify(RFC_SECRET, code_prev, now, 0, &again) == ERR_OK && again == step_now - 1u);
    CHECK(totp_verify(RFC_SECRET, code_far, now, 0, &again) == ERR_AUTH_FAILED);
    // An older code after a newer one was used is a replay too.
    CHECK(totp_verify(RFC_SECRET, code_prev, now, step_now, &again) == ERR_AUTH_FAILED);
    CHECK(totp_verify(RFC_SECRET, TOTP_MODULUS, now, 0, &again) == ERR_INVALID_ARG);
}

static void test_base32(void) {
    char out[64];
    CHECK(totp_base32_encode((const uint8_t *)"foobar", 6, out, sizeof(out)) == ERR_OK);
    CHECK(strcmp(out, "MZXW6YTBOI") == 0);
    CHECK(totp_base32_encode((const uint8_t *)"f", 1, out, sizeof(out)) == ERR_OK);
    CHECK(strcmp(out, "MY") == 0);
    CHECK(totp_base32_encode(RFC_SECRET, sizeof(RFC_SECRET), out, sizeof(out)) == ERR_OK);
    CHECK(strcmp(out, "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ") == 0);
    CHECK(strlen(out) == TOTP_BASE32_CHARS);
    char tiny[32];  // 32 characters need 33 bytes.
    CHECK(totp_base32_encode(RFC_SECRET, sizeof(RFC_SECRET), tiny, sizeof(tiny)) == ERR_BUFFER_TOO_SMALL);
}

static void test_provisioning_uri(void) {
    char uri[TOTP_MAX_URI_BYTES];
    CHECK(totp_provisioning_uri(RFC_SECRET, str_from_cstr("Clack hub"), str_from_cstr("ana&co"), uri,
                                sizeof(uri)) == ERR_OK);
    CHECK(strcmp(uri, "otpauth://totp/Clack%20hub:ana%26co?secret=GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ"
                      "&issuer=Clack%20hub") == 0);
    char small[40];
    CHECK(totp_provisioning_uri(RFC_SECRET, str_from_cstr("Clack"), str_from_cstr("ana"), small,
                                sizeof(small)) == ERR_BUFFER_TOO_SMALL);
    CHECK(small[0] == '\0');  // No partial secret left behind.
    CHECK(totp_provisioning_uri(RFC_SECRET, str_from_cstr(""), str_from_cstr("ana"), uri, sizeof(uri)) ==
          ERR_INVALID_ARG);
    CHECK(totp_provisioning_uri(RFC_SECRET, str_from_cstr("x"), str_from_cstr("bad\xc3"), uri, sizeof(uri)) ==
          ERR_INVALID_ARG);
}

static void test_parse_code(void) {
    uint32_t code = 0;
    CHECK(totp_parse_code(str_from_cstr("123456"), &code) && code == 123456u);
    CHECK(totp_parse_code(str_from_cstr("012 345"), &code) && code == 12345u);
    CHECK(totp_parse_code(str_from_cstr("123-456"), &code) && code == 123456u);
    CHECK(!totp_parse_code(str_from_cstr("12345"), &code));
    CHECK(!totp_parse_code(str_from_cstr("1234567"), &code));
    CHECK(!totp_parse_code(str_from_cstr("12a456"), &code));
    CHECK(!totp_parse_code(str_from_cstr(""), &code));
}

// ---------------------------------------------------------------------------
// QR: decode what the encoder drew (format bits and a version 1..2 byte
// segment), so the test does not trust the encoder's own tables.
// ---------------------------------------------------------------------------

// Level M format words (after the 0x5412 mask), ISO/IEC 18004 table C.1.
static const uint16_t QR_FORMAT_M[8] = {0x5412, 0x5125, 0x5E7C, 0x5B4B, 0x45F9, 0x40CE, 0x4F97, 0x4AA0};

static uint16_t qr_read_bits(const QrCode *qr, const uint32_t (*cells)[2], size_t count) {
    uint32_t value = 0;
    for (size_t i = 0; i < count; i++) {
        value = (value << 1) | (qr_is_dark(qr, cells[i][0], cells[i][1]) ? 1u : 0u);
    }
    return (uint16_t)value;
}

// Both copies of the 15 format bits, most significant first, as {x, y}.
static void qr_check_format(const QrCode *qr) {
    uint32_t s = qr->size;
    const uint32_t first[15][2] = {{0, 8}, {1, 8}, {2, 8}, {3, 8}, {4, 8}, {5, 8}, {7, 8}, {8, 8},
                                   {8, 7}, {8, 5}, {8, 4}, {8, 3}, {8, 2}, {8, 1}, {8, 0}};
    uint32_t second[15][2];
    for (uint32_t i = 0; i < 7u; i++) {
        second[i][0] = 8;
        second[i][1] = s - 1u - i;
    }
    for (uint32_t i = 0; i < 8u; i++) {
        second[7u + i][0] = s - 8u + i;
        second[7u + i][1] = 8;
    }
    uint16_t a = qr_read_bits(qr, first, 15);
    uint16_t b = qr_read_bits(qr, (const uint32_t (*)[2])second, 15);
    CHECK(a == b);
    CHECK(qr->mask < 8u && a == QR_FORMAT_M[qr->mask]);
    CHECK(qr_is_dark(qr, 8, s - 8u));  // The dark module.
}

static bool qr_is_function(const QrCode *qr, uint32_t x, uint32_t y) {
    uint32_t s = qr->size;
    bool is_finder = (x < 9u && y < 9u) || (x >= s - 8u && y < 9u) || (x < 9u && y >= s - 8u);
    bool is_timing = x == 6u || y == 6u;
    bool is_align = qr->version == 2u && x >= 16u && x <= 20u && y >= 16u && y <= 20u;
    return is_finder || is_timing || is_align;
}

static bool qr_mask_bit(uint32_t mask, uint32_t x, uint32_t y) {
    uint32_t i = y;
    uint32_t j = x;
    switch (mask) {
    case 0: return (i + j) % 2u == 0u;
    case 1: return i % 2u == 0u;
    case 2: return j % 3u == 0u;
    case 3: return (i + j) % 3u == 0u;
    case 4: return (i / 2u + j / 3u) % 2u == 0u;
    case 5: return (i * j) % 2u + (i * j) % 3u == 0u;
    case 6: return ((i * j) % 2u + (i * j) % 3u) % 2u == 0u;
    default: return ((i + j) % 2u + (i * j) % 3u) % 2u == 0u;
    }
}

// Reads the first `count` data codewords in the standard zigzag order.
static void qr_read_codewords(const QrCode *qr, uint8_t *out, size_t count) {
    memset(out, 0, count);
    size_t bit = 0;
    bool is_upward = true;
    for (int32_t right = (int32_t)qr->size - 1; right >= 1 && bit < count * 8u; right -= 2) {
        if (right == 6) {
            right = 5;  // Skip the vertical timing column.
        }
        for (uint32_t n = 0; n < qr->size; n++) {
            uint32_t y = is_upward ? qr->size - 1u - n : n;
            for (int32_t dx = 0; dx < 2; dx++) {
                uint32_t x = (uint32_t)(right - dx);
                if (qr_is_function(qr, x, y) || bit >= count * 8u) {
                    continue;
                }
                bool is_dark = qr_is_dark(qr, x, y) != qr_mask_bit(qr->mask, x, y);
                if (is_dark) {
                    out[bit / 8u] = (uint8_t)(out[bit / 8u] | (0x80u >> (bit % 8u)));
                }
                bit++;
            }
        }
        is_upward = !is_upward;
    }
}

static void qr_check_payload(const char *text, uint32_t version) {
    QrCode qr = {0};
    StrSlice s = str_from_cstr(text);
    CHECK(qr_encode_bytes(bytes_make((const uint8_t *)s.ptr, s.len), &qr) == ERR_OK);
    CHECK(qr.version == version);
    CHECK(qr.size == 17u + 4u * version);
    qr_check_format(&qr);
    uint8_t cw[28];
    qr_read_codewords(&qr, cw, sizeof(cw));
    CHECK((cw[0] >> 4) == 0x4u);  // Byte mode.
    size_t len = (size_t)(((cw[0] & 0x0Fu) << 4) | (cw[1] >> 4));
    CHECK(len == s.len);
    for (size_t i = 0; i < len && i + 2u < sizeof(cw); i++) {
        uint8_t byte = (uint8_t)(((cw[1 + i] & 0x0Fu) << 4) | (cw[2 + i] >> 4));
        CHECK(byte == (uint8_t)s.ptr[i]);
    }
}

static void test_qr_structure(void) {
    QrCode qr = {0};
    CHECK(qr_encode_bytes(bytes_make((const uint8_t *)"A", 1), &qr) == ERR_OK);
    // Finder pattern corners: a dark 7x7 ring with a light ring inside.
    CHECK(qr_is_dark(&qr, 0, 0) && qr_is_dark(&qr, 6, 6) && !qr_is_dark(&qr, 1, 1) && qr_is_dark(&qr, 3, 3));
    CHECK(qr_is_dark(&qr, qr.size - 1u, 0) && qr_is_dark(&qr, 0, qr.size - 1u));
    CHECK(!qr_is_dark(&qr, 7, 7));  // Separator.
    // Timing patterns alternate.
    for (uint32_t i = 8; i < qr.size - 8u; i++) {
        CHECK(qr_is_dark(&qr, i, 6) == (i % 2u == 0u));
        CHECK(qr_is_dark(&qr, 6, i) == (i % 2u == 0u));
    }
    CHECK(!qr_is_dark(&qr, qr.size, 0));  // Outside the symbol.
}

static void test_qr_payloads(void) {
    qr_check_payload("hello clack", 1);           // 1-M holds up to 14 bytes.
    qr_check_payload("otpauth://totp/a:b?x=1", 2);  // 22 bytes: 2-M holds up to 26.
}

static void test_qr_capacity(void) {
    QrCode qr = {0};
    uint8_t data[QR_MAX_BYTES + 1];
    memset(data, 'x', sizeof(data));
    CHECK(qr_encode_bytes(bytes_make(data, QR_MAX_BYTES), &qr) == ERR_OK);
    CHECK(qr.version == QR_MAX_VERSION);
    qr_check_format(&qr);
    CHECK(qr_encode_bytes(bytes_make(data, sizeof(data)), &qr) == ERR_FRAME_TOO_LARGE);
    // A real provisioning URI fits.
    char uri[TOTP_MAX_URI_BYTES];
    CHECK(totp_provisioning_uri(RFC_SECRET, str_from_cstr("Clack"), str_from_cstr("someone.with.a.long.name"),
                                uri, sizeof(uri)) == ERR_OK);
    CHECK(qr_encode_bytes(bytes_make((const uint8_t *)uri, strlen(uri)), &qr) == ERR_OK);
    qr_check_format(&qr);
}

int main(void) {
    if (totp_is_available()) {
        RUN_TEST(test_hotp_rfc4226);
        RUN_TEST(test_totp_rfc6238);
        RUN_TEST(test_verify_window_and_replay);
    } else {
        printf("totp: no OpenSSL in this build, code tests skipped\n");
    }
    RUN_TEST(test_base32);
    RUN_TEST(test_provisioning_uri);
    RUN_TEST(test_parse_code);
    RUN_TEST(test_qr_structure);
    RUN_TEST(test_qr_payloads);
    RUN_TEST(test_qr_capacity);
    return test_finish("totp");
}
