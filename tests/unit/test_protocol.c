#include <sodium.h>
#include <string.h>

#include "net/protocol.h"
#include "test_util.h"

// --- Frame layer ------------------------------------------------------------

static void test_frame_needs_more_bytes(void) {
    uint8_t buf[8] = {0, 0, 0, 3, 'a', 'b'};
    ByteSlice payload = {0};
    size_t consumed = 99;
    CHECK(proto_frame_parse(bytes_make(buf, 0), &payload, &consumed) == ERR_OK && consumed == 0);
    CHECK(proto_frame_parse(bytes_make(buf, 3), &payload, &consumed) == ERR_OK && consumed == 0);
    CHECK(proto_frame_parse(bytes_make(buf, 6), &payload, &consumed) == ERR_OK && consumed == 0);
    buf[6] = 'c';
    CHECK(proto_frame_parse(bytes_make(buf, 7), &payload, &consumed) == ERR_OK);
    CHECK(consumed == 7 && payload.len == 3 && memcmp(payload.ptr, "abc", 3) == 0);
}

static void test_frame_rejects_empty_and_oversized(void) {
    ByteSlice payload = {0};
    size_t consumed = 0;
    uint8_t empty[4] = {0, 0, 0, 0};
    CHECK(proto_frame_parse(bytes_make(empty, 4), &payload, &consumed) == ERR_FRAME_EMPTY);

    // Declared length is checked before any payload arrives.
    uint8_t huge[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    CHECK(proto_frame_parse(bytes_make(huge, 4), &payload, &consumed) == ERR_FRAME_TOO_LARGE);

    uint8_t just_over[4];
    CHECK(proto_frame_write_header(PROTO_MAX_FRAME_BYTES, just_over) == ERR_OK);
    just_over[3] = (uint8_t)(just_over[3] + 1);
    CHECK(proto_frame_parse(bytes_make(just_over, 4), &payload, &consumed) == ERR_FRAME_TOO_LARGE);

    uint8_t header[4];
    CHECK(proto_frame_write_header(0, header) == ERR_INVALID_ARG);
    CHECK(proto_frame_write_header(PROTO_MAX_FRAME_BYTES + 1, header) == ERR_FRAME_TOO_LARGE);
}

static void test_frame_two_back_to_back(void) {
    uint8_t buf[] = {0, 0, 0, 1, 'x', 0, 0, 0, 2, 'y', 'z'};
    ByteSlice payload = {0};
    size_t consumed = 0;
    CHECK(proto_frame_parse(bytes_make(buf, sizeof(buf)), &payload, &consumed) == ERR_OK);
    CHECK(consumed == 5 && payload.len == 1 && payload.ptr[0] == 'x');
    CHECK(proto_frame_parse(bytes_make(&buf[5], sizeof(buf) - 5), &payload, &consumed) == ERR_OK);
    CHECK(consumed == 6 && payload.len == 2 && payload.ptr[1] == 'z');
}

// --- Handshake --------------------------------------------------------------

static void test_hello_roundtrip_and_rejects(void) {
    uint8_t key[PROTO_KEY_BYTES];
    for (size_t i = 0; i < sizeof(key); i++) {
        key[i] = (uint8_t)i;
    }
    uint8_t buf[PROTO_HELLO_BYTES];
    size_t len = 0;
    CHECK(proto_hello_encode(key, buf, sizeof(buf), &len) == ERR_OK && len == PROTO_HELLO_BYTES);
    CHECK(proto_hello_encode(key, buf, sizeof(buf) - 1, &len) == ERR_BUFFER_TOO_SMALL);

    uint8_t decoded[PROTO_KEY_BYTES] = {0};
    CHECK(proto_hello_decode(bytes_make(buf, len), decoded) == ERR_OK);
    CHECK(memcmp(decoded, key, sizeof(key)) == 0);
    CHECK(proto_hello_decode(bytes_make(buf, len - 1), decoded) == ERR_MALFORMED_PACKET);

    buf[4] = 2;  // Future version.
    CHECK(proto_hello_decode(bytes_make(buf, len), decoded) == ERR_UNSUPPORTED_VERSION);
    buf[4] = 1;
    buf[0] = 'X';  // Wrong magic.
    CHECK(proto_hello_decode(bytes_make(buf, len), decoded) == ERR_MALFORMED_PACKET);
}

// --- Packets ----------------------------------------------------------------

static void test_text_roundtrip(void) {
    Packet in = {0};
    in.type = PACKET_TEXT;
    in.data.text.msg_id = 0x0102030405060708ull;
    in.data.text.sent_at_ms = 1765000000123;
    in.data.text.text = str_from_cstr("ol\xC3\xA1 \xF0\x9F\x98\x80\nsecond line");
    uint8_t buf[PROTO_MAX_PACKET_BYTES];
    size_t len = 0;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_OK);

    Packet out = {0};
    CHECK(proto_packet_decode(bytes_make(buf, len), &out) == ERR_OK);
    CHECK(out.type == PACKET_TEXT);
    CHECK(out.data.text.msg_id == in.data.text.msg_id);
    CHECK(out.data.text.sent_at_ms == in.data.text.sent_at_ms);
    CHECK(str_equals(out.data.text.text, in.data.text.text));
}

static void test_ident_roundtrip(void) {
    Packet in = {0};
    in.type = PACKET_IDENT;
    in.data.ident.name = str_from_cstr("Jo\xC3\xA3o");
    uint8_t buf[64];
    size_t len = 0;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_OK);
    Packet out = {0};
    CHECK(proto_packet_decode(bytes_make(buf, len), &out) == ERR_OK);
    CHECK(out.type == PACKET_IDENT && str_equals(out.data.ident.name, in.data.ident.name));
}

