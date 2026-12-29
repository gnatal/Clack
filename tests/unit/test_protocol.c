#include <sodium.h>
#include <string.h>

#include "core/emoji_data.h"
#include "net/protocol.h"
#include "test_util.h"

static void test_frame_needs_more_bytes(void) {
    uint8_t buf[PROTO_FRAME_HEADER_BYTES + 3] = {0};
    ProtoFrameHeader in_hdr = {
        .payload_len = 3,
        .opcode = (uint8_t)PACKET_MESSAGE,
        .flags = (uint8_t)(PROTO_FLAG_E2EE | PROTO_FLAG_EPHEMERAL),
        .channel_id = 0x1122334455667788ull,
        .message_id = 0xAABBCCDDEEFF0011ull,
    };
    CHECK(proto_frame_encode_header(&in_hdr, buf) == ERR_OK);
    buf[PROTO_FRAME_HEADER_BYTES + 0] = 'a';
    buf[PROTO_FRAME_HEADER_BYTES + 1] = 'b';
    ProtoFrameHeader hdr = {0};
    ByteSlice payload = {0};
    size_t consumed = 99;
    CHECK(proto_frame_parse(bytes_make(buf, 0), &hdr, &payload, &consumed) == ERR_OK && consumed == 0);
    CHECK(proto_frame_parse(bytes_make(buf, PROTO_FRAME_HEADER_BYTES - 1), &hdr, &payload, &consumed) == ERR_OK &&
          consumed == 0);
    CHECK(proto_frame_parse(bytes_make(buf, PROTO_FRAME_HEADER_BYTES + 2), &hdr, &payload, &consumed) == ERR_OK &&
          consumed == 0);
    buf[PROTO_FRAME_HEADER_BYTES + 2] = 'c';
    CHECK(proto_frame_parse(bytes_make(buf, sizeof(buf)), &hdr, &payload, &consumed) == ERR_OK);
    CHECK(consumed == sizeof(buf) && payload.len == 3 && memcmp(payload.ptr, "abc", 3) == 0);
    CHECK(hdr.opcode == in_hdr.opcode && hdr.flags == in_hdr.flags);
    CHECK(hdr.channel_id == in_hdr.channel_id && hdr.message_id == in_hdr.message_id);
}

static void test_frame_rejects_empty_and_oversized(void) {
    ProtoFrameHeader hdr = {0};
    ByteSlice payload = {0};
    size_t consumed = 0;
    uint8_t empty[PROTO_FRAME_HEADER_BYTES] = {0};
    CHECK(proto_frame_parse(bytes_make(empty, sizeof(empty)), &hdr, &payload, &consumed) == ERR_FRAME_EMPTY);

    uint8_t huge[PROTO_FRAME_HEADER_BYTES] = {0};
    clack_write_u32_le(huge, UINT32_MAX);
    CHECK(proto_frame_parse(bytes_make(huge, sizeof(huge)), &hdr, &payload, &consumed) == ERR_FRAME_TOO_LARGE);

    uint8_t just_over[PROTO_FRAME_HEADER_BYTES] = {0};
    clack_write_u32_le(just_over, CLACK_MAX_FRAME_SIZE + 1u);
    CHECK(proto_frame_parse(bytes_make(just_over, sizeof(just_over)), &hdr, &payload, &consumed) ==
          ERR_FRAME_TOO_LARGE);

    uint8_t bad_flags[PROTO_FRAME_HEADER_BYTES] = {0};
    clack_write_u32_le(bad_flags, 1u);
    bad_flags[5] = 0x80u;
    CHECK(proto_frame_parse(bytes_make(bad_flags, sizeof(bad_flags)), &hdr, &payload, &consumed) ==
          ERR_MALFORMED_PACKET);
    bad_flags[5] = 0u;
    clack_write_u16_le(&bad_flags[6], 1u);
    CHECK(proto_frame_parse(bytes_make(bad_flags, sizeof(bad_flags)), &hdr, &payload, &consumed) ==
          ERR_MALFORMED_PACKET);

    uint8_t header[PROTO_FRAME_HEADER_BYTES];
    ProtoFrameHeader h0 = {.payload_len = 0};
    CHECK(proto_frame_encode_header(&h0, header) == ERR_INVALID_ARG);
    ProtoFrameHeader hover = {.payload_len = CLACK_MAX_FRAME_SIZE + 1u};
    CHECK(proto_frame_encode_header(&hover, header) == ERR_FRAME_TOO_LARGE);
}

static void test_frame_two_back_to_back(void) {
    uint8_t buf[2 * PROTO_FRAME_HEADER_BYTES + 3] = {0};
    ProtoFrameHeader h1 = {.payload_len = 1, .opcode = 0x45, .channel_id = 1, .message_id = 10};
    ProtoFrameHeader h2 = {.payload_len = 2, .opcode = 0x53, .channel_id = 2, .message_id = 20};
    CHECK(proto_frame_encode_header(&h1, &buf[0]) == ERR_OK);
    buf[PROTO_FRAME_HEADER_BYTES] = 'x';
    size_t off2 = PROTO_FRAME_HEADER_BYTES + 1u;
    CHECK(proto_frame_encode_header(&h2, &buf[off2]) == ERR_OK);
    buf[off2 + PROTO_FRAME_HEADER_BYTES + 0] = 'y';
    buf[off2 + PROTO_FRAME_HEADER_BYTES + 1] = 'z';

    ProtoFrameHeader out_hdr = {0};
    ByteSlice payload = {0};
    size_t consumed = 0;
    CHECK(proto_frame_parse(bytes_make(buf, sizeof(buf)), &out_hdr, &payload, &consumed) == ERR_OK);
    CHECK(consumed == off2 && payload.len == 1 && payload.ptr[0] == 'x' && out_hdr.message_id == 10);
    CHECK(proto_frame_parse(bytes_make(&buf[off2], sizeof(buf) - off2), &out_hdr, &payload, &consumed) == ERR_OK);
    CHECK(consumed == PROTO_FRAME_HEADER_BYTES + 2u && payload.len == 2 && payload.ptr[1] == 'z' &&
          out_hdr.message_id == 20);
}

static void test_hello_roundtrip_and_rejects(void) {
    ProtoHello hello = {0};
    for (size_t i = 0; i < sizeof(hello.key); i++) {
        hello.key[i] = (uint8_t)i;
    }
    uint8_t buf[PROTO_HUB_HELLO_BYTES];
    size_t len = 0;
    CHECK(proto_hello_encode(&hello, buf, sizeof(buf), &len) == ERR_OK && len == PROTO_HELLO_BYTES);
    CHECK(proto_hello_encode(&hello, buf, PROTO_HELLO_BYTES - 1, &len) == ERR_BUFFER_TOO_SMALL);

    ProtoHello decoded = {0};
    CHECK(proto_hello_decode(bytes_make(buf, len), &decoded) == ERR_OK);
    CHECK(memcmp(decoded.key, hello.key, sizeof(hello.key)) == 0 && !decoded.has_identity);
    CHECK(proto_hello_decode(bytes_make(buf, len - 1), &decoded) == ERR_MALFORMED_PACKET);

    buf[4] = PROTO_VERSION + 1;
    CHECK(proto_hello_decode(bytes_make(buf, len), &decoded) == ERR_UNSUPPORTED_VERSION);
    buf[4] = 1;
    CHECK(proto_hello_decode(bytes_make(buf, len), &decoded) == ERR_UNSUPPORTED_VERSION);
    buf[4] = 4;
    CHECK(proto_hello_decode(bytes_make(buf, len), &decoded) == ERR_UNSUPPORTED_VERSION);
    buf[4] = PROTO_VERSION;
    buf[0] = 'X';
    CHECK(proto_hello_decode(bytes_make(buf, len), &decoded) == ERR_MALFORMED_PACKET);
}

static void test_hub_hello_roundtrip(void) {
    ProtoHello hello = {0};
    memset(hello.key, 0x11, sizeof(hello.key));
    hello.has_identity = true;
    memset(hello.identity, 0x22, sizeof(hello.identity));
    memset(hello.signature, 0x33, sizeof(hello.signature));
    uint8_t buf[PROTO_HUB_HELLO_BYTES];
    size_t len = 0;
    CHECK(proto_hello_encode(&hello, buf, sizeof(buf), &len) == ERR_OK && len == PROTO_HUB_HELLO_BYTES);
    CHECK(proto_hello_encode(&hello, buf, sizeof(buf) - 1, &len) == ERR_BUFFER_TOO_SMALL);
    ProtoHello decoded = {0};
    CHECK(proto_hello_decode(bytes_make(buf, len), &decoded) == ERR_OK && decoded.has_identity);
    CHECK(decoded.identity[0] == 0x22 && decoded.signature[63] == 0x33 && decoded.key[5] == 0x11);
    CHECK(proto_hello_decode(bytes_make(buf, len - 1), &decoded) == ERR_MALFORMED_PACKET);
    CHECK(proto_hello_decode(bytes_make(buf, PROTO_HELLO_BYTES + 1), &decoded) == ERR_MALFORMED_PACKET);
}

static bool roundtrip(const Packet *in, ProtoDirection dir, Packet *out, uint8_t *buf, size_t cap) {
    size_t len = 0;
    if (proto_packet_encode(in, buf, cap, &len) != ERR_OK) {
        return false;
    }
    return proto_packet_decode(bytes_make(buf, len), dir, out) == ERR_OK;
}

