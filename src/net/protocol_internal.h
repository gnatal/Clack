#ifndef CLACK_NET_PROTOCOL_INTERNAL_H
#define CLACK_NET_PROTOCOL_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "net/protocol.h"

typedef struct {
    ByteSlice data;
    size_t pos;
} Reader;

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
bool reader_bool(Reader *r, bool *out);
bool reader_id(Reader *r, uint64_t *out);
bool reader_name(Reader *r, StrSlice *out);
bool reader_short_text(Reader *r, size_t max_len, StrSlice *out);
bool reader_fixed_bytes(Reader *r, uint8_t *out, size_t count);
bool reader_time_ms(Reader *r, int64_t *out);

void writer_u8(Writer *w, uint8_t value);
void writer_u16(Writer *w, uint16_t value);
void writer_u32(Writer *w, uint32_t value);
void writer_u64(Writer *w, uint64_t value);
void writer_bytes(Writer *w, const void *data, size_t len);
void writer_name(Writer *w, StrSlice name);
void writer_short_text(Writer *w, StrSlice text);

void proto_write_profile_extras(Writer *w, const ProfileExtras *extras);
bool proto_read_profile_extras(Reader *r, ProfileExtras *out);
void proto_write_profile_field_labels(Writer *w, uint8_t count, const StrSlice *labels);
bool proto_read_profile_field_labels(Reader *r, uint8_t *out_count, StrSlice *out_labels);
bool proto_profile_field_labels_are_valid(uint8_t count, const StrSlice *labels);

bool proto_v14_owns(PacketType type);
bool proto_v14_is_encodable(const Packet *p);
void proto_v14_write_body(Writer *w, const Packet *p);
bool proto_v14_decode_to_server(Reader *r, Packet *p);
bool proto_v14_decode_to_client(Reader *r, Packet *p);
void proto_v14_frame_header(const Packet *p, ProtoFrameHeader *hdr);
bool proto_v14_is_bidirectional(uint8_t type);

bool proto_visibility_is_known(uint32_t visibility);
bool proto_user_packet_name_is_valid(bool is_remote, StrSlice name);
uint8_t proto_user_flags(const Packet *p);
bool proto_v15_channel_tail_is_valid(const Packet *p);
void proto_v15_write_channel_tail(Writer *w, const Packet *p);
bool proto_v15_read_channel_tail(Reader *r, Packet *p);
bool proto_v15_owns(PacketType type);
bool proto_v15_is_encodable(const Packet *p);
void proto_v15_write_body(Writer *w, const Packet *p);
bool proto_v15_decode_to_server(Reader *r, Packet *p);
bool proto_v15_decode_to_client(Reader *r, Packet *p);
void proto_v15_frame_header(const Packet *p, ProtoFrameHeader *hdr);

bool proto_v17_owns(PacketType type);
bool proto_v17_is_bidirectional(uint8_t type);
bool proto_v17_is_encodable(const Packet *p);
void proto_v17_write_body(Writer *w, const Packet *p);
bool proto_v17_decode_to_server(Reader *r, Packet *p);
bool proto_v17_decode_to_client(Reader *r, Packet *p);
void proto_v17_frame_header(const Packet *p, ProtoFrameHeader *hdr);

bool proto_v19_owns(PacketType type);
bool proto_v19_is_encodable(const Packet *p);
void proto_v19_write_body(Writer *w, const Packet *p);
bool proto_v19_decode_to_server(Reader *r, Packet *p);
bool proto_v19_decode_to_client(Reader *r, Packet *p);
void proto_v19_frame_header(const Packet *p, ProtoFrameHeader *hdr);
bool proto_role_is_known(uint32_t role);
bool proto_v20_owns(PacketType type);
bool proto_v20_is_encodable(const Packet *p);
void proto_v20_write_body(Writer *w, const Packet *p);
bool proto_v20_decode_to_server(Reader *r, Packet *p);
bool proto_v20_decode_to_client(Reader *r, Packet *p);
void proto_v20_frame_header(const Packet *p, ProtoFrameHeader *hdr);
bool proto_v19_channel_tail_is_valid(const Packet *p);
void proto_v19_write_channel_tail(Writer *w, const Packet *p);
bool proto_v19_read_channel_tail(Reader *r, Packet *p);
bool proto_v19_workspace_tail_is_valid(const Packet *p);
void proto_v19_write_workspace_tail(Writer *w, const Packet *p);
bool proto_v19_read_workspace_tail(Reader *r, Packet *p);
bool proto_v19_sso_auth_is_valid(const Packet *p);
void proto_v19_write_sso_auth(Writer *w, const Packet *p);
bool proto_v19_read_sso_auth(Reader *r, Packet *p);

#endif