static void test_encode_rejects_invalid_input(void) {
    uint8_t buf[PROTO_MAX_PACKET_BYTES + 16];
    size_t len = 0;
    Packet p = {0};
    p.type = PACKET_TEXT;
    p.data.text.text = str_make("", 0);
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);  // Empty.
    p.data.text.text = str_make("\xC0\xAF", 2);
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);  // Bad UTF-8.
    static char big[PROTO_MAX_TEXT_BYTES + 1];
    memset(big, 'a', sizeof(big));
    p.data.text.text = str_make(big, sizeof(big));
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);  // Oversized.
    p.data.text.text = str_make(big, PROTO_MAX_TEXT_BYTES);
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_OK);           // Exactly max.
    CHECK(proto_packet_encode(&p, buf, 10, &len) == ERR_BUFFER_TOO_SMALL);

    p.type = PACKET_IDENT;
    p.data.ident.name = str_from_cstr("this display name is far too long to be accepted");
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);
    p.data.ident.name = str_from_cstr("tab\tname");
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);
}

static size_t make_text_packet(uint8_t *buf, uint16_t declared_len, const char *text, size_t text_len) {
    memset(buf, 0, 19);
    buf[0] = PACKET_TEXT;
    buf[17] = (uint8_t)(declared_len >> 8);
    buf[18] = (uint8_t)declared_len;
    memcpy(&buf[19], text, text_len);
    return 19 + text_len;
}

static void test_decode_rejects_malformed(void) {
    uint8_t buf[64];
    Packet out = {0};
    // Empty payload and unknown type.
    CHECK(proto_packet_decode(bytes_make(buf, 0), &out) == ERR_MALFORMED_PACKET);
    buf[0] = 0x7F;
    CHECK(proto_packet_decode(bytes_make(buf, 1), &out) == ERR_MALFORMED_PACKET);

    // Declared text length larger than what is present (non-terminated string).
    size_t len = make_text_packet(buf, 40, "short", 5);
    CHECK(proto_packet_decode(bytes_make(buf, len), &out) == ERR_MALFORMED_PACKET);
    // Trailing bytes after the declared text.
    len = make_text_packet(buf, 3, "abcdef", 6);
    CHECK(proto_packet_decode(bytes_make(buf, len), &out) == ERR_MALFORMED_PACKET);
    // Zero-length text.
    len = make_text_packet(buf, 0, "", 0);
    CHECK(proto_packet_decode(bytes_make(buf, len), &out) == ERR_MALFORMED_PACKET);
    // Invalid UTF-8 and terminal escape injection.
    len = make_text_packet(buf, 2, "\xED\xA0", 2);
    CHECK(proto_packet_decode(bytes_make(buf, len), &out) == ERR_INVALID_UTF8);
    len = make_text_packet(buf, 4, "\x1b[2J", 4);
    CHECK(proto_packet_decode(bytes_make(buf, len), &out) == ERR_MALFORMED_PACKET);
    // Truncated fixed header.
    CHECK(proto_packet_decode(bytes_make(buf, 10), &out) == ERR_MALFORMED_PACKET);

    // IDENT with declared name length running past the end.
    uint8_t ident[4] = {PACKET_IDENT, 10, 'a', 'b'};
    CHECK(proto_packet_decode(bytes_make(ident, sizeof(ident)), &out) == ERR_MALFORMED_PACKET);
    uint8_t empty_ident[2] = {PACKET_IDENT, 0};
    CHECK(proto_packet_decode(bytes_make(empty_ident, sizeof(empty_ident)), &out) == ERR_MALFORMED_PACKET);
}

// Deterministic garbage: whatever the bytes, decoding must fail cleanly or
// return slices that lie inside the input (ASan verifies no OOB reads).
static void test_decode_random_garbage(void) {
    uint8_t seed[randombytes_SEEDBYTES] = {42};
    static uint8_t noise[1 << 20];
    randombytes_buf_deterministic(noise, sizeof(noise), seed);
    size_t pos = 0;
    int accepted = 0;
    for (int i = 0; i < 20000; i++) {
        size_t len = noise[pos % sizeof(noise)] % 48u;
        pos++;
        if (pos + len >= sizeof(noise)) {
            pos = 0;
        }
        ByteSlice input = bytes_make(&noise[pos], len);
        noise[pos] = (uint8_t)(1 + (i % 2));  // Bias towards valid type bytes.
        Packet out = {0};
        if (len > 0 && proto_packet_decode(input, &out) == ERR_OK) {
            accepted++;
        }
        ByteSlice payload = {0};
        size_t consumed = 0;
        ErrCode err = proto_frame_parse(input, &payload, &consumed);
        CHECK(err == ERR_OK || err == ERR_FRAME_EMPTY || err == ERR_FRAME_TOO_LARGE);
        CHECK(consumed <= len);
        pos += len;
    }
    fprintf(stderr, "    garbage packets accepted as valid: %d (expected ~0)\n", accepted);
}

int main(void) {
    if (sodium_init() < 0) {
        return 1;
    }
    RUN_TEST(test_frame_needs_more_bytes);
    RUN_TEST(test_frame_rejects_empty_and_oversized);
    RUN_TEST(test_frame_two_back_to_back);
    RUN_TEST(test_hello_roundtrip_and_rejects);
    RUN_TEST(test_text_roundtrip);
    RUN_TEST(test_ident_roundtrip);
    RUN_TEST(test_encode_rejects_invalid_input);
    RUN_TEST(test_decode_rejects_malformed);
    RUN_TEST(test_decode_random_garbage);
    return test_finish("protocol");
}
