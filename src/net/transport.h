#ifndef CLACK_NET_TRANSPORT_H
#define CLACK_NET_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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
// Authentication: after the encrypted handshake the transport sends AUTH with
// the user name and, when it has one, the session token. A token issued by
// the server (first login) is reported in NET_EVT_WELCOME and also kept by
// the transport for automatic reconnects.

#define NET_MAX_HOST_BYTES 255u

typedef enum {
    NET_CMD_CONNECT,         // Dial the hub; retries every few seconds until connected.
    NET_CMD_SEND_TEXT,       // Post a message to a channel.
    NET_CMD_CREATE_CHANNEL,
    NET_CMD_INVITE,
    NET_CMD_SYNC,            // Request channel messages after an id (backfill).
    NET_CMD_DISCONNECT,      // Drop the link and stop reconnecting.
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
        } sync;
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
            char *text;  // Owned, NUL-terminated, validated UTF-8.
            size_t text_len;
        } message;
        struct {
            uint64_t channel_id;
            uint64_t up_to_id;
            bool has_more;
        } sync_done;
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
void net_command_release(NetCommand *cmd);
void net_event_release(NetEvent *evt);

#endif