static void test_message_roundtrip(void) {
    Packet in = {0};
    in.type = PACKET_MESSAGE;
    in.data.message.message_id = 0x0102030405060708ull;
    in.data.message.channel_id = 7;
    in.data.message.author_id = 42;
    in.data.message.sent_at_ms = 1765000000123;
    in.data.message.text = str_from_cstr("ol\xC3\xA1 \xF0\x9F\x98\x80\nsecond line");
    uint8_t buf[PROTO_MAX_PACKET_BYTES];
    Packet out = {0};
    CHECK(roundtrip(&in, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.type == PACKET_MESSAGE);
    CHECK(out.data.message.message_id == in.data.message.message_id);
    CHECK(out.data.message.channel_id == 7 && out.data.message.author_id == 42);
    CHECK(out.data.message.sent_at_ms == in.data.message.sent_at_ms);
    CHECK(str_equals(out.data.message.text, in.data.message.text));
}

static void test_auth_and_welcome_roundtrip(void) {
    uint8_t buf[256];
    Packet in = {0};
    in.type = PACKET_AUTH;
    in.data.auth.name = str_from_cstr("alice.b-2_x");
    in.data.auth.method = PROTO_AUTH_TOKEN;
    memset(in.data.auth.token, 0xAB, PROTO_TOKEN_BYTES);
    Packet out = {0};
    CHECK(roundtrip(&in, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.type == PACKET_AUTH && str_equals(out.data.auth.name, in.data.auth.name));
    CHECK(out.data.auth.method == PROTO_AUTH_TOKEN && out.data.auth.token[PROTO_TOKEN_BYTES - 1] == 0xAB);

    in.data.auth.method = PROTO_AUTH_LOGIN;
    in.data.auth.password = str_from_cstr("correct horse battery");
    size_t len = 0;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_OK && len == 1 + 1 + 11 + 1 + 1 + 1 + 21);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_OK);
    CHECK(out.data.auth.method == PROTO_AUTH_LOGIN && str_equals(out.data.auth.password, in.data.auth.password));

    in.data.auth.method = PROTO_AUTH_REGISTER;
    in.data.auth.has_legacy_token = true;
    memset(in.data.auth.legacy_token, 0x5A, PROTO_LEGACY_TOKEN_BYTES);
    CHECK(roundtrip(&in, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.auth.method == PROTO_AUTH_REGISTER && out.data.auth.has_legacy_token);
    CHECK(out.data.auth.legacy_token[0] == 0x5A && str_equals(out.data.auth.password, in.data.auth.password));

    Packet welcome = {0};
    welcome.type = PACKET_WELCOME;
    welcome.data.welcome.user_id = 5;
    welcome.data.welcome.has_token = true;
    welcome.data.welcome.token[0] = 9;
    CHECK(roundtrip(&welcome, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.welcome.user_id == 5 && out.data.welcome.has_token && out.data.welcome.token[0] == 9);
}

static void test_auth_rejects_bad_credentials(void) {
    uint8_t buf[512];
    Packet in = {0};
    in.type = PACKET_AUTH;
    in.data.auth.name = str_from_cstr("bob");
    in.data.auth.method = PROTO_AUTH_LOGIN;
    size_t len = 0;
    in.data.auth.password = str_from_cstr("short");
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
    char long_pw[PASSWORD_MAX_BYTES + 2];
    memset(long_pw, 'p', sizeof(long_pw) - 1);
    long_pw[sizeof(long_pw) - 1] = '\0';
    in.data.auth.password = str_from_cstr(long_pw);
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
    in.data.auth.password = str_from_cstr("tab\tinside!");
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);

    in.data.auth.password = str_from_cstr("good password");
    in.data.auth.purpose = PROTO_AUTH_DATA;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);

    in.data.auth.purpose = PROTO_AUTH_CHAT;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_OK);
    buf[1 + 1 + 3] = (uint8_t)PROTO_AUTH_DATA;
    Packet out = {0};
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_MALFORMED_PACKET);
    buf[1 + 1 + 3] = (uint8_t)PROTO_AUTH_CHAT;
    buf[1 + 1 + 3 + 1] = 7;
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_MALFORMED_PACKET);
}

static void test_auth_reset_roundtrip_and_rejects(void) {
    uint8_t buf[256];
    Packet in = {0};
    in.type = PACKET_AUTH;
    in.data.auth.name = str_from_cstr("dora");
    in.data.auth.method = PROTO_AUTH_RESET;
    in.data.auth.password = str_from_cstr("brand new secret");
    memcpy(in.data.auth.reset_code, "7DRHSRW4Y0KWN3PEG4Z8", RESET_CODE_CHARS);
    Packet out = {0};
    CHECK(roundtrip(&in, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.auth.method == PROTO_AUTH_RESET);
    CHECK(str_equals(out.data.auth.password, in.data.auth.password));
    CHECK(memcmp(out.data.auth.reset_code, in.data.auth.reset_code, RESET_CODE_CHARS) == 0);

    size_t len = 0;
    in.data.auth.reset_code[3] = 'U';
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
    in.data.auth.reset_code[3] = 'H';
    in.data.auth.purpose = PROTO_AUTH_DATA;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
    in.data.auth.purpose = PROTO_AUTH_CHAT;
    in.data.auth.password = str_from_cstr("short");
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);

    in.data.auth.password = str_from_cstr("brand new secret");
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_OK);
    buf[len - 1] = 'o';
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_MALFORMED_PACKET);
    buf[len - 1] = '8';
    CHECK(proto_packet_decode(bytes_make(buf, len - 1), PROTO_DIR_TO_SERVER, &out) != ERR_OK);
    buf[1 + 1 + 4] = (uint8_t)PROTO_AUTH_DATA;
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_MALFORMED_PACKET);
}

static void test_profile_packets_roundtrip(void) {
    uint8_t buf[2048];
    Packet in = {0};
    in.type = PACKET_SET_PROFILE;
    in.data.set_profile.display_name = str_from_cstr("Al\xC3\xAD" "ce \xF0\x9F\x8C\xB8");
    in.data.set_profile.status = str_from_cstr("on holiday");
    in.data.set_profile.bio = str_from_cstr("line one\nline two");
    Packet out = {0};
    CHECK(roundtrip(&in, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(str_equals(out.data.set_profile.display_name, in.data.set_profile.display_name));
    CHECK(str_equals(out.data.set_profile.bio, in.data.set_profile.bio));
    CHECK(!roundtrip(&in, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));

    in.data.set_profile.display_name = str_from_cstr("evil\xE2\x80\xAEreversed");
    size_t len = 0;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);

    Packet avatar = {0};
    avatar.type = PACKET_SET_AVATAR;
    avatar.data.set_avatar.has_avatar = true;
    memset(avatar.data.set_avatar.sha256, 0x44, PROTO_SHA256_BYTES);
    avatar.data.set_avatar.size = 1234;
    CHECK(roundtrip(&avatar, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.set_avatar.has_avatar && out.data.set_avatar.size == 1234);
    avatar.data.set_avatar.size = AVATAR_MAX_SOURCE_BYTES + 1u;
    CHECK(proto_packet_encode(&avatar, buf, sizeof(buf), &len) != ERR_OK);

    Packet profile = {0};
    profile.type = PACKET_PROFILE;
    profile.data.profile.user_id = 9;
    profile.data.profile.revision = 3;
    profile.data.profile.display_name = str_from_cstr("Bob");
    profile.data.profile.avatar.has_avatar = true;
    profile.data.profile.avatar.small = (AvatarRef){.size = 100};
    profile.data.profile.avatar.large = (AvatarRef){.size = 2000};
    memset(profile.data.profile.avatar.small.sha256, 1, PROTO_SHA256_BYTES);
    memset(profile.data.profile.avatar.large.sha256, 2, PROTO_SHA256_BYTES);
    CHECK(roundtrip(&profile, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.profile.revision == 3 && avatar_pair_equal(&out.data.profile.avatar, &profile.data.profile.avatar));
    profile.data.profile.avatar.large.size = AVATAR_MAX_BYTES + 1u;
    CHECK(proto_packet_encode(&profile, buf, sizeof(buf), &len) != ERR_OK);

    Packet sign_out = {0};
    sign_out.type = PACKET_SIGN_OUT;
    CHECK(roundtrip(&sign_out, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)) && out.type == PACKET_SIGN_OUT);
}

static void test_small_packets_roundtrip(void) {
    uint8_t buf[128];
    Packet out = {0};
    Packet p = {0};
    p.type = PACKET_SYNC;
    p.data.sync.channel_id = 3;
    p.data.sync.after_id = 0;
    CHECK(roundtrip(&p, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)) && out.data.sync.channel_id == 3);

    p = (Packet){0};
    p.type = PACKET_USER;
    p.data.user.user_id = 9;
    p.data.user.presence = PROTO_PRESENCE_AWAY;
    p.data.user.name = str_from_cstr("bob");
    p.data.user.global_id = 0x1234;
    CHECK(roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)) && out.data.user.presence == PROTO_PRESENCE_AWAY &&
          !out.data.user.is_deactivated);

    p = (Packet){0};
    p.type = PACKET_SYNC_DONE;
    p.data.sync_done.channel_id = 1;
    p.data.sync_done.up_to_id = 77;
    p.data.sync_done.has_more = true;
    CHECK(roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)) && out.data.sync_done.up_to_id == 77);

    p = (Packet){0};
    p.type = PACKET_ERROR;
    p.data.error.code = PROTO_ERR_FORBIDDEN;
    p.data.error.channel_id = 4;
    CHECK(roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(proto_error_to_err(out.data.error.code) == ERR_FORBIDDEN);
}

static void test_channel_kinds_roundtrip(void) {
    uint8_t buf[128];
    Packet out = {0};
    Packet p = {0};
    p.type = PACKET_CHANNEL;
    p.data.channel.channel_id = 5;
    p.data.channel.kind = PROTO_CHANNEL_NAMED;
    p.data.channel.name = str_from_cstr("general");
    CHECK(roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.channel.kind == PROTO_CHANNEL_NAMED && str_equals(out.data.channel.name, str_from_cstr("general")));

    p.data.channel.kind = PROTO_CHANNEL_DM;
    p.data.channel.visibility = PROTO_VISIBILITY_PRIVATE;
    p.data.channel.name = (StrSlice){0};
    p.data.channel.dm_user_ids[0] = 2;
    p.data.channel.dm_user_ids[1] = 9;
    CHECK(roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.channel.kind == PROTO_CHANNEL_DM && out.data.channel.dm_user_ids[0] == 2 &&
          out.data.channel.dm_user_ids[1] == 9 && out.data.channel.name.len == 0);

    p.data.channel.dm_user_ids[0] = 4;
    p.data.channel.dm_user_ids[1] = 4;
    CHECK(roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));

    size_t len = 0;
    p.data.channel.dm_user_ids[0] = 9;
    p.data.channel.dm_user_ids[1] = 2;
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);
    p.data.channel.dm_user_ids[0] = 0;
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);

    p = (Packet){0};
    p.type = PACKET_OPEN_DM;
    p.data.open_dm.user_id = 12;
    CHECK(roundtrip(&p, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)) && out.data.open_dm.user_id == 12);
    CHECK(!roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    p.data.open_dm.user_id = 0;
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);
}

