#ifndef CLACK_NET_TRANSPORT_H
#define CLACK_NET_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/str.h"
#include "crypto/crypto.h"
#include "net/protocol.h"

// Background network thread for the client's connection to the hub.
//
// Threading contract:
//   * transport_send / transport_poll_event never block: safe on the UI thread.
//   * All socket I/O happens on the transport's own thread.
//   * Text buffers inside commands/events are heap-owned. Ownership moves into
//     the transport on a successful transport_send, and to the caller on a
//     successful transport_poll_event. Release with net_*_release().
//
// Attachments (Part 3): blob bytes travel over a SECOND connection to the hub
// (the "data link", AUTH purpose = data), opened on demand by the same
// thread. Chat traffic never queues behind a large upload or download. An
// upload is posted to its channel (SEND_ATTACHMENT on the chat link) once the
// hub has verified the blob's digest.
//
// Authentication: after the encrypted handshake the transport sends AUTH with
// the user name and, when it has one, the session token. A token issued by
// the server (first login) is reported in NET_EVT_WELCOME and also kept by
// the transport for automatic reconnects.

#define NET_MAX_HOST_BYTES 255u
// Transfers the transport holds at once (queued + active). Further requests
// are refused with ERR_BUSY and can be retried later.
#define NET_MAX_UPLOADS    4u
#define NET_MAX_DOWNLOADS  32u

typedef enum {
    NET_CMD_CONNECT,         // Dial the hub; retries every few seconds until connected.
    NET_CMD_SEND_TEXT,       // Post a message to a channel.
    NET_CMD_CREATE_CHANNEL,
    NET_CMD_INVITE,
    NET_CMD_SYNC,            // Request channel messages after an id (backfill).
    NET_CMD_DISCONNECT,      // Drop the link and stop reconnecting.
    NET_CMD_UPLOAD,          // Upload a blob, then post it to a channel.
    NET_CMD_FETCH_BLOB,      // Download a blob (verified later by the media worker).
    NET_CMD_REACT,           // Add or remove our reaction on a message.
} NetCommandType;

typedef struct {
    NetCommandType type;
    union {
        struct {
            char host[NET_MAX_HOST_BYTES + 1];
            uint16_t port;
        } connect;
        struct {
            uint64_t channel_id;
            char *text;  // Owned, NUL-terminated.
            size_t text_len;
        } send_text;
        struct {
            char name[PROTO_MAX_NAME_BYTES + 1];
        } create_channel;
        struct {
            uint64_t channel_id;
            char user_name[PROTO_MAX_NAME_BYTES + 1];
        } invite;
        struct {
            uint64_t channel_id;
            uint64_t after_id;
            uint64_t after_reaction_seq;
        } sync;
        struct {
            uint64_t channel_id;  // 0 for an emote upload.
            // Non-empty: register the blob as this custom emote (EMOTE_ADD)
            // instead of posting it to a channel.
            char emote_name[PROTO_MAX_NAME_BYTES + 1];
            Attachment attachment;
            uint8_t *bytes;  // Owned (bigbuf); attachment.size bytes whose SHA-256 is attachment.sha256.
        } upload;
        struct {
            uint8_t sha256[ATTACH_SHA256_BYTES];
            uint64_t size;  // Expected size (from the message); a mismatch fails the fetch.
        } fetch_blob;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            char name[PROTO_MAX_NAME_BYTES + 1];  // Shortcode or emote name.
            bool is_add;
        } react;
    } data;
} NetCommand;

typedef enum {
    NET_EVT_SECURED,         // Handshake done; AUTH has been sent.
    NET_EVT_WELCOME,         // Authenticated as user_id.
    NET_EVT_USER,            // Directory entry / presence change.
    NET_EVT_CHANNEL,         // We are a member of this channel.
    NET_EVT_MEMBER,          // A user is a member of a channel.
    NET_EVT_MESSAGE,         // A stored chat message (live or backfill).
    NET_EVT_SYNC_DONE,       // One backfill page finished.
    NET_EVT_SERVER_ERROR,    // The hub refused a request.
    NET_EVT_SEND_FAILED,     // A command could not be sent (not connected).
    NET_EVT_DISCONNECTED,    // The link went down (reason may be ERR_OK when requested).
    NET_EVT_TRANSFER_PROGRESS,  // Bytes moved so far (throttled to ~10 per second).
    NET_EVT_UPLOAD_DONE,     // Uploaded, verified by the hub and posted.
    NET_EVT_UPLOAD_FAILED,
    NET_EVT_BLOB_FETCHED,    // Downloaded bytes (NOT yet verified against the digest).
    NET_EVT_BLOB_FAILED,
    NET_EVT_EMOTE,           // A custom emote exists on the hub.
    NET_EVT_REACTION,        // Someone added or removed a reaction.
} NetEventType;

