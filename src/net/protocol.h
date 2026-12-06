#ifndef CLACK_NET_PROTOCOL_H
#define CLACK_NET_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Wire protocol v1 (see docs/protocol_v1.md for the byte layout).
// Every function here is pure: no sockets, no allocation, no globals.
// All multi-byte integers are big-endian.

#define PROTO_VERSION              1u
#define PROTO_FRAME_HEADER_BYTES   4u
// Hard cap checked BEFORE any buffering of the payload (CLAUDE.md §1).
#define PROTO_MAX_FRAME_BYTES      65536u
#define PROTO_MAX_TEXT_BYTES       8192u
#define PROTO_MAX_NAME_BYTES       32u
#define PROTO_KEY_BYTES            32u
#define PROTO_HELLO_BYTES          (4u + 1u + PROTO_KEY_BYTES)
// Largest encoded packet: type + msg_id + sent_at + text_len + text.
#define PROTO_MAX_PACKET_BYTES     (1u + 8u + 8u + 2u + PROTO_MAX_TEXT_BYTES)

typedef enum {
    PACKET_IDENT = 1,  // Announces the sender's display name.
    PACKET_TEXT  = 2,  // One chat message.
} PacketType;

// Decoded packets hold slices that point INTO the decoded buffer; copy them
// before the buffer is reused.
typedef struct {
    PacketType type;
    union {
        struct {
            StrSlice name;
        } ident;
        struct {
            uint64_t msg_id;
            int64_t sent_at_ms;
            StrSlice text;
        } text;
    } data;
} Packet;

// Frame layer -------------------------------------------------------------

// Inspects buffered bytes for one complete frame.
//   * ERR_OK with *out_consumed == 0  -> need more bytes.
//   * ERR_OK with *out_consumed  > 0  -> *out_payload is the frame body.
//   * ERR_FRAME_TOO_LARGE / ERR_FRAME_EMPTY -> peer is misbehaving; drop it.
ErrCode proto_frame_parse(ByteSlice buffer, ByteSlice *out_payload, size_t *out_consumed);
ErrCode proto_frame_write_header(size_t payload_len, uint8_t out_header[PROTO_FRAME_HEADER_BYTES]);

// Handshake ---------------------------------------------------------------

ErrCode proto_hello_encode(const uint8_t key[PROTO_KEY_BYTES], uint8_t *out, size_t out_cap,
                           size_t *out_len);
ErrCode proto_hello_decode(ByteSlice payload, uint8_t out_key[PROTO_KEY_BYTES]);

// Packets (sent encrypted after the handshake) ----------------------------

ErrCode proto_packet_encode(const Packet *packet, uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode proto_packet_decode(ByteSlice payload, Packet *out_packet);

// Validation shared by encoder, decoder and UI input.
bool proto_name_is_valid(StrSlice name);
bool proto_text_is_valid(StrSlice text);

#endif