static void test_channel_decode_rejects_bad_kinds(void) {
    Packet out = {0};
    const uint8_t swapped[] = {PACKET_CHANNEL, 0, 0, 0, 0, 0, 0, 0, 5, 1,
                               0, 0, 0, 0, 0, 0, 0, 9, 0, 0, 0, 0, 0, 0, 0, 2};
    CHECK(proto_packet_decode((ByteSlice){swapped, sizeof(swapped)}, PROTO_DIR_TO_CLIENT, &out) != ERR_OK);
    const uint8_t zero[] = {PACKET_CHANNEL, 0, 0, 0, 0, 0, 0, 0, 5, 1,
                            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2};
    CHECK(proto_packet_decode((ByteSlice){zero, sizeof(zero)}, PROTO_DIR_TO_CLIENT, &out) != ERR_OK);
    const uint8_t unknown[] = {PACKET_CHANNEL, 0, 0, 0, 0, 0, 0, 0, 5, 2, 1, 'a'};
    CHECK(proto_packet_decode((ByteSlice){unknown, sizeof(unknown)}, PROTO_DIR_TO_CLIENT, &out) != ERR_OK);
    const uint8_t v5[] = {PACKET_CHANNEL, 0, 0, 0, 0, 0, 0, 0, 5, 3, 'a', 'b', 'c'};
    CHECK(proto_packet_decode((ByteSlice){v5, sizeof(v5)}, PROTO_DIR_TO_CLIENT, &out) != ERR_OK);
    const uint8_t trailing[] = {PACKET_CHANNEL, 0, 0, 0, 0, 0, 0, 0, 5, 1,
                                0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 9, 7};
    CHECK(proto_packet_decode((ByteSlice){trailing, sizeof(trailing)}, PROTO_DIR_TO_CLIENT, &out) != ERR_OK);
}

static void test_names_are_strict(void) {
    CHECK(proto_user_name_is_valid(str_from_cstr("Alice_99.x-y")));
    CHECK(!proto_user_name_is_valid(str_from_cstr("")));
    CHECK(!proto_user_name_is_valid(str_from_cstr("has space")));
    CHECK(!proto_user_name_is_valid(str_from_cstr("Jo\xC3\xA3o")));
    CHECK(!proto_user_name_is_valid(str_from_cstr("../etc")));
    CHECK(!proto_user_name_is_valid(str_from_cstr("a-name-that-is-longer-than-32-bytes")));
    CHECK(proto_channel_name_is_valid(str_from_cstr("dev-ops_2")));
    CHECK(!proto_channel_name_is_valid(str_from_cstr("General")));
    CHECK(!proto_channel_name_is_valid(str_from_cstr("#general")));
}

static void test_encode_rejects_invalid_input(void) {
    uint8_t buf[PROTO_MAX_PACKET_BYTES + 16];
    size_t len = 0;
    Packet p = {0};
    p.type = PACKET_SEND_TEXT;
    p.data.send_text.channel_id = 1;
    p.data.send_text.text = str_make("", 0);
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);
    p.data.send_text.text = str_make("\xC0\xAF", 2);
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);
    static char big[PROTO_MAX_TEXT_BYTES + 1];
    memset(big, 'a', sizeof(big));
    p.data.send_text.text = str_make(big, sizeof(big));
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);
    p.data.send_text.text = str_make(big, PROTO_MAX_TEXT_BYTES);
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_OK);
    CHECK(proto_packet_encode(&p, buf, 10, &len) == ERR_BUFFER_TOO_SMALL);
    p.data.send_text.channel_id = 0;
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);

    Packet auth = {0};
    auth.type = PACKET_AUTH;
    auth.data.auth.name = str_from_cstr("tab\tname");
    CHECK(proto_packet_encode(&auth, buf, sizeof(buf), &len) == ERR_INVALID_ARG);
}

static size_t make_send_text(uint8_t *buf, uint16_t declared_len, const char *text, size_t text_len) {
    memset(buf, 0, 19);
    buf[0] = PACKET_SEND_TEXT;
    buf[8] = 1;
    buf[16] = 1;
    buf[17] = (uint8_t)(declared_len >> 8);
    buf[18] = (uint8_t)declared_len;
    memcpy(&buf[19], text, text_len);
    return 19 + text_len;
}

static void test_decode_rejects_malformed(void) {
    uint8_t buf[64] = {0};
    Packet out = {0};
    const ProtoDirection up = PROTO_DIR_TO_SERVER;
    CHECK(proto_packet_decode(bytes_make(buf, 0), up, &out) == ERR_MALFORMED_PACKET);
    buf[0] = 0x7F;
    CHECK(proto_packet_decode(bytes_make(buf, 1), up, &out) == ERR_MALFORMED_PACKET);

    size_t len = make_send_text(buf, 40, "short", 5);
    CHECK(proto_packet_decode(bytes_make(buf, len), up, &out) == ERR_MALFORMED_PACKET);
    len = make_send_text(buf, 3, "abcdef", 6);
    CHECK(proto_packet_decode(bytes_make(buf, len), up, &out) == ERR_MALFORMED_PACKET);
    len = make_send_text(buf, 0, "", 0);
    CHECK(proto_packet_decode(bytes_make(buf, len), up, &out) == ERR_MALFORMED_PACKET);
    len = make_send_text(buf, 2, "\xED\xA0", 2);
    CHECK(proto_packet_decode(bytes_make(buf, len), up, &out) == ERR_INVALID_UTF8);
    len = make_send_text(buf, 4, "\x1b[2J", 4);
    CHECK(proto_packet_decode(bytes_make(buf, len), up, &out) == ERR_MALFORMED_PACKET);
    CHECK(proto_packet_decode(bytes_make(buf, 6), up, &out) == ERR_MALFORMED_PACKET);

    len = make_send_text(buf, 2, "hi", 2);
    CHECK(proto_packet_decode(bytes_make(buf, len), up, &out) == ERR_OK);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);

    buf[8] = 0;
    CHECK(proto_packet_decode(bytes_make(buf, len), up, &out) == ERR_MALFORMED_PACKET);

    uint8_t auth[4] = {PACKET_AUTH, 10, 'a', 'b'};
    CHECK(proto_packet_decode(bytes_make(auth, sizeof(auth)), up, &out) == ERR_MALFORMED_PACKET);
    uint8_t empty_auth[3] = {PACKET_AUTH, 0, 0};
    CHECK(proto_packet_decode(bytes_make(empty_auth, sizeof(empty_auth)), up, &out) == ERR_MALFORMED_PACKET);
    uint8_t ok_auth[5 + PROTO_TOKEN_BYTES] = {PACKET_AUTH, 1, 'a', PROTO_AUTH_DATA, PROTO_AUTH_TOKEN};
    CHECK(proto_packet_decode(bytes_make(ok_auth, sizeof(ok_auth)), up, &out) == ERR_OK);
    CHECK(out.data.auth.purpose == PROTO_AUTH_DATA && out.data.auth.method == PROTO_AUTH_TOKEN);
    CHECK(proto_packet_decode(bytes_make(ok_auth, sizeof(ok_auth) - 1), up, &out) == ERR_MALFORMED_PACKET);
    ok_auth[3] = 7;
    CHECK(proto_packet_decode(bytes_make(ok_auth, sizeof(ok_auth)), up, &out) == ERR_MALFORMED_PACKET);

    uint8_t err_pkt[10] = {PACKET_ERROR, 99};
    CHECK(proto_packet_decode(bytes_make(err_pkt, sizeof(err_pkt)), PROTO_DIR_TO_CLIENT, &out) ==
          ERR_MALFORMED_PACKET);
}

static Attachment make_attachment(void) {
    Attachment att = {0};
    memset(att.sha256, 0x5C, sizeof(att.sha256));
    att.size = 123456;
    att.kind = ATTACH_KIND_IMAGE;
    att.width = 640;
    att.height = 480;
    CHECK(attachment_set_name(&att, str_from_cstr("holiday photo.png")));
    return att;
}

static void test_attachment_packets_roundtrip(void) {
    static uint8_t buf[PROTO_MAX_PACKET_BYTES];
    Packet in = {0};
    in.type = PACKET_SEND_ATTACHMENT;
    in.data.send_attachment.channel_id = 9;
    in.data.send_attachment.text = str_from_cstr("");
    in.data.send_attachment.attachment = make_attachment();
    Packet out = {0};
    CHECK(roundtrip(&in, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    const Attachment *got = &out.data.send_attachment.attachment;
    CHECK(out.type == PACKET_SEND_ATTACHMENT && got->size == 123456 && got->kind == ATTACH_KIND_IMAGE);
    CHECK(got->width == 640 && got->height == 480 && got->sha256[31] == 0x5C);
    CHECK(str_equals(attachment_name(got), str_from_cstr("holiday photo.png")));

    Packet msg = {0};
    msg.type = PACKET_MESSAGE;
    msg.data.message.message_id = 4;
    msg.data.message.channel_id = 9;
    msg.data.message.author_id = 2;
    msg.data.message.text = str_from_cstr("look");
    msg.data.message.has_attachment = true;
    msg.data.message.attachment = make_attachment();
    CHECK(roundtrip(&msg, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.message.has_attachment && out.data.message.attachment.size == 123456);
    size_t len = 0;
    CHECK(proto_packet_encode(&msg, buf, sizeof(buf), &len) == ERR_OK);

    msg.data.message.text = str_from_cstr("");
    msg.data.message.has_attachment = false;
    CHECK(proto_packet_encode(&msg, buf, sizeof(buf), &len) != ERR_OK);
}

static void test_attachment_rejects_bad_fields(void) {
    static uint8_t buf[PROTO_MAX_PACKET_BYTES];
    Packet in = {0};
    in.type = PACKET_SEND_ATTACHMENT;
    in.data.send_attachment.channel_id = 9;
    in.data.send_attachment.text = str_from_cstr("");
    in.data.send_attachment.attachment = make_attachment();
    size_t len = 0;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_OK);
    Packet out = {0};
    size_t kind_at = 1 + 8 + 2 + 32 + 8;
    buf[kind_at] = 9;
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_MALFORMED_PACKET);
    buf[kind_at] = ATTACH_KIND_IMAGE;
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_OK);
    buf[len - 5] = '/';
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_MALFORMED_PACKET);
    in.data.send_attachment.attachment.size = (uint64_t)ATTACH_MAX_BYTES + 1u;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
    in.data.send_attachment.attachment = make_attachment();
    memcpy(in.data.send_attachment.attachment.name, "..", 3);
    in.data.send_attachment.attachment.name_len = 2;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
}

