#ifndef CLACK_NET_PROTOCOL_INTERNAL_H
#define CLACK_NET_PROTOCOL_INTERNAL_H

// Shared only by protocol.c, protocol_v14.c and protocol_v15.c: the
// bounds-checked body reader and writer, and the v14 (Part 15) and v15
// (Part 16) packet hooks protocol.c's dispatch switches call. Not part of
// the public protocol API.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "net/protocol.h"

// Bounds-checked sequential reader: every read verifies the remaining length,
// so a short or lying payload can never cause an out-of-bounds access.
typedef struct {
    ByteSlice data;
    size_t pos;
} Reader;

// Bounds-checked sequential writer. A write that would overflow sets
// `has_overflowed` and writes nothing, so encoders can emit every field and
// check once at the end.
typedef struct {
    uint8_t *out;
    size_t cap;
    size_t pos;
    bool has_overflowed;
} Writer;

bool reader_take(Reader *r, size_t count, const uint8_t **out);
bool reader_u8(Reader *r, uint8_t *out);
bool reader_u16(Reader *r, uint16_t *out);
bool reader_u32(Reader *r, uint32_t *out);
bool reader_u64(Reader *r, uint64_t *out);
bool reader_bool(Reader *r, bool *out);           // Only 0 and 1.
bool reader_id(Reader *r, uint64_t *out);         // Non-zero u64.
bool reader_name(Reader *r, StrSlice *out);       // u8 length, 1..PROTO_MAX_NAME_BYTES.
// u8 length (<= max_len, may be 0). Content validation is the caller's.
bool reader_short_text(Reader *r, size_t max_len, StrSlice *out);
bool reader_fixed_bytes(Reader *r, uint8_t *out, size_t count);
bool reader_time_ms(Reader *r, int64_t *out);     // u64 <= INT64_MAX.

void writer_u8(Writer *w, uint8_t value);
void writer_u16(Writer *w, uint16_t value);
void writer_u32(Writer *w, uint32_t value);
void writer_u64(Writer *w, uint64_t value);
void writer_bytes(Writer *w, const void *data, size_t len);
void writer_name(Writer *w, StrSlice name);
void writer_short_text(Writer *w, StrSlice text);

// --- v14 hooks (protocol_v14.c) ---------------------------------------------

// The rich profile tail shared by SET_PROFILE and PROFILE.
void proto_write_profile_extras(Writer *w, const ProfileExtras *extras);
bool proto_read_profile_extras(Reader *r, ProfileExtras *out);
// WORKSPACE_INFO's admin-defined profile field labels.
void proto_write_profile_field_labels(Writer *w, uint8_t count, const StrSlice *labels);
bool proto_read_profile_field_labels(Reader *r, uint8_t *out_count, StrSlice *out_labels);
bool proto_profile_field_labels_are_valid(uint8_t count, const StrSlice *labels);

// True for the packet types protocol_v14.c owns.
bool proto_v14_owns(PacketType type);
bool proto_v14_is_encodable(const Packet *p);
void proto_v14_write_body(Writer *w, const Packet *p);
bool proto_v14_decode_to_server(Reader *r, Packet *p);
bool proto_v14_decode_to_client(Reader *r, Packet *p);
void proto_v14_frame_header(const Packet *p, ProtoFrameHeader *hdr);
// Opcodes valid in both directions (v14 additions only).
bool proto_v14_is_bidirectional(uint8_t type);

// --- v15 hooks (protocol_v15.c) ---------------------------------------------

bool proto_visibility_is_known(uint32_t visibility);
// USER names: a local user name, or "name@peer" when is_remote.
bool proto_user_packet_name_is_valid(bool is_remote, StrSlice name);
uint8_t proto_user_flags(const Packet *p);  // ProtoUserFlags of a USER packet.
// CHANNEL's v15 tail (after the kind-specific head).
bool proto_v15_channel_tail_is_valid(const Packet *p);
void proto_v15_write_channel_tail(Writer *w, const Packet *p);
bool proto_v15_read_channel_tail(Reader *r, Packet *p);
bool proto_v15_owns(PacketType type);
bool proto_v15_is_encodable(const Packet *p);
void proto_v15_write_body(Writer *w, const Packet *p);
bool proto_v15_decode_to_server(Reader *r, Packet *p);
bool proto_v15_decode_to_client(Reader *r, Packet *p);
void proto_v15_frame_header(const Packet *p, ProtoFrameHeader *hdr);

// --- v17 hooks (protocol_v17.c) ---------------------------------------------

bool proto_v17_owns(PacketType type);
bool proto_v17_is_bidirectional(uint8_t type);
bool proto_v17_is_encodable(const Packet *p);
void proto_v17_write_body(Writer *w, const Packet *p);
bool proto_v17_decode_to_server(Reader *r, Packet *p);
bool proto_v17_decode_to_client(Reader *r, Packet *p);
void proto_v17_frame_header(const Packet *p, ProtoFrameHeader *hdr);

// --- v19 hooks (protocol_v19.c, Part 21) ------------------------------------

bool proto_v19_owns(PacketType type);
bool proto_v19_is_encodable(const Packet *p);
void proto_v19_write_body(Writer *w, const Packet *p);
bool proto_v19_decode_to_server(Reader *r, Packet *p);
bool proto_v19_decode_to_client(Reader *r, Packet *p);
void proto_v19_frame_header(const Packet *p, ProtoFrameHeader *hdr);
// Tails appended to older packets.
bool proto_role_is_known(uint32_t role);
bool proto_v19_channel_tail_is_valid(const Packet *p);
void proto_v19_write_channel_tail(Writer *w, const Packet *p);
bool proto_v19_read_channel_tail(Reader *r, Packet *p);
bool proto_v19_workspace_tail_is_valid(const Packet *p);
void proto_v19_write_workspace_tail(Writer *w, const Packet *p);
bool proto_v19_read_workspace_tail(Reader *r, Packet *p);
// AUTH method SSO: nonce and ID token.
bool proto_v19_sso_auth_is_valid(const Packet *p);
void proto_v19_write_sso_auth(Writer *w, const Packet *p);
bool proto_v19_read_sso_auth(Reader *r, Packet *p);

#endif
