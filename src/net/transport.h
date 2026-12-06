#ifndef CLACK_NET_TRANSPORT_H
#define CLACK_NET_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "crypto/crypto.h"
#include "net/protocol.h"

// Background network thread for one direct peer-to-peer connection.
//
// Threading contract:
//   * transport_send / transport_poll_event never block: safe on the UI thread.
//   * All socket I/O happens on the transport's own thread.
//   * Text buffers inside commands/events are heap-owned. Ownership moves into
//     the transport on a successful transport_send, and to the caller on a
//     successful transport_poll_event. Release with net_*_release().

#define NET_MAX_HOST_BYTES 255u

typedef enum {
    NET_CMD_LISTEN,      // Accept one peer at a time on a TCP port.
    NET_CMD_CONNECT,     // Dial a peer; retries every few seconds until connected.
    NET_CMD_SEND_TEXT,   // Send one chat message (requires a secure link).
    NET_CMD_DISCONNECT,  // Drop the current peer and stop reconnecting.
} NetCommandType;

typedef struct {
    NetCommandType type;
    union {
        struct {
            uint16_t port;  // 0 = let the OS choose (reported in NET_EVT_LISTENING).
        } listen;
        struct {
            char host[NET_MAX_HOST_BYTES + 1];
            uint16_t port;
        } connect;
        struct {
            uint64_t msg_id;
            int64_t sent_at_ms;
            char *text;  // Owned, NUL-terminated.
            size_t text_len;
        } send_text;
    } data;
} NetCommand;

typedef enum {
    NET_EVT_LISTENING,      // Listener is bound and accepting.
    NET_EVT_SECURED,        // Handshake done; messages are encrypted from here on.
    NET_EVT_PEER_NAME,      // The peer announced its display name.
    NET_EVT_TEXT_RECEIVED,  // A chat message arrived.
    NET_EVT_SEND_FAILED,    // A NET_CMD_SEND_TEXT could not be delivered.
    NET_EVT_DISCONNECTED,   // The link went down (reason may be ERR_OK when requested).
    NET_EVT_ERROR,          // A command failed (e.g. port already in use).
} NetEventType;

typedef struct {
    NetEventType type;
    union {
        struct {
            uint16_t port;
        } listening;
        struct {
            char safety_code[CRYPTO_SAFETY_CODE_CHARS];
        } secured;
        struct {
            char name[PROTO_MAX_NAME_BYTES + 1];
        } peer_name;
        struct {
            uint64_t msg_id;
            int64_t sent_at_ms;
            char *text;  // Owned, NUL-terminated, validated UTF-8.
            size_t text_len;
        } text_received;
        struct {
            uint64_t msg_id;
            ErrCode reason;
        } send_failed;
        struct {
            ErrCode reason;
        } disconnected;
        struct {
            ErrCode code;
        } error;
    } data;
} NetEvent;

// Called from the network thread whenever new events are queued. Must be
// thread-safe and cheap (e.g. push an SDL user event). May be NULL.
typedef void (*NetWakeFn)(void *userdata);

typedef struct Transport Transport;

ErrCode transport_start(StrSlice local_name, NetWakeFn wake_fn, void *wake_userdata,
                        Transport **out_transport);
// Joins the thread, closes sockets and frees every pending command and event.
void transport_stop(Transport **transport);

// On ERR_OK the command (and any text it owns) now belongs to the transport
// and *cmd is zeroed. On failure the caller still owns it.
ErrCode transport_send(Transport *transport, NetCommand *cmd);
// Returns false when no event is pending.
bool transport_poll_event(Transport *transport, NetEvent *out_event);

// Builders / destructors for the owned payloads.
ErrCode net_command_make_send_text(uint64_t msg_id, int64_t sent_at_ms, StrSlice text,
                                   NetCommand *out_cmd);
void net_command_release(NetCommand *cmd);
void net_event_release(NetEvent *evt);

#endif