static void test_emoji_packets_roundtrip(void) {
    uint8_t buf[256];
    Packet in = {0};
    Packet out = {0};
    in.type = PACKET_REACT;
    in.data.react.channel_id = 3;
    in.data.react.message_id = 99;
    in.data.react.name = str_from_cstr("+1");
    in.data.react.is_add = true;
    CHECK(roundtrip(&in, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.type == PACKET_REACT && out.data.react.channel_id == 3 && out.data.react.message_id == 99);
    CHECK(str_equals(out.data.react.name, str_from_cstr("+1")) && out.data.react.is_add);
    size_t len = 0;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_OK);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);

    memset(&in, 0, sizeof(in));
    in.type = PACKET_EMOTE_ADD;
    in.data.emote_add.name = str_from_cstr("party_parrot");
    memset(in.data.emote_add.sha256, 0xAB, sizeof(in.data.emote_add.sha256));
    in.data.emote_add.size = EMOTE_MAX_BYTES;
    CHECK(roundtrip(&in, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.emote_add.size == EMOTE_MAX_BYTES && out.data.emote_add.sha256[0] == 0xAB);

    memset(&in, 0, sizeof(in));
    in.type = PACKET_EMOTE;
    in.data.emote.emote_id = 5;
    in.data.emote.creator_id = 6;
    in.data.emote.name = str_from_cstr("blob-cat");
    in.data.emote.size = 1;
    CHECK(roundtrip(&in, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.emote.emote_id == 5 && out.data.emote.creator_id == 6);
    CHECK(str_equals(out.data.emote.name, str_from_cstr("blob-cat")));

    memset(&in, 0, sizeof(in));
    in.type = PACKET_REACTION;
    in.data.reaction.channel_id = 1;
    in.data.reaction.message_id = 2;
    in.data.reaction.user_id = 3;
    in.data.reaction.seq = 0x0102030405060708ull;
    in.data.reaction.name = str_from_cstr("heart");
    in.data.reaction.is_active = false;
    CHECK(roundtrip(&in, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.reaction.seq == in.data.reaction.seq && !out.data.reaction.is_active);
}

static void test_emoji_packets_reject_bad_fields(void) {
    uint8_t buf[256];
    size_t len = 0;
    Packet in = {0};
    Packet out = {0};
    in.type = PACKET_REACT;
    in.data.react.channel_id = 3;
    in.data.react.message_id = 99;
    const char *bad_names[] = {"", "Smile", "has space", "\xE2\x80\xAE_x", "123456789012345678901234567890123"};
    for (size_t i = 0; i < sizeof(bad_names) / sizeof(bad_names[0]); i++) {
        in.data.react.name = str_from_cstr(bad_names[i]);
        CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
    }
    in.data.react.name = str_from_cstr("smile");
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_OK);
    buf[len - 1] = 2;
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_MALFORMED_PACKET);

    memset(&in, 0, sizeof(in));
    in.type = PACKET_EMOTE_ADD;
    in.data.emote_add.size = 100;
    in.data.emote_add.name = str_from_cstr("smile");
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
    in.data.emote_add.name = str_from_cstr("mine");
    in.data.emote_add.size = 0;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
    in.data.emote_add.size = (uint64_t)EMOTE_MAX_BYTES + 1u;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
    in.data.emote_add.size = 100;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_OK);
    buf[len - 4] = 0xFF;
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_MALFORMED_PACKET);
}

static void test_blob_chunks_are_bounded(void) {
    static uint8_t buf[PROTO_MAX_PACKET_BYTES];
    static uint8_t data[PROTO_BLOB_CHUNK_BYTES + 1];
    memset(data, 0xEE, sizeof(data));
    Packet in = {0};
    in.type = PACKET_BLOB_DATA;
    memset(in.data.blob_data.sha256, 1, PROTO_SHA256_BYTES);
    in.data.blob_data.total = 100000;
    in.data.blob_data.offset = 99000;
    in.data.blob_data.data = bytes_make(data, 1000);
    Packet out = {0};
    CHECK(roundtrip(&in, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.blob_data.data.len == 1000 && out.data.blob_data.offset == 99000);
    size_t len = 0;
    in.data.blob_data.data = bytes_make(data, 1001);
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
    in.data.blob_data.offset = 0;
    in.data.blob_data.data = bytes_make(data, sizeof(data));
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
    in.data.blob_data.data = bytes_make(data, 0);
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);

    Packet put = {0};
    put.type = PACKET_BLOB_PUT;
    put.data.blob_put.size = (uint64_t)ATTACH_MAX_BYTES + 1u;
    CHECK(proto_packet_encode(&put, buf, sizeof(buf), &len) != ERR_OK);
    put.data.blob_put.size = ATTACH_MAX_BYTES;
    CHECK(roundtrip(&put, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(proto_packet_encode(&put, buf, sizeof(buf), &len) == ERR_OK);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);
}

static void test_call_packets_roundtrip_and_rejects(void) {
    uint8_t buf[PROTO_MAX_PACKET_BYTES];
    Packet out = {0};

    Packet start = {0};
    start.type = PACKET_CALL_START;
    start.data.call_start.channel_id = 12;
    start.data.call_start.want_video = true;
    start.data.call_start.relay_only = true;
    memset(start.data.call_start.media_pubkey, 0xAB, PROTO_KEY_BYTES);
    start.data.call_start.local_ip_be = 0;
    start.data.call_start.udp_port = 0;
    CHECK(roundtrip(&start, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.type == PACKET_CALL_START && out.data.call_start.channel_id == 12 &&
          out.data.call_start.want_video && out.data.call_start.relay_only &&
          out.data.call_start.media_pubkey[0] == 0xAB);

    Packet accept = {0};
    accept.type = PACKET_CALL_ACCEPT;
    accept.data.call_accept.call_id = 77;
    accept.data.call_accept.want_video = false;
    accept.data.call_accept.relay_only = false;
    memset(accept.data.call_accept.media_pubkey, 0xCD, PROTO_KEY_BYTES);
    accept.data.call_accept.local_ip_be = 0x7F000001u;
    accept.data.call_accept.udp_port = 51234;
    CHECK(roundtrip(&accept, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.call_accept.call_id == 77 && out.data.call_accept.udp_port == 51234 &&
          out.data.call_accept.local_ip_be == 0x7F000001u);

    Packet hangup = {0};
    hangup.type = PACKET_CALL_HANGUP;
    hangup.data.call_hangup.call_id = 77;
    hangup.data.call_hangup.reason = PROTO_CALL_END_DECLINED;
    CHECK(roundtrip(&hangup, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.call_hangup.reason == PROTO_CALL_END_DECLINED);

    Packet mstate = {0};
    mstate.type = PACKET_CALL_MEDIA_STATE;
    mstate.data.call_media_state.call_id = 77;
    mstate.data.call_media_state.is_muted = true;
    mstate.data.call_media_state.has_video = false;
    mstate.data.call_media_state.is_speaking = true;
    CHECK(roundtrip(&mstate, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.call_media_state.is_muted && !out.data.call_media_state.has_video &&
          out.data.call_media_state.is_speaking);

    Packet ring = {0};
    ring.type = PACKET_CALL_RING;
    ring.data.call_ring.call_id = 77;
    ring.data.call_ring.channel_id = 12;
    ring.data.call_ring.caller_id = 3;
    ring.data.call_ring.want_video = true;
    ring.data.call_ring.relay_only = true;
    memset(ring.data.call_ring.media_pubkey, 0x11, PROTO_KEY_BYTES);
    memset(ring.data.call_ring.peer_ip, 0x44, PROTO_IP_BYTES);
    ring.data.call_ring.relay_udp_port = 7200;
    memset(ring.data.call_ring.relay_token, 0x22, PROTO_RELAY_TOKEN_BYTES);
    CHECK(roundtrip(&ring, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.call_ring.call_id == 77 && out.data.call_ring.relay_udp_port == 7200 &&
          out.data.call_ring.peer_ip[0] == 0x44 && out.data.call_ring.peer_ip[15] == 0x44 &&
          out.data.call_ring.relay_token[15] == 0x22);

    Packet ans = {0};
    ans.type = PACKET_CALL_ANSWERED;
    ans.data.call_answered.call_id = 77;
    ans.data.call_answered.callee_id = 4;
    ans.data.call_answered.relay_only = false;
    memset(ans.data.call_answered.peer_ip, 0x33, PROTO_IP_BYTES);
    ans.data.call_answered.peer_udp_port = 40000;
    ans.data.call_answered.relay_udp_port = 7200;
    CHECK(roundtrip(&ans, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.call_answered.callee_id == 4 && out.data.call_answered.peer_udp_port == 40000 &&
          memcmp(out.data.call_answered.peer_ip, ans.data.call_answered.peer_ip, PROTO_IP_BYTES) == 0);

    Packet ended = {0};
    ended.type = PACKET_CALL_ENDED;
    ended.data.call_ended.call_id = 77;
    ended.data.call_ended.by_user_id = 0;
    ended.data.call_ended.reason = PROTO_CALL_END_TIMEOUT;
    CHECK(roundtrip(&ended, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.call_ended.by_user_id == 0 && out.data.call_ended.reason == PROTO_CALL_END_TIMEOUT);

    Packet st = {0};
    st.type = PACKET_CALL_STATE;
    st.data.call_state.call_id = 77;
    st.data.call_state.user_id = 4;
    st.data.call_state.is_muted = true;
    CHECK(roundtrip(&st, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.call_state.user_id == 4 && out.data.call_state.is_muted);

    size_t len = 0;
    CHECK(proto_packet_encode(&start, buf, sizeof(buf), &len) == ERR_OK);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);
    start.data.call_start.channel_id = 0;
    CHECK(proto_packet_encode(&start, buf, sizeof(buf), &len) != ERR_OK);
    CHECK(proto_error_to_err(PROTO_ERR_CALL_BUSY) == ERR_CALL_BUSY);
    CHECK(proto_error_to_err(PROTO_ERR_NO_SUCH_CALL) == ERR_NO_SUCH_CALL);
    CHECK(proto_error_to_err(PROTO_ERR_PEER_OFFLINE) == ERR_PEER_OFFLINE);
}

static void test_optimistic_nonce_and_ack_roundtrip(void) {
    uint8_t buf[256];
    Packet send = {0};
    send.type = PACKET_SEND_TEXT;
    send.data.send_text.channel_id = 9;
    send.data.send_text.client_nonce = 0xDEADBEEFCAFE1234ull;
    send.data.send_text.text = str_from_cstr("optimistic hello");
    Packet out = {0};
    CHECK(roundtrip(&send, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.type == PACKET_SEND_TEXT);
    CHECK(out.data.send_text.channel_id == 9);
    CHECK(out.data.send_text.client_nonce == 0xDEADBEEFCAFE1234ull);
    CHECK(str_equals(out.data.send_text.text, send.data.send_text.text));

    Packet ack = {0};
    ack.type = PACKET_MESSAGE_ACK;
    ack.data.message_ack.channel_id = 9;
    ack.data.message_ack.client_nonce = 0xDEADBEEFCAFE1234ull;
    ack.data.message_ack.message_id = 777;
    ack.data.message_ack.sent_at_ms = 1765000001234LL;
    CHECK(roundtrip(&ack, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.type == PACKET_MESSAGE_ACK);
    CHECK(out.data.message_ack.channel_id == 9 && out.data.message_ack.message_id == 777);
    CHECK(out.data.message_ack.client_nonce == 0xDEADBEEFCAFE1234ull);
    CHECK(out.data.message_ack.sent_at_ms == 1765000001234LL);

    size_t len = 0;
    CHECK(proto_packet_encode(&ack, buf, sizeof(buf), &len) == ERR_OK);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_MALFORMED_PACKET);
    ack.data.message_ack.client_nonce = 0;
    CHECK(proto_packet_encode(&ack, buf, sizeof(buf), &len) != ERR_OK);
}

static void test_group_packets_roundtrip(void) {
    uint8_t buf[PROTO_MAX_PACKET_BYTES];
    Packet out = {0};
    Packet p = {0};
    p.type = PACKET_LEAVE_CHANNEL;
    p.data.leave_channel.channel_id = 5;
    CHECK(roundtrip(&p, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)) && out.data.leave_channel.channel_id == 5);

    p = (Packet){0};
    p.type = PACKET_KICK;
    p.data.kick.channel_id = 5;
    p.data.kick.user_id = 9;
    CHECK(roundtrip(&p, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)) && out.data.kick.user_id == 9);

    p = (Packet){0};
    p.type = PACKET_MEMBER_LEFT;
    p.data.member_left.channel_id = 5;
    p.data.member_left.user_id = 9;
    p.data.member_left.by_user_id = 1;
    CHECK(roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)) && out.data.member_left.by_user_id == 1);

    uint8_t sealed[163];
    for (size_t i = 0; i < sizeof(sealed); i++) {
        sealed[i] = (uint8_t)i;
    }
    p = (Packet){0};
    p.type = PACKET_SEND_SENDER_KEY;
    p.data.send_sender_key.channel_id = 5;
    p.data.send_sender_key.recipient_id = 9;
    p.data.send_sender_key.epoch = 0xDEADBEEFu;
    p.data.send_sender_key.ciphertext = bytes_make(sealed, sizeof(sealed));
    CHECK(roundtrip(&p, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.send_sender_key.epoch == 0xDEADBEEFu && out.data.send_sender_key.recipient_id == 9);
    CHECK(out.data.send_sender_key.ciphertext.len == sizeof(sealed) &&
          memcmp(out.data.send_sender_key.ciphertext.ptr, sealed, sizeof(sealed)) == 0);

    p = (Packet){0};
    p.type = PACKET_SENDER_KEY;
    p.data.sender_key.channel_id = 5;
    p.data.sender_key.sender_id = 1;
    p.data.sender_key.epoch = 7;
    p.data.sender_key.ciphertext = bytes_make(sealed, sizeof(sealed));
    CHECK(roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)) && out.data.sender_key.sender_id == 1);
    p.type = PACKET_SEND_SENDER_KEY;
    p.data.send_sender_key.channel_id = 5;
    p.data.send_sender_key.recipient_id = 9;
    p.data.send_sender_key.epoch = 7;
    p.data.send_sender_key.ciphertext = bytes_make(sealed, sizeof(sealed));
    CHECK(!roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
}

static void test_group_packets_reject_bad_fields(void) {
    uint8_t buf[PROTO_MAX_PACKET_BYTES];
    size_t len = 0;
    uint8_t big[PROTO_MAX_SENDER_KEY_BYTES + 1u] = {0};
    Packet p = {0};
    p.type = PACKET_SEND_SENDER_KEY;
    p.data.send_sender_key.channel_id = 5;
    p.data.send_sender_key.recipient_id = 9;
    p.data.send_sender_key.epoch = 0;
    p.data.send_sender_key.ciphertext = bytes_make(big, 16);
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) != ERR_OK);
    p.data.send_sender_key.epoch = 1;
    p.data.send_sender_key.ciphertext = bytes_make(big, sizeof(big));
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) != ERR_OK);
    p.data.send_sender_key.ciphertext = bytes_make(big, 0);
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) != ERR_OK);
    p = (Packet){0};
    p.type = PACKET_KICK;
    p.data.kick.channel_id = 0;
    p.data.kick.user_id = 9;
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) != ERR_OK);
}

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
        noise[pos] = (uint8_t)((i % 2) ? (1 + i % 5) : (0x41 + i % 7));
        Packet out = {0};
        ProtoDirection dir = (i % 2) ? PROTO_DIR_TO_SERVER : PROTO_DIR_TO_CLIENT;
        if (len > 0 && proto_packet_decode(input, dir, &out) == ERR_OK) {
            accepted++;
        }
        ProtoFrameHeader fhdr = {0};
        ByteSlice payload = {0};
        size_t consumed = 0;
        ErrCode err = proto_frame_parse(input, &fhdr, &payload, &consumed);
        CHECK(err == ERR_OK || err == ERR_FRAME_EMPTY || err == ERR_FRAME_TOO_LARGE ||
              err == ERR_MALFORMED_PACKET);
        CHECK(consumed <= len);
        pos += len;
    }
    fprintf(stderr, "    garbage packets accepted as valid: %d (expected ~0)\n", accepted);
}

