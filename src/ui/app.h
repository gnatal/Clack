#ifndef CLACK_UI_APP_H
#define CLACK_UI_APP_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"
#include "net/transport.h"
#include "ui/directory.h"
#include "ui/hit.h"
#include "ui/input_edit.h"
#include "ui/message_window.h"

// AppState is owned by the main thread. Other threads never touch it: the
// network and storage threads only exchange messages through queues, which
// app_drain_events() folds into this state once per loop iteration.
//
// app.c / app_input.c are the wiring layer (CLAUDE.md §2): the only UI files
// allowed to talk to the transport and the store. Components only read
// AppState.

#define APP_MAX_PATH_BYTES   1024u
#define APP_MAX_NOTICE_BYTES 256u
// Messages per database page while scrolling, and how close (in rows) to an
// edge of the loaded window the user gets before the next page is requested.
#define APP_PAGE_SIZE        200u
#define APP_PAGE_TRIGGER     40u
// Bounds the work done per frame when a burst of events arrives; the rest is
// handled on the next iteration without waiting for input.
#define APP_MAX_EVENTS_PER_DRAIN 2048u

typedef struct Store Store;

typedef struct {
    char user_name[PROTO_MAX_NAME_BYTES + 1];
    char server_host[NET_MAX_HOST_BYTES + 1];
    uint16_t server_port;
    char initial_channel[PROTO_MAX_NAME_BYTES + 1];  // Optional: open this channel first.
    char db_path[APP_MAX_PATH_BYTES];
    const char *font_path;        // Borrowed from argv; may be NULL.
    const char *screenshot_path;  // Borrowed from argv; may be NULL.
    uint32_t bench_frames;        // > 0: render this many frames back to back, report, exit.
} AppConfig;

typedef enum {
    CONN_STATUS_CONNECTING,      // Dialling (or waiting to retry).
    CONN_STATUS_AUTHENTICATING,  // Encrypted; AUTH sent, waiting for WELCOME.
    CONN_STATUS_ONLINE,
    CONN_STATUS_REFUSED,         // The hub rejected our name or token; no retries.
} ConnStatus;

typedef enum {
    MODAL_NONE,
    MODAL_CREATE_CHANNEL,
    MODAL_INVITE,
} ModalKind;

// Keeps the feed visually still when rows above the viewport change height
// or a page is inserted above: after the change, the message `message_id`
// is put back `offset` points below the top of the viewport.
typedef struct {
    bool is_set;
    uint64_t message_id;
    float offset;
} FeedAnchor;

// What the last layout of the feed showed, reported back after each frame.
typedef struct {
    size_t first;     // Window rows [first, end) were laid out.
    size_t end;
    const float *measured;  // Heights of those rows (end - first values).
    float width;            // Feed width they were measured at.
    bool was_at_bottom;
    FeedAnchor anchor;      // Captured before any height changed.
} FeedLayoutInfo;

typedef struct {
    AppConfig config;

    ConnStatus conn_status;
    char safety_code[CRYPTO_SAFETY_CODE_CHARS];
    uint64_t self_user_id;  // 0 until known (session file or WELCOME).

    Directory dir;
    uint64_t active_channel_id;  // 0 = none yet.
    MessageWindow window;        // Loaded slice of the active channel.
    uint32_t page_request_id;
    bool is_page_pending;
    bool should_scroll_to_bottom;
    FeedAnchor feed_anchor;

    InputEdit input;  // Message composer.
    ModalKind modal;
    InputEdit modal_input;
    char modal_error[APP_MAX_NOTICE_BYTES];
    char pending_channel[PROTO_MAX_NAME_BYTES + 1];  // Open it once the hub confirms.
    char notice[APP_MAX_NOTICE_BYTES];

    bool needs_redraw;
    bool has_backlog;  // Events left undrained; run the loop again without waiting.
    bool should_quit;

    Transport *transport;
    Store *store;
} AppState;

typedef void (*AppWakeFn)(void *userdata);

// Opens the local database (directory + unread counts), then starts the
// storage and network threads. wake_fn is called from those threads when
// results are waiting.
ErrCode app_init(AppState *state, const AppConfig *config, AppWakeFn wake_fn, void *wake_userdata);
// Stops threads (flushing pending writes) and frees everything.
void app_shutdown(AppState *state);

// Folds network events and database pages into the state.
void app_drain_events(AppState *state);
// After each rendered frame: stores row heights and requests pages near edges.
void app_feed_after_layout(AppState *state, const FeedLayoutInfo *info);

// Input (app_input.c).
void app_handle_sdl_event(AppState *state, const SDL_Event *event);
void app_handle_click(AppState *state, const UiHit *hit);

// Shared by app.c and app_input.c.
__attribute__((format(printf, 2, 3)))
void app_notice(AppState *state, const char *fmt, ...);
void app_switch_channel(AppState *state, uint64_t channel_id);
const DirChannel *app_active_channel(const AppState *state);
// "Online", "Connecting to host:port...", ...
const char *app_status_label(const AppState *state);

#endif
