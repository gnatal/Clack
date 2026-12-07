#ifndef CLACK_NET_PROTOCOL_H
#define CLACK_NET_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/str.h"

// Wire protocol v4: clients talk to a central hub (see documentation/protocol_v4.md).
// v3 added file attachments: blobs move over a separate "data" connection in
// chunks, and chat messages carry the attachment's metadata. v4 adds message
// reactions and custom emotes (images registered under a :name:).
// Every function here is pure: no sockets, no allocation, no globals.
// All multi-byte integers are big-endian.

#define PROTO_VERSION              4u
#define PROTO_FRAME_HEADER_BYTES   4u
// Hard cap checked BEFORE any buffering of the payload (CLAUDE.md §1).
#define PROTO_MAX_FRAME_BYTES      65536u
#define PROTO_MAX_TEXT_BYTES       8192u
// User names and channel names share this cap.
#define PROTO_MAX_NAME_BYTES       32u
#define PROTO_KEY_BYTES            32u
#define PROTO_TOKEN_BYTES          32u
#define PROTO_HELLO_BYTES          (4u + 1u + PROTO_KEY_BYTES)
#define PROTO_SHA256_BYTES         ATTACH_SHA256_BYTES
// Payload bytes per BLOB_CHUNK / BLOB_DATA packet. Small enough that one
// encrypted packet stays far below the frame cap.
#define PROTO_BLOB_CHUNK_BYTES     32768u
// Attachment on the wire: sha + size + kind + width + height + duration + name.
#define PROTO_ATTACHMENT_MAX_BYTES (PROTO_SHA256_BYTES + 8u + 1u + 2u + 2u + 4u + 1u + ATTACH_MAX_NAME_BYTES)
// MESSAGE: type + 3 ids + sent_at + text_len + text + has_attachment + attachment.
#define PROTO_MAX_MESSAGE_BYTES \
    (1u + 8u * 4u + 2u + PROTO_MAX_TEXT_BYTES + 1u + PROTO_ATTACHMENT_MAX_BYTES)
// BLOB_DATA: type + sha + total + offset + len + data. The largest packet.
#define PROTO_MAX_BLOB_DATA_BYTES  (1u + PROTO_SHA256_BYTES + 8u + 8u + 2u + PROTO_BLOB_CHUNK_BYTES)
#define PROTO_MAX_PACKET_BYTES     PROTO_MAX_BLOB_DATA_BYTES

// Which side may send a packet. Decoders are told which direction they are
// reading, so a client cannot send server-only packets and vice versa.
typedef enum {
    PROTO_DIR_TO_SERVER,
    PROTO_DIR_TO_CLIENT,
} ProtoDirection;

typedef enum {
    // Client -> server
    PACKET_AUTH            = 0x01,  // First packet: claim a user name (+ token).
    PACKET_CREATE_CHANNEL  = 0x02,
    PACKET_INVITE          = 0x03,  // Add a user (by name) to a channel.
    PACKET_SEND_TEXT       = 0x04,
    PACKET_SYNC            = 0x05,  // Ask for channel messages after an id.
    PACKET_SEND_ATTACHMENT = 0x06,  // Post a blob you uploaded (chat connection).
    PACKET_BLOB_PUT        = 0x07,  // Start an upload (data connection).
    PACKET_BLOB_CHUNK      = 0x08,  // Next piece of the upload (data connection).
    PACKET_BLOB_GET        = 0x09,  // Download a blob (data connection).
    PACKET_REACT           = 0x0A,  // Add or remove your reaction to a message.
    PACKET_EMOTE_ADD       = 0x0B,  // Register an uploaded image as a :name: emote.
    // Server -> client
    PACKET_WELCOME         = 0x41,  // Auth accepted (+ newly issued token).
    PACKET_USER            = 0x42,  // Directory entry and presence.
    PACKET_CHANNEL         = 0x43,  // You are a member of this channel.
    PACKET_MEMBER          = 0x44,  // A user is a member of a channel.
    PACKET_MESSAGE         = 0x45,  // One stored chat message.
    PACKET_SYNC_DONE       = 0x46,  // End of one SYNC page.
    PACKET_ERROR           = 0x47,  // A request was refused.
    PACKET_BLOB_PUT_READY  = 0x48,  // Upload accepted; says whether bytes are needed.
    PACKET_BLOB_PUT_DONE   = 0x49,  // Upload stored and its digest verified.
    PACKET_BLOB_DATA       = 0x4A,  // One piece of a download.
    PACKET_BLOB_ERROR      = 0x4B,  // An upload or download was refused.
    PACKET_EMOTE           = 0x4C,  // A custom emote exists (bootstrap and live).
    PACKET_REACTION        = 0x4D,  // A reaction was added or removed.
} PacketType;