static size_t encode_len(const Packet *p, uint8_t *buf, size_t cap) {
    size_t len = 0;
    return (proto_packet_encode(p, buf, cap, &len) == ERR_OK) ? len : 0u;
}

static void test_v13_packets_roundtrip(void) {
    uint8_t buf[256];
    Packet in = {0};
    Packet out = {0};
    in.type = PACKET_PIN_SET;
    in.data.pin_set.channel_id = 7;
    in.data.pin_set.message_id = 99;
    in.data.pin_set.is_pinned = true;
    CHECK(roundtrip(&in, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.pin_set.channel_id == 7 && out.data.pin_set.message_id == 99 && out.data.pin_set.is_pinned);

    memset(&in, 0, sizeof(in));
    in.type = PACKET_PIN_UPDATE;
    in.data.pin_update.channel_id = 7;
    in.data.pin_update.message_id = 99;
    in.data.pin_update.pinned_by = 3;
    in.data.pin_update.pinned_at_ms = 1700000000000;
    in.data.pin_update.is_pinned = false;
    CHECK(roundtrip(&in, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.pin_update.pinned_by == 3 && out.data.pin_update.pinned_at_ms == 1700000000000 &&
          !out.data.pin_update.is_pinned);

    memset(&in, 0, sizeof(in));
    in.type = PACKET_TYPING;
    in.data.typing.channel_id = 7;
    CHECK(roundtrip(&in, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.typing.channel_id == 7 && out.data.typing.user_id == 0);
    in.data.typing.user_id = 5;
    CHECK(roundtrip(&in, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.typing.user_id == 5);

    memset(&in, 0, sizeof(in));
    in.type = PACKET_READ_CURSOR;
    in.data.read_cursor.channel_id = 7;
    in.data.read_cursor.last_read_message_id = 0;
    in.data.read_cursor.share_receipt = true;
    CHECK(roundtrip(&in, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.read_cursor.share_receipt && out.data.read_cursor.last_read_message_id == 0);
    in.data.read_cursor.last_read_message_id = 42;
    in.data.read_cursor.user_id = 5;
    in.data.read_cursor.read_at_ms = 123;
    CHECK(roundtrip(&in, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.read_cursor.user_id == 5 && out.data.read_cursor.read_at_ms == 123 &&
          out.data.read_cursor.last_read_message_id == 42);
}

static void test_v13_typing_is_ephemeral(void) {
    Packet p = {0};
    p.type = PACKET_TYPING;
    p.data.typing.channel_id = 9;
    ProtoFrameHeader hdr = proto_packet_frame_header(&p, 10, PROTO_FLAG_NONE);
    CHECK((hdr.flags & PROTO_FLAG_EPHEMERAL) != 0 && hdr.channel_id == 9);
    p.type = PACKET_PIN_SET;
    p.data.pin_set.channel_id = 9;
    p.data.pin_set.message_id = 4;
    hdr = proto_packet_frame_header(&p, 10, PROTO_FLAG_NONE);
    CHECK((hdr.flags & PROTO_FLAG_EPHEMERAL) == 0 && hdr.message_id == 4);
}

static void test_v13_direction_rejection(void) {
    uint8_t buf[256];
    Packet in = {0};
    Packet out = {0};
    in.type = PACKET_PIN_SET;
    in.data.pin_set.channel_id = 1;
    in.data.pin_set.message_id = 2;
    size_t len = encode_len(&in, buf, sizeof(buf));
    CHECK(len > 0 && proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);

    memset(&in, 0, sizeof(in));
    in.type = PACKET_PIN_UPDATE;
    in.data.pin_update.channel_id = 1;
    in.data.pin_update.message_id = 2;
    in.data.pin_update.pinned_by = 3;
    len = encode_len(&in, buf, sizeof(buf));
    CHECK(len > 0 && proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_MALFORMED_PACKET);

    memset(&in, 0, sizeof(in));
    in.type = PACKET_TYPING;
    in.data.typing.channel_id = 1;
    in.data.typing.user_id = 2;
    len = encode_len(&in, buf, sizeof(buf));
    CHECK(len > 0 && proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_MALFORMED_PACKET);
    in.data.typing.user_id = 0;
    len = encode_len(&in, buf, sizeof(buf));
    CHECK(len > 0 && proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);

    memset(&in, 0, sizeof(in));
    in.type = PACKET_READ_CURSOR;
    in.data.read_cursor.channel_id = 1;
    len = encode_len(&in, buf, sizeof(buf));
    CHECK(len > 0 && proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);
}

static void test_v13_truncation_and_bad_fields(void) {
    uint8_t buf[256];
    Packet in = {0};
    Packet out = {0};
    in.type = PACKET_PIN_UPDATE;
    in.data.pin_update.channel_id = 1;
    in.data.pin_update.message_id = 2;
    in.data.pin_update.pinned_by = 3;
    in.data.pin_update.pinned_at_ms = 4;
    size_t len = encode_len(&in, buf, sizeof(buf));
    CHECK(len > 0);
    for (size_t cut = 1; cut < len; cut++) {
        CHECK(proto_packet_decode(bytes_make(buf, cut), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);
    }
    buf[len] = 0;
    CHECK(proto_packet_decode(bytes_make(buf, len + 1), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);
    buf[len - 1] = 2;
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);
    buf[len - 1] = 1;
    memset(&buf[25], 0xFF, 8);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);

    memset(&in, 0, sizeof(in));
    in.type = PACKET_PIN_SET;
    in.data.pin_set.channel_id = 1;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_INVALID_ARG);
    uint8_t zero_msg[18] = {(uint8_t)PACKET_PIN_SET, 0, 0, 0, 0, 0, 0, 0, 1};
    CHECK(proto_packet_decode(bytes_make(zero_msg, sizeof(zero_msg)), PROTO_DIR_TO_SERVER, &out) ==
          ERR_MALFORMED_PACKET);
    memset(&in, 0, sizeof(in));
    in.type = PACKET_TYPING;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_INVALID_ARG);
    in.data.typing.channel_id = 1;
    CHECK(proto_packet_encode(&in, buf, 4, &len) == ERR_BUFFER_TOO_SMALL);
}

static void test_v13_part14b_packets(void) {
    uint8_t buf[PROTO_MAX_PACKET_BYTES];
    uint8_t ct[64];
    for (size_t i = 0; i < sizeof(ct); i++) {
        ct[i] = (uint8_t)(i ^ 0x5Au);
    }

    Packet in = {0};
    Packet out = {0};
    in.type = PACKET_SCHEDULED_CREATE;
    in.data.scheduled_create.channel_id = 42u;
    in.data.scheduled_create.deliver_at_ms = 1796900000123ll;
    in.data.scheduled_create.parent_id = 77u;
    in.data.scheduled_create.broadcast_to_channel = true;
    in.data.scheduled_create.has_blob = false;
    in.data.scheduled_create.ciphertext = bytes_make(ct, sizeof(ct));
    size_t len = encode_len(&in, buf, sizeof(buf));
    CHECK(len > 0);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_OK);
    CHECK(out.type == PACKET_SCHEDULED_CREATE);
    CHECK(out.data.scheduled_create.channel_id == 42u);
    CHECK(out.data.scheduled_create.deliver_at_ms == 1796900000123ll);
    CHECK(out.data.scheduled_create.parent_id == 77u);
    CHECK(out.data.scheduled_create.broadcast_to_channel);
    CHECK(out.data.scheduled_create.ciphertext.len == sizeof(ct));
    CHECK(memcmp(out.data.scheduled_create.ciphertext.ptr, ct, sizeof(ct)) == 0);
    for (size_t cut = 1; cut < len; cut++) {
        CHECK(proto_packet_decode(bytes_make(buf, cut), PROTO_DIR_TO_SERVER, &out) == ERR_MALFORMED_PACKET);
    }

    memset(&in, 0, sizeof(in));
    in.type = PACKET_SCHEDULED_CANCEL;
    in.data.scheduled_cancel.scheduled_id = 9001u;
    len = encode_len(&in, buf, sizeof(buf));
    CHECK(len > 0);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_OK);
    CHECK(out.data.scheduled_cancel.scheduled_id == 9001u);

    memset(&in, 0, sizeof(in));
    in.type = PACKET_SCHEDULED_LIST;
    len = encode_len(&in, buf, sizeof(buf));
    CHECK(len == 1u);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_OK);

    memset(&in, 0, sizeof(in));
    in.type = PACKET_SCHEDULED_ITEM;
    in.data.scheduled_item.scheduled_id = 55u;
    in.data.scheduled_item.channel_id = 42u;
    in.data.scheduled_item.deliver_at_ms = 1796900000123ll;
    in.data.scheduled_item.created_at_ms = 1796800000000ll;
    in.data.scheduled_item.status = PROTO_SCHED_PENDING;
    len = encode_len(&in, buf, sizeof(buf));
    CHECK(len > 0);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_MALFORMED_PACKET);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_OK);
    CHECK(out.data.scheduled_item.scheduled_id == 55u);
    CHECK(out.data.scheduled_item.status == PROTO_SCHED_PENDING);

    buf[len - 1u] = 9u;
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_MALFORMED_PACKET);

    memset(&in, 0, sizeof(in));
    in.type = PACKET_SCHEDULED_LIST_DONE;
    in.data.scheduled_list_done.count = 3u;
    len = encode_len(&in, buf, sizeof(buf));
    CHECK(len == 5u);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_MALFORMED_PACKET);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_OK);
    CHECK(out.data.scheduled_list_done.count == 3u);

    memset(&in, 0, sizeof(in));
    in.type = PACKET_BOOKMARK_SYNC;
    in.data.bookmark_sync.is_from_server = false;
    in.data.bookmark_sync.version = 12u;
    in.data.bookmark_sync.blob = bytes_make(ct, sizeof(ct));
    len = encode_len(&in, buf, sizeof(buf));
    CHECK(len > 0);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) == ERR_OK);
    CHECK(out.data.bookmark_sync.version == 12u && out.data.bookmark_sync.blob.len == sizeof(ct));
    in.data.bookmark_sync.is_from_server = true;
    in.data.bookmark_sync.updated_at_ms = 1796800000111ll;
    len = encode_len(&in, buf, sizeof(buf));
    CHECK(len > 0);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) == ERR_OK);
    CHECK(out.data.bookmark_sync.updated_at_ms == 1796800000111ll);

    in.data.bookmark_sync.version = 0;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_INVALID_ARG);
    in.data.bookmark_sync.version = 1u;
    in.data.bookmark_sync.blob = bytes_make(ct, PROTO_MAX_BOOKMARK_BLOB_BYTES + 1u);
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_INVALID_ARG);
}

