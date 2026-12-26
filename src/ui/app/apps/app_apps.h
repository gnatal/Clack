#ifndef CLACK_UI_APP_APPS_H
#define CLACK_UI_APP_APPS_H

#include <stdbool.h>
#include <stdint.h>

#include <SDL3/SDL.h>

#include "core/card.h"
#include "core/err.h"
#include "core/str.h"
#include "net/protocol.h"
#include "net/transport.h"
#include "ui/model/tables/directory.h"

typedef struct AppState AppState;

#define APP_APPS_MAX_COMMANDS    256u
#define APP_APPS_MAX_SUGGESTIONS 8u
#define APP_APPS_MAX_EPHEMERALS  12u
#define APP_APPS_SHOWN_EPHEMERALS 4u
#define APP_APPS_EPHEMERAL_BYTES 2048u

typedef enum {
    APPS_ACT_CARD_PRESS,
    APPS_ACT_CARD_SELECT,
    APPS_ACT_CARD_PICK,
    APPS_ACT_CARD_TITLE,
    APPS_ACT_COMMAND_PICK,
    APPS_ACT_EPHEMERAL_DISMISS,
} AppsAction;

static inline uint32_t apps_action_index(AppsAction action, uint32_t slot, uint32_t option, uint32_t row) {
    return ((uint32_t)action << 28) | ((slot & 0xFu) << 24) | ((option & 0xFu) << 20) | (row & 0xFFFFFu);
}

typedef struct {
    uint64_t id;
    uint64_t bot_id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    char usage[PROTO_MAX_COMMAND_USAGE_BYTES + 1];
    char description[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
} AppCommand;

typedef struct {
    uint64_t channel_id;
    uint64_t bot_id;
    char text[APP_APPS_EPHEMERAL_BYTES + 1];
} AppEphemeral;

typedef struct {
    AppCommand *commands;
    uint32_t command_count;
    size_t command_cap;
    uint32_t suggestion_index;
    bool is_dismissed;
    AppEphemeral *ephemerals;
    uint32_t ephemeral_count;
    size_t ephemeral_cap;
    uint64_t open_select_message_id;
    uint32_t open_select_slot;
} AppApps;

typedef struct {
    const AppCommand *items[APP_APPS_MAX_SUGGESTIONS];
    uint32_t count;
    bool is_hint_only;
    bool has_app_commands;
} AppCommandSuggestions;

ErrCode app_apps_init(AppState *state);
void app_apps_shutdown(AppState *state);
void app_apps_on_net_event(AppState *state, const NetEvent *evt);
void app_apps_reply(AppState *state, uint64_t channel_id, const char *text);
void app_apps_on_disconnected(AppState *state);
bool app_apps_on_server_error(AppState *state, ErrCode code);

bool app_command_suggestions(const AppState *state, AppCommandSuggestions *out);
bool app_command_handle_key(AppState *state, SDL_Keycode key);
bool app_command_try_send(AppState *state, const DirChannel *channel, StrSlice text);

bool app_apps_card_for_row(const AppState *state, uint32_t row, Card *out);
uint32_t app_ephemerals_for(const AppState *state, uint64_t channel_id, uint32_t out[APP_APPS_SHOWN_EPHEMERALS]);
void app_apps_on_action(AppState *state, uint32_t index);

#endif