// What an authenticated connection is for. A user's chat connection carries
// everything except blob bytes; a data connection carries ONLY blob packets,
// so a large transfer never delays chat messages (separate TCP stream).
typedef enum {
    PROTO_AUTH_CHAT = 0,
    PROTO_AUTH_DATA = 1,  // Requires an existing account's token.
} ProtoAuthPurpose;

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
    PROTO_ERR_BLOB_INVALID   = 8,  // Digest/size mismatch or out-of-order chunk.
    PROTO_ERR_TOO_LARGE      = 9,  // Blob over ATTACH_MAX_BYTES.
    PROTO_ERR_BUSY           = 10, // One upload and one download per connection.
    PROTO_ERR_NO_SUCH_BLOB   = 11, // Unknown, or not visible to you (same reply).
    PROTO_ERR_UNKNOWN_EMOJI  = 12, // Reaction name is no standard emoji or emote.
    PROTO_ERR_EMOTE_EXISTS   = 13, // Emote name already registered.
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
            ProtoAuthPurpose purpose;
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
            // Reaction changes already seen in this channel (0 = none).
            uint64_t after_reaction_seq;
        } sync;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            StrSlice name;  // emoji_name_is_valid: a shortcode or emote name.
            bool is_add;    // false = remove.
        } react;
        struct {
            StrSlice name;  // emote_name_is_valid.
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t size;  // 1..EMOTE_MAX_BYTES
        } emote_add;
        struct {
            uint64_t emote_id;
            uint64_t creator_id;
            StrSlice name;
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t size;
        } emote;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            uint64_t user_id;
            uint64_t seq;   // Per-hub, strictly increasing: dedupe and sync watermark.
            StrSlice name;
            bool is_active; // false: the user removed it.
        } reaction;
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
            uint64_t channel_id;
            StrSlice text;  // Caption; may be empty.
            Attachment attachment;
        } send_attachment;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t size;
        } blob_put;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t offset;
            ByteSlice data;  // 1..PROTO_BLOB_CHUNK_BYTES
        } blob_chunk;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
        } blob_get;
        struct {
            uint64_t message_id;
            uint64_t channel_id;
            uint64_t author_id;
            int64_t sent_at_ms;  // Server clock.
            StrSlice text;       // May be empty only when has_attachment.
            bool has_attachment;
            Attachment attachment;
        } message;
        struct {
            uint64_t channel_id;
            uint64_t up_to_id;  // Last id in this page (or the request's after_id).
            uint64_t up_to_reaction_seq;  // Reactions sent up to here.
            bool has_more;
        } sync_done;
        struct {
            ProtoError code;
            uint64_t channel_id;  // Context; 0 when not channel-related.
        } error;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            bool need_data;  // false: the hub already holds it for you.
        } blob_put_ready;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
        } blob_put_done;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t total;   // Whole blob size (1..ATTACH_MAX_BYTES).
            uint64_t offset;  // offset + data.len <= total.
            ByteSlice data;
        } blob_data;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            ProtoError code;
        } blob_error;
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
// Like proto_text_is_valid, but the empty string is allowed (captions).
bool proto_caption_is_valid(StrSlice text);

// Exact encoded size of a MESSAGE packet (for send budgets).
size_t proto_message_packet_bytes(size_t text_len, const Attachment *attachment_or_null);

// Wire error <-> ErrCode. Unknown wire values map to ERR_MALFORMED_PACKET.
ErrCode proto_error_to_err(ProtoError code);
ProtoError proto_error_from_err(ErrCode err);

#endif