static void put_ids(uint8_t *out, const uint64_t *ids, size_t count) {
    for (size_t i = 0; i < count; i++) {
        for (size_t b = 0; b < 8u; b++) {
            out[i * 8u + b] = (uint8_t)(ids[i] >> (56u - 8u * b));
        }
    }
}

static void test_v14_presence_and_groups(void) {
    uint8_t buf[4096];
    Packet out = {0};
    Packet p = {0};
    p.type = PACKET_SET_PRESENCE;
    p.data.set_presence.presence = PROTO_PRESENCE_DND;
    CHECK(roundtrip(&p, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)) &&
          out.data.set_presence.presence == PROTO_PRESENCE_DND);
    p.data.set_presence.presence = PROTO_PRESENCE_OFFLINE;
    size_t len = 0;
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) != ERR_OK);

    uint64_t ids[3] = {2, 9, 300};
    uint8_t raw[24];
    put_ids(raw, ids, 3);
    p = (Packet){0};
    p.type = PACKET_USER_GROUP_SET;
    p.data.user_group_set.name = str_from_cstr("design");
    p.data.user_group_set.member_ids = bytes_make(raw, sizeof(raw));
    CHECK(roundtrip(&p, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(str_equals(out.data.user_group_set.name, str_from_cstr("design")));
    CHECK(out.data.user_group_set.member_ids.len == 24u);
    CHECK(proto_ids_at(out.data.user_group_set.member_ids, 2) == 300u);
    uint64_t unsorted[2] = {9, 2};
    put_ids(raw, unsorted, 2);
    p.data.user_group_set.member_ids = bytes_make(raw, 16);
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) != ERR_OK);
    put_ids(raw, ids, 3);
    p.data.user_group_set.member_ids = bytes_make(raw, 24);
    p.data.user_group_set.name = str_from_cstr("here");
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) != ERR_OK);
    CHECK(proto_group_name_is_valid(str_from_cstr("on-call_2")));
    CHECK(!proto_group_name_is_valid(str_from_cstr("Has Space")));
    CHECK(!proto_group_name_is_valid(str_from_cstr("everyone")));

    p = (Packet){0};
    p.type = PACKET_USER_GROUP;
    p.data.user_group.group_id = 5;
    p.data.user_group.creator_id = 2;
    p.data.user_group.name = str_from_cstr("design");
    p.data.user_group.member_ids = bytes_make(raw, 24);
    CHECK(roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.user_group.group_id == 5u && out.data.user_group.creator_id == 2u &&
          !out.data.user_group.is_deleted && proto_ids_at(out.data.user_group.member_ids, 0) == 2u);
}

