#ifndef CLACK_NET_PROTOCOL_H
#define CLACK_NET_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Wire protocol v2: clients talk to a central hub (see docs/protocol_v2.md).
// Every function here is pure: no sockets, no allocation, no globals.
// All multi-byte integers are big-endian.

#define PROTO_VERSION              2u
#define PROTO_FRAME_HEADER_BYTES   4u
// Hard cap checked BEFORE any buffering of the payload (CLAUDE.md §1).
#define PROTO_MAX_FRAME_BYTES      65536u
#define PROTO_MAX_TEXT_BYTES       8192u
// User names and channel names share this cap.
#define PROTO_MAX_NAME_BYTES       32u
#define PROTO_KEY_BYTES            32u
#define PROTO_TOKEN_BYTES          32u
#define PROTO_HELLO_BYTES          (4u + 1u + PROTO_KEY_BYTES)
// Largest encoded packet is MESSAGE: type + 3 ids + sent_at + text_len + text.
#define PROTO_MAX_PACKET_BYTES     (1u + 8u * 4u + 2u + PROTO_MAX_TEXT_BYTES)

// Which side may send a packet. Decoders are told which direction they are
// reading, so a client cannot send server-only packets and vice versa.
typedef enum {
    PROTO_DIR_TO_SERVER,
    PROTO_DIR_TO_CLIENT,
} ProtoDirection;

typedef enum {
    // Client -> server
    PACKET_AUTH           = 0x01,  // First packet: claim a user name (+ token).
    PACKET_CREATE_CHANNEL = 0x02,
    PACKET_INVITE         = 0x03,  // Add a user (by name) to a channel.
    PACKET_SEND_TEXT      = 0x04,
    PACKET_SYNC           = 0x05,  // Ask for channel messages after an id.
    // Server -> client
    PACKET_WELCOME        = 0x41,  // Auth accepted (+ newly issued token).
    PACKET_USER           = 0x42,  // Directory entry and presence.
    PACKET_CHANNEL        = 0x43,  // You are a member of this channel.
    PACKET_MEMBER         = 0x44,  // A user is a member of a channel.
    PACKET_MESSAGE        = 0x45,  // One stored chat message.
    PACKET_SYNC_DONE      = 0x46,  // End of one SYNC page.
    PACKET_ERROR          = 0x47,  // A request was refused.
} PacketType;

// Refusal reasons carried by PACKET_ERROR. Values are part of the wire format
// and must never be renumbered.
typedef enum {
    PROTO_ERR_NAME_TAKEN     = 1,  // AUTH without a token for an existing name.
    PROTO_ERR_AUTH_FAILED    = 2,  // Wrong or unknown token.
    PROTO_ERR_FORBIDDEN      = 3,  // Not a member (or no such channel: same reply).
    PROTO_ERR_NO_SUCH_USER   = 4,  // INVITE target does not exist.
    PROTO_ERR_CHANNEL_EXISTS = 5,
    PROTO_ERR_RATE_LIMITED   = 6,
    PROTO_ERR_LIMIT_REACHED  = 7,  // Server capacity (users, channels...).
} ProtoError;

// Decoded packets hold slices that point INTO the decoded buffer; copy them
// before the buffer is reused. Ids are never 0 (0 means "none").
typedef struct {
    PacketType type;
    union {
        struct {
            StrSlice name;
            bool has_token;
            uint8_t token[PROTO_TOKEN_BYTES];
        } auth;
        struct {
            StrSlice name;
        } create_channel;
        struct {
            uint64_t channel_id;
            StrSlice user_name;
        } invite;
        struct {
            uint64_t channel_id;
            StrSlice text;
        } send_text;
        struct {
            uint64_t channel_id;
            uint64_t after_id;  // 0 = from the beginning.
        } sync;
        struct {
            uint64_t user_id;
            bool has_token;  // Only on first registration.
            uint8_t token[PROTO_TOKEN_BYTES];
        } welcome;
        struct {
            uint64_t user_id;
            bool is_online;
            StrSlice name;
        } user;
        struct {
            uint64_t channel_id;
            StrSlice name;
        } channel;
        struct {
            uint64_t channel_id;
            uint64_t user_id;
        } member;
        struct {
            uint64_t message_id;
            uint64_t channel_id;
            uint64_t author_id;
            int64_t sent_at_ms;  // Server clock.
            StrSlice text;
        } message;
        struct {
            uint64_t channel_id;
            uint64_t up_to_id;  // Last id in this page (or the request's after_id).
            bool has_more;
        } sync_done;
        struct {
            ProtoError code;
            uint64_t channel_id;  // Context; 0 when not channel-related.
        } error;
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
// Rejects packets that are not allowed in `direction`.
ErrCode proto_packet_decode(ByteSlice payload, ProtoDirection direction, Packet *out_packet);

// Validation shared by encoder, decoder, server and UI input.
// User names: 1-32 bytes of [A-Za-z0-9._-]. ASCII-only so two different
// users can never look identical (no Unicode confusables).
bool proto_user_name_is_valid(StrSlice name);
// Channel names: 1-32 bytes of [a-z0-9_-] (Slack style).
bool proto_channel_name_is_valid(StrSlice name);
bool proto_text_is_valid(StrSlice text);

// Wire error <-> ErrCode. Unknown wire values map to ERR_MALFORMED_PACKET.
ErrCode proto_error_to_err(ProtoError code);
ProtoError proto_error_from_err(ErrCode err);

#endif
