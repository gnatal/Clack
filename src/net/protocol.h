#ifndef CLACK_NET_PROTOCOL_H
#define CLACK_NET_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/profile.h"
#include "core/str.h"

// Wire protocol v7: extends v6 with real-time voice & video call signaling
// (see documentation/protocol_v7.md and documentation/realtime_media.md).
// v3 added file attachments, v4 reactions and custom emotes, v5 accounts and
// profiles, v6 direct messages, v7 call signaling (X25519 media keys, UDP
// endpoint exchange, relay tokens for IP-private TURN-style relaying).
// Every function here is pure: no sockets, no allocation, no globals.
// All multi-byte integers are big-endian.

#define PROTO_VERSION              7u
#define PROTO_RELAY_TOKEN_BYTES    16u
#define PROTO_FRAME_HEADER_BYTES   4u
// Hard cap checked BEFORE any buffering of the payload (CLAUDE.md §1).
#define PROTO_MAX_FRAME_BYTES      65536u
#define PROTO_MAX_TEXT_BYTES       8192u
// User names and channel names share this cap.
#define PROTO_MAX_NAME_BYTES       32u
#define PROTO_KEY_BYTES            32u
// A signed session token (see crypto/auth.h; the layout is opaque here).
#define PROTO_TOKEN_BYTES          73u
// The random token pre-v5 hubs issued: only used to claim such an account.
#define PROTO_LEGACY_TOKEN_BYTES   32u
#define PROTO_IDENTITY_BYTES       32u
#define PROTO_SIGNATURE_BYTES      64u
// Client hello: magic + version + key-exchange key.
#define PROTO_HELLO_BYTES          (4u + 1u + PROTO_KEY_BYTES)
// Hub hello: the same, then its identity key and a signature over the
// key-exchange key, proving the hub holds the identity's secret key.
#define PROTO_HUB_HELLO_BYTES      (PROTO_HELLO_BYTES + PROTO_IDENTITY_BYTES + PROTO_SIGNATURE_BYTES)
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
    PACKET_AUTH            = 0x01,  // First packet: token, password, or new account.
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
    PACKET_SET_PROFILE     = 0x0C,  // Replace your display name, status and bio.
    PACKET_SET_AVATAR      = 0x0D,  // Use an uploaded image as your avatar (or none).
    PACKET_SIGN_OUT        = 0x0E,  // Revoke this connection's session token.
    PACKET_OPEN_DM         = 0x0F,  // Open (or create) the direct messages with a user.
    PACKET_CALL_START      = 0x10,  // Start a voice/video call in a channel or DM (v7).
    PACKET_CALL_ACCEPT     = 0x11,  // Accept an incoming ringing call (v7).
    PACKET_CALL_HANGUP     = 0x12,  // End or decline a call (v7).
    PACKET_CALL_MEDIA_STATE = 0x13, // Report mute/video/speaking state to peer (v7).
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
    PACKET_PROFILE         = 0x4E,  // A user's profile (bootstrap and live).
    PACKET_CALL_RING       = 0x4F,  // Call created / incoming ring with relay info (v7).
    PACKET_CALL_ANSWERED   = 0x50,  // Callee accepted; carries peer key and UDP/relay info (v7).
    PACKET_CALL_ENDED      = 0x51,  // Call ended, declined, timed out or peer disconnected (v7).
    PACKET_CALL_STATE      = 0x52,  // Peer mute/video/speaking update (v7).
} PacketType;

// Why a call ended. Values are part of the wire format.
typedef enum {
    PROTO_CALL_END_NORMAL   = 0,  // User hung up.
    PROTO_CALL_END_DECLINED = 1,  // Callee declined the ring.
    PROTO_CALL_END_BUSY     = 2,  // Callee already on another call.
    PROTO_CALL_END_TIMEOUT  = 3,  // Unanswered ring timed out.
    PROTO_CALL_END_DROPPED  = 4,  // Peer disconnected from hub.
} ProtoCallEndReason;

// What a CHANNEL packet describes. Values are part of the wire format.
typedef enum {
    PROTO_CHANNEL_NAMED = 0,  // A #channel: has a name, members are invited.
    PROTO_CHANNEL_DM    = 1,  // Direct messages: no name, exactly the two users it names.
} ProtoChannelKind;

// What an authenticated connection is for. A user's chat connection carries
// everything except blob bytes; a data connection carries ONLY blob packets,
// so a large transfer never delays chat messages (separate TCP stream).
typedef enum {
    PROTO_AUTH_CHAT = 0,
    PROTO_AUTH_DATA = 1,  // Requires a session token (PROTO_AUTH_TOKEN).
} ProtoAuthPurpose;

// How an AUTH proves who it is.
typedef enum {
    PROTO_AUTH_TOKEN    = 0,  // A session token from an earlier WELCOME.
    PROTO_AUTH_LOGIN    = 1,  // The account's password.
    // Create an account with this password. With a legacy token it instead
    // sets the first password of a pre-v5 account the token belongs to.
    PROTO_AUTH_REGISTER = 2,
    // Choose a new password with a one-time reset code from the hub's
    // operator (v6). Revokes every other session of the account.
    PROTO_AUTH_RESET    = 3,
} ProtoAuthMethod;