static void test_v14_account_security(void) {
    uint8_t buf[4096];
    Packet out = {0};
    Packet p = {0};
    p.type = PACKET_CHANGE_PASSWORD;
    p.data.change_password.old_password = str_from_cstr("correct horse");
    p.data.change_password.new_password = str_from_cstr("battery staple!");
    CHECK(roundtrip(&p, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(str_equals(out.data.change_password.new_password, str_from_cstr("battery staple!")));
    p = (Packet){0};
    p.type = PACKET_CHANGE_PASSWORD;
    p.data.change_password.is_from_server = true;
    memset(p.data.change_password.token, 0xAB, PROTO_TOKEN_BYTES);
    CHECK(roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.change_password.token[PROTO_TOKEN_BYTES - 1u] == 0xABu);

    p = (Packet){0};
    p.type = PACKET_TOTP;
    p.data.totp.action = PROTO_TOTP_CONFIRM;
    p.data.totp.code = 123456;
    CHECK(roundtrip(&p, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.totp.action == PROTO_TOTP_CONFIRM && out.data.totp.code == 123456u);
    p.data.totp.code = PROTO_TOTP_MAX_CODE + 1u;
    size_t len = 0;
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) != ERR_OK);

    p = (Packet){0};
    p.type = PACKET_TOTP;
    p.data.totp.is_from_server = true;
    p.data.totp.state = PROTO_TOTP_STATE_PENDING;
    memset(p.data.totp.secret, 0x5A, PROTO_TOTP_SECRET_BYTES);
    CHECK(roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.totp.state == PROTO_TOTP_STATE_PENDING && out.data.totp.secret[0] == 0x5Au);

    p = (Packet){0};
    p.type = PACKET_TOTP_VERIFY;
    p.data.totp_verify.code = 654321;
    CHECK(roundtrip(&p, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(!out.data.totp_verify.is_recovery && out.data.totp_verify.code == 654321u);
    p = (Packet){0};
    p.type = PACKET_TOTP_VERIFY;
    p.data.totp_verify.is_from_server = true;
    p.data.totp_verify.is_retry = true;
    CHECK(roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)) && out.data.totp_verify.is_retry);
}

static void test_v14_key_sync(void) {
    uint8_t buf[4096];
    Packet out = {0};
    uint8_t blob[64];
    memset(blob, 7, sizeof(blob));
    Packet p = {0};
    p.type = PACKET_KEY_BACKUP;
    p.data.key_backup.op = PROTO_KEY_BACKUP_PUT;
    p.data.key_backup.blob = bytes_make(blob, sizeof(blob));
    CHECK(roundtrip(&p, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.key_backup.op == PROTO_KEY_BACKUP_PUT && out.data.key_backup.blob.len == sizeof(blob));
    p.data.key_backup.blob = (ByteSlice){0};
    size_t len = 0;
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) != ERR_OK);

    uint8_t key[PROTO_DEVICE_LINK_KEY_BYTES];
    memset(key, 3, sizeof(key));
    p = (Packet){0};
    p.type = PACKET_DEVICE_LINK;
    p.data.device_link.link_id = 77;
    p.data.device_link.step = PROTO_LINK_OFFER;
    p.data.device_link.data = bytes_make(key, sizeof(key));
    CHECK(roundtrip(&p, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.device_link.link_id == 77u && out.data.device_link.step == PROTO_LINK_OFFER);
    p.data.device_link.data = bytes_make(key, sizeof(key) - 1u);
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) != ERR_OK);
    p.data.device_link.step = PROTO_LINK_CANCEL;
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) != ERR_OK);
    p.data.device_link.data = (ByteSlice){0};
    CHECK(roundtrip(&p, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    p.data.device_link.link_id = 0;
    CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) != ERR_OK);
}

static void test_v14_profile_extras(void) {
    ProfileExtras in = {0};
    in.status_emoji = str_from_cstr("palm_tree");
    in.status_expires_at_ms = 1800000000000;
    in.pronouns = str_from_cstr("they/them");
    in.title = str_from_cstr("Engineer");
    in.timezone = str_from_cstr("Europe/Lisbon");
    in.utc_offset_min = 60;
    in.field_count = 1;
    in.fields[0] = (ProfileField){.index = 2, .value = str_from_cstr("Platform")};
    uint8_t buf[PROTO_MAX_PROFILE_EXTRAS_BYTES];
    size_t len = 0;
    CHECK(proto_profile_extras_encode(&in, buf, sizeof(buf), &len) == ERR_OK);
    ProfileExtras out = {0};
    CHECK(proto_profile_extras_decode(bytes_make(buf, len), &out) == ERR_OK);
    CHECK(str_equals(out.status_emoji, in.status_emoji) && out.status_expires_at_ms == in.status_expires_at_ms);
    CHECK(str_equals(out.timezone, in.timezone) && out.utc_offset_min == 60);
    CHECK(out.field_count == 1u && out.fields[0].index == 2u && str_equals(out.fields[0].value, in.fields[0].value));
    CHECK(proto_profile_extras_decode(bytes_make(buf, len - 1u), &out) != ERR_OK);
    buf[len] = 0;
    CHECK(proto_profile_extras_decode(bytes_make(buf, len + 1u), &out) != ERR_OK);
}

static void test_v19_admin_roundtrip_and_rejects(void) {
    static uint8_t buf[PROTO_MAX_PACKET_BYTES];
    Packet in = {.type = PACKET_ADMIN};
    in.data.admin.op = PROTO_ADMIN_SET_ROLE;
    in.data.admin.target_id = 7;
    in.data.admin.target2_id = 9;
    in.data.admin.value = PROTO_ROLE_ADMIN;
    in.data.admin.text = str_from_cstr("note");
    Packet out = {0};
    CHECK(roundtrip(&in, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.admin.op == PROTO_ADMIN_SET_ROLE && out.data.admin.target_id == 7 &&
          out.data.admin.target2_id == 9 && out.data.admin.value == PROTO_ROLE_ADMIN);
    CHECK(str_equals(out.data.admin.text, in.data.admin.text));
    size_t len = 0;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_OK);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) != ERR_OK);
    in.data.admin.op = (ProtoAdminOp)0;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
    in.data.admin.op = (ProtoAdminOp)(PROTO_ADMIN_OP_MAX + 1);
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
    in.data.admin.op = PROTO_ADMIN_EMOTE_RENAME;
    in.data.admin.text = str_from_cstr("a\nb");
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
    char longer[PROTO_MAX_ADMIN_TEXT_BYTES + 2];
    memset(longer, 'a', sizeof(longer));
    in.data.admin.text = str_make(longer, sizeof(longer));
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);
}