typedef struct {
    NetEventType type;
    union {
        struct {
            char safety_code[CRYPTO_SAFETY_CODE_CHARS];
        } secured;
        struct {
            uint64_t user_id;
            bool has_new_token;
            // SECRET: persist, then wipe with net_event_release.
            uint8_t token[PROTO_TOKEN_BYTES];
        } welcome;
        struct {
            uint64_t user_id;
            bool is_online;
            char name[PROTO_MAX_NAME_BYTES + 1];
        } user;
        struct {
            uint64_t channel_id;
            char name[PROTO_MAX_NAME_BYTES + 1];
        } channel;
        struct {
            uint64_t channel_id;
            uint64_t user_id;
        } member;
        struct {
            uint64_t message_id;
            uint64_t channel_id;
            uint64_t author_id;
            int64_t sent_at_ms;
            char *text;  // Owned, NUL-terminated, validated UTF-8 (may be empty).
            size_t text_len;
            bool has_attachment;
            Attachment attachment;  // Validated (attachment_is_valid).
        } message;
        struct {
            uint64_t channel_id;
            uint64_t up_to_id;
            uint64_t up_to_reaction_seq;
            bool has_more;
        } sync_done;
        struct {
            uint64_t emote_id;
            uint64_t creator_id;
            char name[PROTO_MAX_NAME_BYTES + 1];  // Validated (emote_name_is_valid).
            uint8_t sha256[ATTACH_SHA256_BYTES];
            uint64_t size;
        } emote;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            uint64_t user_id;
            uint64_t seq;
            char name[PROTO_MAX_NAME_BYTES + 1];  // Validated (emoji_name_is_valid).
            bool is_active;
        } reaction;
        struct {
            ErrCode code;
            uint64_t channel_id;
        } server_error;
        struct {
            NetCommandType command;
            ErrCode reason;
        } send_failed;
        struct {
            ErrCode reason;
            bool will_retry;
        } disconnected;
        struct {
            bool is_upload;
            uint8_t sha256[ATTACH_SHA256_BYTES];
            uint64_t done;
            uint64_t total;
        } progress;
        struct {
            uint8_t sha256[ATTACH_SHA256_BYTES];
            ErrCode reason;  // ERR_OK for UPLOAD_DONE.
        } transfer;  // UPLOAD_DONE, UPLOAD_FAILED, BLOB_FAILED.
        struct {
            uint8_t sha256[ATTACH_SHA256_BYTES];
            uint8_t *bytes;  // Owned (bigbuf), `size` bytes.
            uint64_t size;
        } blob;  // BLOB_FETCHED.
    } data;
} NetEvent;

// Called from the network thread whenever new events are queued. Must be
// thread-safe and cheap (e.g. push an SDL user event). May be NULL.
typedef void (*NetWakeFn)(void *userdata);

typedef struct Transport Transport;

// token may be NULL (first login: the server will issue one).
ErrCode transport_start(StrSlice user_name, const uint8_t token[PROTO_TOKEN_BYTES],
                        NetWakeFn wake_fn, void *wake_userdata, Transport **out_transport);
// Joins the thread, closes sockets and frees every pending command and event.
void transport_stop(Transport **transport);

// On ERR_OK the command (and any text it owns) now belongs to the transport
// and *cmd is zeroed. On failure the caller still owns it.
ErrCode transport_send(Transport *transport, NetCommand *cmd);
// Returns false when no event is pending.
bool transport_poll_event(Transport *transport, NetEvent *out_event);

// Builders / destructors for the owned payloads.
ErrCode net_command_make_send_text(uint64_t channel_id, StrSlice text, NetCommand *out_cmd);
// Takes ownership of *bytes (from bigbuf_alloc) on success (and sets it to NULL).
ErrCode net_command_make_upload(uint64_t channel_id, const Attachment *attachment, uint8_t **bytes,
                                NetCommand *out_cmd);
// Upload, then register as custom emote `name` (emote_name_is_valid, at most
// EMOTE_MAX_BYTES). Same ownership rule for *bytes.
ErrCode net_command_make_emote_upload(StrSlice name, const Attachment *attachment, uint8_t **bytes,
                                      NetCommand *out_cmd);
void net_command_release(NetCommand *cmd);
void net_event_release(NetEvent *evt);

#endif