// Refusal reasons carried by PACKET_ERROR. Values are part of the wire format
// and must never be renumbered.
typedef enum {
    PROTO_ERR_NAME_TAKEN     = 1,  // REGISTER for a name that exists.
    PROTO_ERR_AUTH_FAILED    = 2,  // Wrong password, or a bad/revoked token.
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
    PROTO_ERR_SESSION_EXPIRED = 14, // Authentic token past its expiry.
    PROTO_ERR_BAD_IMAGE      = 15, // Avatar source is no image we decode.
    PROTO_ERR_CALL_BUSY      = 16, // Caller or callee is already in a call.
    PROTO_ERR_NO_SUCH_CALL   = 17, // Call id unknown or already ended.
    PROTO_ERR_PEER_OFFLINE   = 18, // Target user is not currently online.
} ProtoError;

// Decoded packets hold slices that point INTO the decoded buffer; copy them
// before the buffer is reused. Ids are never 0 (0 means "none").
typedef struct {
    PacketType type;
    union {
        struct {
            StrSlice name;
            ProtoAuthPurpose purpose;  // DATA allows only PROTO_AUTH_TOKEN.
            ProtoAuthMethod method;
            uint8_t token[PROTO_TOKEN_BYTES];  // TOKEN only. SECRET.
            StrSlice password;                 // LOGIN/REGISTER/RESET (the new one). SECRET.
            bool has_legacy_token;             // REGISTER only.
            uint8_t legacy_token[PROTO_LEGACY_TOKEN_BYTES];
            char reset_code[RESET_CODE_CHARS]; // RESET only: canonical, not NUL-terminated. SECRET.
        } auth;
        struct {
            StrSlice display_name;  // profile_display_name_is_valid; may be empty.
            StrSlice status;
            StrSlice bio;
        } set_profile;
        struct {
            bool has_avatar;  // false: remove the avatar.
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t size;    // 1..AVATAR_MAX_SOURCE_BYTES
        } set_avatar;
        struct {
            uint64_t user_id;
            uint64_t revision;  // Per user, strictly increasing.
            StrSlice display_name;
            StrSlice status;
            StrSlice bio;
            AvatarPair avatar;
        } profile;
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
            bool has_token;  // After a LOGIN or REGISTER: the new session token.
            uint8_t token[PROTO_TOKEN_BYTES];
        } welcome;
        struct {
            uint64_t user_id;
            bool is_online;
            StrSlice name;
        } user;
        struct {
            uint64_t channel_id;
            ProtoChannelKind kind;
            StrSlice name;  // PROTO_CHANNEL_NAMED only.
            // PROTO_CHANNEL_DM only: the two users, lower id first. Equal
            // ids are a user's notes to self.
            uint64_t dm_user_ids[2];
        } channel;
        struct {
            uint64_t user_id;  // Who to talk to (may be yourself).
        } open_dm;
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
        // Part 6 (v7): call signaling.
        struct {
            uint64_t channel_id;
            bool want_video;
            bool relay_only;  // Privacy mode: hide IP; hub relays encrypted UDP.
            uint8_t media_pubkey[PROTO_KEY_BYTES];
            uint32_t local_ip_be;  // 0 when relay_only.
            uint16_t udp_port;     // 0 when relay_only.
        } call_start;
        struct {
            uint64_t call_id;
            bool want_video;
            bool relay_only;
            uint8_t media_pubkey[PROTO_KEY_BYTES];
            uint32_t local_ip_be;
            uint16_t udp_port;
        } call_accept;
        struct {
            uint64_t call_id;
            ProtoCallEndReason reason;
        } call_hangup;
        struct {
            uint64_t call_id;
            bool is_muted;
            bool has_video;
            bool is_speaking;
        } call_media_state;
        struct {
            uint64_t call_id;
            uint64_t channel_id;
            uint64_t caller_id;
            bool want_video;
            bool relay_only;
            uint8_t media_pubkey[PROTO_KEY_BYTES];
            uint32_t peer_ip_be;      // 0 when either side requires relay_only.
            uint16_t peer_udp_port;   // 0 when either side requires relay_only.
            uint16_t relay_udp_port;  // Hub UDP relay port.
            uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
        } call_ring;
        struct {
            uint64_t call_id;
            uint64_t callee_id;
            bool want_video;
            bool relay_only;
            uint8_t media_pubkey[PROTO_KEY_BYTES];
            uint32_t peer_ip_be;
            uint16_t peer_udp_port;
            uint16_t relay_udp_port;
            uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
        } call_answered;
        struct {
            uint64_t call_id;
            uint64_t by_user_id;  // 0 when ended by the hub (timeout/disconnect).
            ProtoCallEndReason reason;
        } call_ended;
        struct {
            uint64_t call_id;
            uint64_t user_id;
            bool is_muted;
            bool has_video;
            bool is_speaking;
        } call_state;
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

typedef struct {
    uint8_t key[PROTO_KEY_BYTES];
    bool has_identity;  // Hub hellos only; clients require it.
    uint8_t identity[PROTO_IDENTITY_BYTES];
    uint8_t signature[PROTO_SIGNATURE_BYTES];
} ProtoHello;

// Encodes PROTO_HELLO_BYTES, or PROTO_HUB_HELLO_BYTES with an identity.
ErrCode proto_hello_encode(const ProtoHello *hello, uint8_t *out, size_t out_cap, size_t *out_len);
// Accepts either length. Checking the signature is the caller's job (net/
// link.c, through crypto/auth.h): this layer only parses.
ErrCode proto_hello_decode(ByteSlice payload, ProtoHello *out_hello);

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