static void test_v19_report_and_answers_roundtrip(void) {
    static uint8_t buf[PROTO_MAX_PACKET_BYTES];
    static const uint8_t sealed[100] = {1, 2, 3};
    Packet in = {.type = PACKET_REPORT_MESSAGE};
    in.data.report_message.channel_id = 3;
    in.data.report_message.message_id = 44;
    in.data.report_message.reason = PROTO_REPORT_HARASSMENT;
    in.data.report_message.note = str_from_cstr("repeatedly");
    in.data.report_message.sealed = bytes_make(sealed, sizeof(sealed));
    Packet out = {0};
    CHECK(roundtrip(&in, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.report_message.message_id == 44 && out.data.report_message.reason == PROTO_REPORT_HARASSMENT);
    CHECK(out.data.report_message.sealed.len == sizeof(sealed));
    size_t len = 0;
    in.data.report_message.reason = (ProtoReportReason)0;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) != ERR_OK);

    Packet audit = {.type = PACKET_ADMIN_AUDIT};
    audit.data.admin_audit.entry_id = 12;
    audit.data.admin_audit.at_ms = 1700000000000;
    audit.data.admin_audit.action = 2;
    audit.data.admin_audit.target_kind = 1;
    audit.data.admin_audit.target_id = 5;
    audit.data.admin_audit.detail = str_from_cstr("member->admin");
    memset(audit.data.admin_audit.hash, 0xAB, sizeof(audit.data.admin_audit.hash));
    CHECK(roundtrip(&audit, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.admin_audit.entry_id == 12 && out.data.admin_audit.action == 2);
    CHECK(str_equals(out.data.admin_audit.detail, audit.data.admin_audit.detail));
    CHECK(out.data.admin_audit.hash[31] == 0xAB);
    CHECK(proto_packet_encode(&audit, buf, sizeof(buf), &len) == ERR_OK);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &out) != ERR_OK);

    Packet result = {.type = PACKET_ADMIN_RESULT};
    result.data.admin_result.op = PROTO_ADMIN_EXPORT;
    result.data.admin_result.target_id = 0;
    result.data.admin_result.value = 123456;
    result.data.admin_result.text = str_from_cstr("clack-export-workspace-20261216-120000.zip");
    CHECK(roundtrip(&result, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.admin_result.value == 123456 && str_equals(out.data.admin_result.text, result.data.admin_result.text));

    Packet mod = {.type = PACKET_MODERATION};
    mod.data.moderation.kind = PROTO_MODERATION_MESSAGE_REMOVED;
    mod.data.moderation.channel_id = 3;
    mod.data.moderation.message_id = 44;
    mod.data.moderation.by_user_id = 1;
    mod.data.moderation.note = str_from_cstr("");
    CHECK(roundtrip(&mod, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.moderation.kind == PROTO_MODERATION_MESSAGE_REMOVED && out.data.moderation.message_id == 44);
    mod.data.moderation.kind = (ProtoModerationKind)9;
    CHECK(proto_packet_encode(&mod, buf, sizeof(buf), &len) != ERR_OK);

    in.data.report_message.reason = PROTO_REPORT_SPAM;
    CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_OK);
    for (size_t cut = 1; cut < len; cut++) {
        CHECK(proto_packet_decode(bytes_make(buf, cut), PROTO_DIR_TO_SERVER, &out) != ERR_OK);
    }

    Packet legacy_stats = {.type = PACKET_ADMIN_STATS};
    legacy_stats.data.admin_stats.db_bytes = 4096u;
    legacy_stats.data.admin_stats.segment_bytes = 8192u;
    legacy_stats.data.admin_stats.segment_records = 15u;
    legacy_stats.data.admin_stats.blob_bytes = 2048u;
    legacy_stats.data.admin_stats.blob_files = 2u;
    legacy_stats.data.admin_stats.user_count = 4u;
    legacy_stats.data.admin_stats.channel_count = 3u;
    legacy_stats.data.admin_stats.emoji_policy = PROTO_EMOJI_POLICY_EVERYONE;
    CHECK(roundtrip(&legacy_stats, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(!out.data.admin_stats.has_health && out.data.admin_stats.db_bytes == 4096u);

    Packet stats = legacy_stats;
    stats.data.admin_stats.has_health = true;
    stats.data.admin_stats.health_flags = PROTO_HEALTH_DB_OK | PROTO_HEALTH_SEGLOG_OK | PROTO_HEALTH_TLS_ON;
    stats.data.admin_stats.users_online = 3u;
    stats.data.admin_stats.connections_active = 5u;
    stats.data.admin_stats.huddles_active = 1u;
    stats.data.admin_stats.uptime_seconds = 3661u;
    stats.data.admin_stats.resident_memory_bytes = 16777216u;
    stats.data.admin_stats.sqlite_wal_bytes = 4096u;
    stats.data.admin_stats.last_backup_unix = 1797800000u;
    stats.data.admin_stats.tls_cert_expiry_unix = 1800000000u;
    stats.data.admin_stats.fed_peer_count = 2u;
    stats.data.admin_stats.fed_peers[0].is_up = true;
    stats.data.admin_stats.fed_peers[0].label = str_from_cstr("acme");
    stats.data.admin_stats.fed_peers[1].is_up = false;
    stats.data.admin_stats.fed_peers[1].label = str_from_cstr("globex");
    CHECK(roundtrip(&stats, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.admin_stats.has_health);
    CHECK(out.data.admin_stats.health_flags == (PROTO_HEALTH_DB_OK | PROTO_HEALTH_SEGLOG_OK | PROTO_HEALTH_TLS_ON));
    CHECK(out.data.admin_stats.users_online == 3u && out.data.admin_stats.connections_active == 5u);
    CHECK(out.data.admin_stats.huddles_active == 1u && out.data.admin_stats.uptime_seconds == 3661u);
    CHECK(out.data.admin_stats.resident_memory_bytes == 16777216u && out.data.admin_stats.sqlite_wal_bytes == 4096u);
    CHECK(out.data.admin_stats.last_backup_unix == 1797800000u && out.data.admin_stats.tls_cert_expiry_unix == 1800000000u);
    CHECK(out.data.admin_stats.fed_peer_count == 2u && out.data.admin_stats.fed_peers[0].is_up &&
          str_equals(out.data.admin_stats.fed_peers[0].label, str_from_cstr("acme")));
    CHECK(!out.data.admin_stats.fed_peers[1].is_up &&
          str_equals(out.data.admin_stats.fed_peers[1].label, str_from_cstr("globex")));
    CHECK(proto_packet_encode(&stats, buf, sizeof(buf), &len) == ERR_OK);
    for (size_t cut = 1; cut < len; cut++) {
        CHECK(proto_packet_decode(bytes_make(buf, cut), PROTO_DIR_TO_CLIENT, &out) != ERR_OK ||
              !out.data.admin_stats.has_health);
    }
    stats.data.admin_stats.health_flags = 0x80u;
    CHECK(proto_packet_encode(&stats, buf, sizeof(buf), &len) != ERR_OK);
    stats.data.admin_stats.health_flags = PROTO_HEALTH_DB_OK;
    stats.data.admin_stats.fed_peer_count = PROTO_MAX_FED_PEERS + 1u;
    CHECK(proto_packet_encode(&stats, buf, sizeof(buf), &len) != ERR_OK);
}

static void test_v20_bot_packets_roundtrip(void) {
    static uint8_t buf[PROTO_MAX_PACKET_BYTES];
    Packet out = {0};
    size_t len = 0;
    Packet reg = {.type = PACKET_COMMAND_REGISTER};
    reg.data.command_register.name = str_from_cstr("deploy");
    reg.data.command_register.usage = str_from_cstr("<env>");
    CHECK(roundtrip(&reg, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(str_equals(out.data.command_register.usage, reg.data.command_register.usage));
    static const char *const BAD_NAMES[] = {"", "Deploy", "a b", "-x", "a/b", "caf\303\251"};
    for (size_t i = 0; i < sizeof(BAD_NAMES) / sizeof(BAD_NAMES[0]); i++) {
        reg.data.command_register.name = str_from_cstr(BAD_NAMES[i]);
        CHECK(proto_packet_encode(&reg, buf, sizeof(buf), &len) != ERR_OK);
    }
    static char args[PROTO_MAX_COMMAND_ARGS_BYTES + 1];
    memset(args, 'a', sizeof(args));
    Packet invoke = {.type = PACKET_COMMAND_INVOKE};
    invoke.data.command_invoke.channel_id = 3;
    invoke.data.command_invoke.name = str_from_cstr("deploy");
    invoke.data.command_invoke.args = str_make(args, sizeof(args) - 1u);
    CHECK(roundtrip(&invoke, PROTO_DIR_TO_SERVER, &out, buf, sizeof(buf)));
    CHECK(out.data.command_invoke.args.len == PROTO_MAX_COMMAND_ARGS_BYTES);
    CHECK(proto_packet_encode(&invoke, buf, sizeof(buf), &len) == ERR_OK);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &out) != ERR_OK);
    for (size_t cut = 1; cut < len; cut++) {
        CHECK(proto_packet_decode(bytes_make(buf, cut), PROTO_DIR_TO_SERVER, &out) != ERR_OK);
    }
    invoke.data.command_invoke.args = str_make(args, sizeof(args));
    CHECK(proto_packet_encode(&invoke, buf, sizeof(buf), &len) != ERR_OK);
}

static void test_v20_bot_event_signs_every_field(void) {
    static uint8_t buf[PROTO_MAX_PACKET_BYTES];
    static uint8_t first[PROTO_MAX_PACKET_BYTES];
    size_t first_len = 0;
    size_t len = 0;
    Packet out = {0};
    Packet evt = {.type = PACKET_BOT_EVENT};
    evt.data.bot_event.kind = PROTO_BOT_EVENT_ACTION;
    evt.data.bot_event.interaction_id = 11;
    evt.data.bot_event.user_id = 2;
    evt.data.bot_event.channel_id = 3;
    evt.data.bot_event.message_id = 4;
    evt.data.bot_event.issued_at_ms = 1700000000000;
    evt.data.bot_event.name = str_from_cstr("yes");
    evt.data.bot_event.user_name = str_from_cstr("alice");
    evt.data.bot_event.value = str_from_cstr("y1");
    memset(evt.data.bot_event.signature, 0xCD, sizeof(evt.data.bot_event.signature));
    CHECK(roundtrip(&evt, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    CHECK(out.data.bot_event.signature[31] == 0xCD && str_equals(out.data.bot_event.value, str_from_cstr("y1")));
    CHECK(proto_bot_event_signed_bytes(&evt, 9, first, sizeof(first), &first_len) == ERR_OK);
    CHECK(proto_bot_event_signed_bytes(&evt, 10, buf, sizeof(buf), &len) == ERR_OK);
    CHECK(len == first_len && memcmp(first, buf, len) != 0);
    evt.data.bot_event.value = str_from_cstr("y2");
    CHECK(proto_bot_event_signed_bytes(&evt, 9, buf, sizeof(buf), &len) == ERR_OK);
    CHECK(len == first_len && memcmp(first, buf, len) != 0);
    CHECK(proto_bot_event_signed_bytes(&evt, 9, buf, 8, &len) == ERR_BUFFER_TOO_SMALL);
}

static void test_v20_admin_app_packets(void) {
    static uint8_t buf[PROTO_MAX_PACKET_BYTES];
    size_t len = 0;
    Packet out = {0};
    Packet bot = {.type = PACKET_ADMIN_BOT};
    bot.data.admin_bot.user_id = 5;
    bot.data.admin_bot.scopes = PROTO_SCOPE_MASK;
    bot.data.admin_bot.name = str_from_cstr("ci");
    CHECK(roundtrip(&bot, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)) && out.data.admin_bot.scopes == PROTO_SCOPE_MASK);
    bot.data.admin_bot.scopes = 0x20u;
    CHECK(proto_packet_encode(&bot, buf, sizeof(buf), &len) != ERR_OK);
    Packet log = {.type = PACKET_ADMIN_DELIVERY};
    log.data.admin_delivery.kind = PROTO_DELIVERY_WEBHOOK;
    log.data.admin_delivery.detail = str_from_cstr("GitHub CI: rate limited");
    CHECK(roundtrip(&log, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));
    log.data.admin_delivery.kind = (ProtoDeliveryKind)9;
    CHECK(proto_packet_encode(&log, buf, sizeof(buf), &len) != ERR_OK);
}

int main(void) {
    if (sodium_init() < 0) {
        return 1;
    }
    RUN_TEST(test_frame_needs_more_bytes);
    RUN_TEST(test_v14_presence_and_groups);
    RUN_TEST(test_v14_account_security);
    RUN_TEST(test_v14_key_sync);
    RUN_TEST(test_v14_profile_extras);
    RUN_TEST(test_frame_rejects_empty_and_oversized);
    RUN_TEST(test_frame_two_back_to_back);
    RUN_TEST(test_hello_roundtrip_and_rejects);
    RUN_TEST(test_hub_hello_roundtrip);
    RUN_TEST(test_message_roundtrip);
    RUN_TEST(test_auth_and_welcome_roundtrip);
    RUN_TEST(test_auth_rejects_bad_credentials);
    RUN_TEST(test_auth_reset_roundtrip_and_rejects);
    RUN_TEST(test_profile_packets_roundtrip);
    RUN_TEST(test_small_packets_roundtrip);
    RUN_TEST(test_channel_kinds_roundtrip);
    RUN_TEST(test_channel_decode_rejects_bad_kinds);
    RUN_TEST(test_names_are_strict);
    RUN_TEST(test_attachment_packets_roundtrip);
    RUN_TEST(test_attachment_rejects_bad_fields);
    RUN_TEST(test_blob_chunks_are_bounded);
    RUN_TEST(test_emoji_packets_roundtrip);
    RUN_TEST(test_emoji_packets_reject_bad_fields);
    RUN_TEST(test_call_packets_roundtrip_and_rejects);
    RUN_TEST(test_optimistic_nonce_and_ack_roundtrip);
    RUN_TEST(test_encode_rejects_invalid_input);
    RUN_TEST(test_decode_rejects_malformed);
    RUN_TEST(test_group_packets_roundtrip);
    RUN_TEST(test_group_packets_reject_bad_fields);
    RUN_TEST(test_decode_random_garbage);
    RUN_TEST(test_v13_packets_roundtrip);
    RUN_TEST(test_v13_typing_is_ephemeral);
    RUN_TEST(test_v13_direction_rejection);
    RUN_TEST(test_v13_truncation_and_bad_fields);
    RUN_TEST(test_v13_part14b_packets);
    RUN_TEST(test_v19_admin_roundtrip_and_rejects);
    RUN_TEST(test_v19_report_and_answers_roundtrip);
    RUN_TEST(test_v20_bot_packets_roundtrip);
    RUN_TEST(test_v20_bot_event_signs_every_field);
    RUN_TEST(test_v20_admin_app_packets);
    return test_finish("protocol");
}
