#ifndef CLACK_UI_APP_H
#define CLACK_UI_APP_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#include "core/arena.h"
#include "core/err.h"
#include "net/transport.h"
#include "ui/input_edit.h"

// AppState is owned by the main thread. Other threads never touch it: the
// network and storage threads only exchange messages through queues, which
// app_drain_net_events() folds into this state once per frame.
//
// app.c is the wiring layer (CLAUDE.md §2) and is the only UI file allowed to
// talk to the transport and the store. Components only read AppState.

#define APP_MAX_VIEW_MESSAGES 1000u
#define APP_HISTORY_LOAD      500u
// Largest local notice (see app_notice); always smaller than a chat message.
#define APP_MAX_NOTICE_BYTES  256u
// Exact worst case for one full view: every message at the protocol maximum
// (body + author, each NUL-terminated), the message array, and alignment
// slack. Compaction runs at APP_MAX_VIEW_MESSAGES, so the arena can never
// need more (~8.3 MiB). Pages are only committed as they are first used.
#define APP_MAX_MESSAGE_BYTES ((size_t)PROTO_MAX_TEXT_BYTES + 1u + PROTO_MAX_NAME_BYTES + 1u)
#define APP_VIEW_ARENA_BYTES  ((size_t)APP_MAX_VIEW_MESSAGES * (APP_MAX_MESSAGE_BYTES + sizeof(ChatMessage)) + 4096u)
#define APP_MAX_PATH_BYTES    1024u

typedef struct Store Store;

typedef struct {
    char local_name[PROTO_MAX_NAME_BYTES + 1];
    bool is_listener;
    uint16_t port;
    char remote_host[NET_MAX_HOST_BYTES + 1];
    char db_path[APP_MAX_PATH_BYTES];
    const char *font_path;        // Borrowed from argv; may be NULL.
    const char *screenshot_path;  // Borrowed from argv; may be NULL.
    uint32_t bench_frames;        // > 0: render this many frames back to back, report, exit.
} AppConfig;

typedef enum {
    MSG_KIND_OUTGOING,
    MSG_KIND_INCOMING,
    MSG_KIND_SYSTEM,  // Local notices (connection changes); never persisted.
} ChatMessageKind;

// Strings live in the view arena and stay valid until the next compaction.
typedef struct {
    ChatMessageKind kind;
    StrSlice author;
    StrSlice body;
    int64_t sent_at_ms;
} ChatMessage;

typedef enum {
    CONN_STATUS_IDLE,
    CONN_STATUS_LISTENING,
    CONN_STATUS_CONNECTING,
    CONN_STATUS_SECURE,
} ConnStatus;

typedef struct {
    AppConfig config;

    ConnStatus conn_status;
    uint16_t listening_port;
    bool has_peer_name;
    char peer_name[PROTO_MAX_NAME_BYTES + 1];
    char safety_code[CRYPTO_SAFETY_CODE_CHARS];

    Arena view_arena;       // Owns `messages` and every string they point to.
    ChatMessage *messages;  // Capacity APP_MAX_VIEW_MESSAGES.
    size_t message_count;

    InputEdit input;
    uint64_t next_msg_id;

    bool needs_redraw;
    bool should_scroll_to_bottom;
    bool should_quit;

    Transport *transport;
    Store *store;
} AppState;

// Opens the database, loads history, then starts the storage and network
// threads. wake_fn is invoked (from the network thread) when events arrive.
ErrCode app_init(AppState *state, const AppConfig *config, NetWakeFn wake_fn, void *wake_userdata);
// Stops threads (flushing pending writes) and frees everything.
void app_shutdown(AppState *state);

void app_drain_net_events(AppState *state);
void app_handle_sdl_event(AppState *state, const SDL_Event *event);

// Display name for the peer ("peer" until it introduces itself).
StrSlice app_peer_label(const AppState *state);

#endif
