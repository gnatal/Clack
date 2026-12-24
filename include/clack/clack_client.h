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
#define CLACK_NAME_BYTES          64u

enum {
    CLACK_OK              = 0,
    CLACK_E_INVALID_ARG   = -1,
    CLACK_E_NO_MEMORY     = -2,
    CLACK_E_NOT_CONNECTED = -3,
    CLACK_E_TOO_LARGE     = -4,
    CLACK_E_INVALID_UTF8  = -5,
    CLACK_E_BUSY          = -6,
    CLACK_E_INTERNAL      = -7,
};

typedef enum {
    CLACK_EVENT_NONE = 0,
    CLACK_EVENT_SECURED,
    CLACK_EVENT_SIGNED_IN,
    CLACK_EVENT_DISCONNECTED,
    CLACK_EVENT_CHANNEL,
    CLACK_EVENT_USER,
    CLACK_EVENT_MESSAGE,
    CLACK_EVENT_SYNC_DONE,
    CLACK_EVENT_ERROR,
    CLACK_EVENT_INTERACTION,
    CLACK_EVENT_EPHEMERAL,
} ClackEventType;

typedef struct {
    uint32_t type;
    int32_t error;
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t user_id;
    int64_t sent_at_ms;
    uint8_t is_dm;
    uint8_t is_online;
    uint8_t will_retry;
    uint8_t is_new_identity;
    uint8_t has_more;
    char name[CLACK_NAME_BYTES];
    uint8_t identity[CLACK_IDENTITY_BYTES];
    const char *text;
    uint32_t text_len;
} ClackEvent;

typedef struct {
    uint32_t struct_size;
    const char *host;
    uint16_t port;
    uint8_t use_tls;
    uint8_t create_account;
    const char *user_name;
    const char *password;
    const uint8_t *session_token;
    const uint8_t *pinned_identity;
} ClackConnectOptions;

typedef enum {
    CLACK_INTERACTION_COMMAND = 1,
    CLACK_INTERACTION_ACTION  = 2,
} ClackInteractionKind;

typedef struct {
    uint32_t struct_size;
    uint32_t kind;
    uint64_t interaction_id;
    uint64_t user_id;
    uint64_t channel_id;
    uint64_t message_id;
    int64_t issued_at_ms;
    char name[CLACK_NAME_BYTES];
    char user_name[CLACK_NAME_BYTES];
    const char *value;
    uint32_t value_len;
} ClackInteraction;

#define CLACK_HISTORY_NONE INT64_MAX

typedef struct ClackClient ClackClient;

CLACK_API uint32_t clack_abi_version(void);
CLACK_API const char *clack_error_string(int32_t code);

CLACK_API int32_t clack_client_create(ClackClient **out_client);
CLACK_API void clack_client_destroy(ClackClient *client);

CLACK_API int32_t clack_client_connect(ClackClient *client, const ClackConnectOptions *options);
CLACK_API int32_t clack_client_send_text(ClackClient *client, uint64_t channel_id, const char *utf8, size_t len);
CLACK_API int32_t clack_client_request_history(ClackClient *client, uint64_t channel_id, uint64_t after_message_id);

CLACK_API int32_t clack_client_poll(ClackClient *client, ClackEvent *out_event);
CLACK_API void clack_client_wait(ClackClient *client, int32_t timeout_ms);
CLACK_API int32_t clack_client_session_token(ClackClient *client, uint8_t out[CLACK_SESSION_TOKEN_BYTES]);

CLACK_API int32_t clack_client_connect_bot(ClackClient *client, const ClackConnectOptions *options,
                                           const char *bot_token);
CLACK_API int32_t clack_client_register_command(ClackClient *client, const char *name, const char *usage,
                                                const char *description);
CLACK_API int32_t clack_client_remove_command(ClackClient *client, const char *name);
CLACK_API int32_t clack_client_interaction(ClackClient *client, ClackInteraction *out);
CLACK_API int32_t clack_client_respond(ClackClient *client, uint64_t interaction_id, int32_t is_public,
                                       const char *utf8, const char *card_json);
CLACK_API int32_t clack_client_send_card(ClackClient *client, uint64_t channel_id, const char *fallback,
                                         const char *card_json);

#ifdef __cplusplus
}
#endif

#endif
