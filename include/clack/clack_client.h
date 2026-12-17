/*
 * libclack_client: a small, stable C ABI over Clack's networking core, for
 * companions (Part 22): a mobile app through Swift / Kotlin (JNI) / Dart
 * FFI, scripts through Python ctypes, bots, or a WebSocket bridge.
 *
 * The library runs the same audited code as the desktop client: TLS 1.3,
 * the hub's pinned identity key, strict frame and UTF-8 validation. It
 * exposes plain-text channels and direct messages only; end-to-end
 * encrypted channels need the key store, which is not part of this ABI.
 *
 * Rules for callers:
 *   - Every function is safe to call from one thread at a time per client.
 *     clack_client_wait() may block; the others never do.
 *   - Strings are UTF-8. Text returned in a ClackEvent stays valid until the
 *     next clack_client_poll() or clack_client_destroy() on that client.
 *   - Secrets (password, session token) are copied and wiped; wipe yours.
 *   - Check clack_abi_version() == CLACK_ABI_VERSION at load time. Structs
 *     passed in start with struct_size so they can grow compatibly.
 *
 * This header is self-contained: it includes only <stddef.h>/<stdint.h>.
 */
#ifndef CLACK_CLIENT_H
#define CLACK_CLIENT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#  if defined(CLACK_CLIENT_BUILD)
#    define CLACK_API __declspec(dllexport)
#  else
#    define CLACK_API __declspec(dllimport)
#  endif
#else
#  define CLACK_API __attribute__((visibility("default")))
#endif

#define CLACK_ABI_VERSION         1u
#define CLACK_SESSION_TOKEN_BYTES 73u
#define CLACK_IDENTITY_BYTES      32u
#define CLACK_NAME_BYTES          64u   /* Including the NUL. */

/* Return codes: 0 success, negative errors (clack_error_string names them). */
enum {
    CLACK_OK              = 0,
    CLACK_E_INVALID_ARG   = -1,
    CLACK_E_NO_MEMORY     = -2,
    CLACK_E_NOT_CONNECTED = -3,
    CLACK_E_TOO_LARGE     = -4,
    CLACK_E_INVALID_UTF8  = -5,
    CLACK_E_BUSY          = -6,   /* Already connected / queue full. */
    CLACK_E_INTERNAL      = -7,
};

typedef enum {
    CLACK_EVENT_NONE = 0,
    CLACK_EVENT_SECURED,       /* Hub identity verified; identity[] / text (fingerprint). */
    CLACK_EVENT_SIGNED_IN,     /* user_id; clack_client_session_token() now works. */
    CLACK_EVENT_DISCONNECTED,  /* error; will_retry. */
    CLACK_EVENT_CHANNEL,       /* channel_id, name ("" for a DM), is_dm. */
    CLACK_EVENT_USER,          /* user_id, name, is_online. */
    CLACK_EVENT_MESSAGE,       /* message_id, channel_id, user_id, sent_at_ms, text. */
    CLACK_EVENT_SYNC_DONE,     /* channel_id; message_id = last one sent; has_more. */
    CLACK_EVENT_ERROR,         /* error (hub refused a request), channel_id if any. */
} ClackEventType;

typedef struct {
    uint32_t type;           /* ClackEventType */
    int32_t error;           /* CLACK_E_* or a hub reason code, 0 when none. */
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t user_id;
    int64_t sent_at_ms;
    uint8_t is_dm;
    uint8_t is_online;
    uint8_t will_retry;
    uint8_t is_new_identity; /* SECURED: first contact, pin identity[] for next time. */
    uint8_t has_more;        /* SYNC_DONE: another page follows message_id. */
    char name[CLACK_NAME_BYTES];
    uint8_t identity[CLACK_IDENTITY_BYTES];
    const char *text;        /* NUL-terminated; valid until the next poll. Never NULL. */
    uint32_t text_len;
} ClackEvent;

typedef struct {
    uint32_t struct_size;           /* sizeof(ClackConnectOptions) */
    const char *host;               /* DNS name or IP literal. */
    uint16_t port;
    uint8_t use_tls;                /* 1: TLS 1.3 against the system roots. */
    uint8_t create_account;         /* 1: register user_name with password. */
    const char *user_name;
    const char *password;           /* Or NULL with session_token. */
    const uint8_t *session_token;   /* CLACK_SESSION_TOKEN_BYTES, or NULL. */
    const uint8_t *pinned_identity; /* CLACK_IDENTITY_BYTES from an earlier SECURED, or NULL. */
} ClackConnectOptions;

typedef struct ClackClient ClackClient;

CLACK_API uint32_t clack_abi_version(void);
CLACK_API const char *clack_error_string(int32_t code);

CLACK_API int32_t clack_client_create(ClackClient **out_client);
/* Stops the network thread, wipes secrets, frees everything. NULL is fine. */
CLACK_API void clack_client_destroy(ClackClient *client);

CLACK_API int32_t clack_client_connect(ClackClient *client, const ClackConnectOptions *options);
CLACK_API int32_t clack_client_send_text(ClackClient *client, uint64_t channel_id, const char *utf8, size_t len);
/* Every channel is synced from the start when it is announced (like a new
 * desktop client), which also subscribes it to live messages. With
 * has_more, ask for the next page after the SYNC_DONE's message_id. */
CLACK_API int32_t clack_client_request_history(ClackClient *client, uint64_t channel_id, uint64_t after_message_id);

/* 1 with *out_event filled, 0 when nothing is pending. */
CLACK_API int32_t clack_client_poll(ClackClient *client, ClackEvent *out_event);
/* Blocks until an event may be pending or timeout_ms passes (-1: forever). */
CLACK_API void clack_client_wait(ClackClient *client, int32_t timeout_ms);
/* After SIGNED_IN with a fresh session: copies it out once (store it in the
 * OS keychain, never a plain file). CLACK_E_NOT_CONNECTED when none. */
CLACK_API int32_t clack_client_session_token(ClackClient *client, uint8_t out[CLACK_SESSION_TOKEN_BYTES]);

#ifdef __cplusplus
}
#endif

#endif
