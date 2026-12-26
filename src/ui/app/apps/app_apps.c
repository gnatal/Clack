#include "ui/app/apps/app_apps.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/grow.h"
#include "core/unicode.h"
#include "crypto/crypto.h"
#include "ui/app/app_internal.h"
#include "ui/app/input/app_input_internal.h"
#include "ui/model/text/slash_command.h"
#include "ui/render/view.h"

static const AppCommand APP_BUILTIN_REMIND = {
    .name = "remind",
    .usage = "me in 20m <text>",
};

ErrCode app_apps_init(AppState *state) {
    state->apps = calloc(1, sizeof(AppApps));
    return (state->apps != NULL) ? ERR_OK : ERR_OUT_OF_MEMORY;
}

void app_apps_shutdown(AppState *state) {
    if (state->apps == NULL) {
        return;
    }
    if (state->apps->commands != NULL) {
        crypto_wipe(state->apps->commands, state->apps->command_cap * sizeof(AppCommand));
        free(state->apps->commands);
        state->apps->commands = NULL;
    }
    if (state->apps->ephemerals != NULL) {
        crypto_wipe(state->apps->ephemerals, state->apps->ephemeral_cap * sizeof(AppEphemeral));
        free(state->apps->ephemerals);
        state->apps->ephemerals = NULL;
    }
    crypto_wipe(state->apps, sizeof(*state->apps));
    free(state->apps);
    state->apps = NULL;
}

void app_apps_on_disconnected(AppState *state) {
    if (state->apps != NULL) {
        state->apps->command_count = 0;
        state->apps->open_select_message_id = 0;
    }
}

static void app_apps_remove_command(AppApps *apps, uint32_t at) {
    apps->command_count--;
    for (uint32_t i = at; i < apps->command_count; i++) {
        apps->commands[i] = apps->commands[i + 1u];
    }
}

static void app_apps_on_command(AppApps *apps, const NetEvent *evt) {
    uint32_t at = 0;
    while (at < apps->command_count && apps->commands[at].id != evt->data.command.command_id) {
        at++;
    }
    if (evt->data.command.is_deleted) {
        if (at < apps->command_count) {
            app_apps_remove_command(apps, at);
        }
        return;
    }
    if (at >= APP_APPS_MAX_COMMANDS) {
        return;
    }
    if (at >= apps->command_cap) {
        void *items = apps->commands;
        if (grow_reserve(&items, &apps->command_cap, (size_t)at + 1u, sizeof(AppCommand),
                         APP_APPS_MAX_COMMANDS) != ERR_OK) {
            apps->commands = items;
            return;
        }
        apps->commands = items;
    }
    AppCommand *c = &apps->commands[at];
    *c = (AppCommand){.id = evt->data.command.command_id, .bot_id = evt->data.command.bot_id};
    str_copy_truncated(c->name, sizeof(c->name), str_from_cstr(evt->data.command.name));
    str_copy_truncated(c->usage, sizeof(c->usage), str_from_cstr(evt->data.command.usage));
    str_copy_truncated(c->description, sizeof(c->description), str_from_cstr(evt->data.command.description));
    apps->command_count += (at == apps->command_count) ? 1u : 0u;
}

static void app_apps_remove_ephemeral(AppApps *apps, uint32_t at) {
    if (at >= apps->ephemeral_count) {
        return;
    }
    apps->ephemeral_count--;
    for (uint32_t i = at; i < apps->ephemeral_count; i++) {
        apps->ephemerals[i] = apps->ephemerals[i + 1u];
    }
    crypto_wipe(&apps->ephemerals[apps->ephemeral_count], sizeof(AppEphemeral));
}

static bool app_apps_grow_ephemerals(AppApps *apps, size_t need) {
    if (need <= apps->ephemeral_cap) {
        return true;
    }
    void *items = apps->ephemerals;
    ErrCode err = grow_reserve(&items, &apps->ephemeral_cap, need, sizeof(AppEphemeral), APP_APPS_MAX_EPHEMERALS);
    apps->ephemerals = items;
    return err == ERR_OK;
}

static void app_apps_on_ephemeral(AppApps *apps, const NetEvent *evt) {
    if (apps->ephemeral_count >= APP_APPS_MAX_EPHEMERALS) {
        app_apps_remove_ephemeral(apps, 0);
    }
    if (!app_apps_grow_ephemerals(apps, (size_t)apps->ephemeral_count + 1u)) {
        return;
    }
    AppEphemeral *e = &apps->ephemerals[apps->ephemeral_count++];
    e->channel_id = evt->data.ephemeral.channel_id;
    e->bot_id = evt->data.ephemeral.bot_id;
    static char display[PROTO_MAX_TEXT_BYTES];
    StrSlice text = card_visible_text(str_make(evt->data.ephemeral.text, evt->data.ephemeral.text_len));
    str_copy_truncated(e->text, sizeof(e->text), app_display_text(text, display, sizeof(display)));
}

static void app_apps_drop_reply(AppApps *apps, uint64_t channel_id) {
    for (uint32_t i = apps->ephemeral_count; i > 0; i--) {
        const AppEphemeral *e = &apps->ephemerals[i - 1u];
        if (e->bot_id == 0 && e->channel_id == channel_id) {
            app_apps_remove_ephemeral(apps, i - 1u);
        }
    }
}

void app_apps_reply(AppState *state, uint64_t channel_id, const char *text) {
    AppApps *apps = state->apps;
    if (apps == NULL) {
        return;
    }
    app_apps_drop_reply(apps, channel_id);
    if (apps->ephemeral_count >= APP_APPS_MAX_EPHEMERALS) {
        app_apps_remove_ephemeral(apps, 0);
    }
    if (!app_apps_grow_ephemerals(apps, (size_t)apps->ephemeral_count + 1u)) {
        return;
    }
    AppEphemeral *e = &apps->ephemerals[apps->ephemeral_count++];
    *e = (AppEphemeral){.channel_id = channel_id};
    str_copy_truncated(e->text, sizeof(e->text), str_from_cstr(text));
    state->should_scroll_to_bottom |= ui_feed_is_at_bottom();
    state->needs_redraw = true;
}

static void app_apps_reply_error(AppState *state, const char *text, ErrCode err) {
    char message[256];
    snprintf(message, sizeof(message), "%s (%s)", text, err_str(err));
    app_apps_reply(state, state->active_channel_id, message);
}

void app_apps_on_net_event(AppState *state, const NetEvent *evt) {
    if (state->apps == NULL) {
        return;
    }
    if (evt->type == NET_EVT_COMMAND) {
        app_apps_on_command(state->apps, evt);
    } else if (evt->type == NET_EVT_EPHEMERAL) {
        app_apps_on_ephemeral(state->apps, evt);
        state->should_scroll_to_bottom |= ui_feed_is_at_bottom();
    }
    state->needs_redraw = true;
}

bool app_apps_on_server_error(AppState *state, ErrCode code) {
    if (code == ERR_APP_OFFLINE) {
        app_apps_reply(state, state->active_channel_id, TR("That app is offline. Try again later."));
        return true;
    }
    if (code == ERR_NO_SUCH_COMMAND) {
        app_apps_reply(state, state->active_channel_id, TR("That command is not available in this channel."));
        return true;
    }
    return false;
}

static bool app_command_is_usable(const AppState *state, const AppCommand *c, uint64_t channel_id) {
    return dir_is_member(&state->dir, channel_id, c->bot_id);
}

static const AppCommand *app_command_find(const AppState *state, StrSlice name, uint64_t channel_id) {
    if (str_equals(str_from_cstr(APP_BUILTIN_REMIND.name), name)) {
        return &APP_BUILTIN_REMIND;
    }
    const AppApps *apps = state->apps;
    for (uint32_t i = 0; apps != NULL && i < apps->command_count; i++) {
        if (str_equals(str_from_cstr(apps->commands[i].name), name) &&
            app_command_is_usable(state, &apps->commands[i], channel_id)) {
            return &apps->commands[i];
        }
    }
    return NULL;
}

static bool app_command_matches(const AppCommand *c, StrSlice typed) {
    return typed.len <= strlen(c->name) && memcmp(c->name, typed.ptr, typed.len) == 0;
}

bool app_command_suggestions(const AppState *state, AppCommandSuggestions *out) {
    *out = (AppCommandSuggestions){0};
    const AppApps *apps = state->apps;
    bool is_composer = !(state->thread.is_open && state->thread.has_focus) && state->editing_message_id == 0;
    SlashCommand typed = {0};
    if (apps == NULL || apps->is_dismissed || !is_composer ||
        !slash_command_split(input_edit_text(&state->input), &typed)) {
        return false;
    }
    if (typed.has_space) {
        out->items[0] = app_command_find(state, typed.name, state->active_channel_id);
        out->count = (out->items[0] != NULL) ? 1u : 0u;
        out->is_hint_only = true;
        out->has_app_commands = out->count > 0 && out->items[0]->bot_id != 0;
        return out->count > 0;
    }
    for (uint32_t i = 0; i < apps->command_count; i++) {
        const AppCommand *c = &apps->commands[i];
        if (!app_command_is_usable(state, c, state->active_channel_id)) {
            continue;
        }
        out->has_app_commands = true;
        if (app_command_matches(c, typed.name) && out->count < APP_APPS_MAX_SUGGESTIONS - 1u) {
            out->items[out->count++] = c;
        }
    }
    if (app_command_matches(&APP_BUILTIN_REMIND, typed.name)) {
        out->items[out->count++] = &APP_BUILTIN_REMIND;
    }
    return out->count > 0;
}

static void app_command_accept(AppState *state, uint32_t index) {
    AppCommandSuggestions s;
    if (!app_command_suggestions(state, &s) || s.is_hint_only || index >= s.count) {
        return;
    }
    char text[PROTO_MAX_NAME_BYTES + 3];
    int n = snprintf(text, sizeof(text), "/%s ", s.items[index]->name);
    input_edit_clear(&state->input);
    input_edit_insert(&state->input, str_make(text, (size_t)n));
    state->apps->suggestion_index = 0;
    app_draft_save_active(state);
}

static void app_command_on_pick(AppState *state, uint32_t index) {
    AppCommandSuggestions s;
    SlashCommand typed = {0};
    if (!app_command_suggestions(state, &s) || index >= s.count) {
        return;
    }
    if (!s.is_hint_only) {
        app_command_accept(state, index);
        return;
    }
    bool is_ready = slash_command_split(input_edit_trimmed(&state->input), &typed) &&
                    (typed.args.len > 0 || s.items[0]->usage[0] == '\0');
    if (is_ready) {
        app_send_input(state);
    }
}

static bool app_command_is_typed_out(const AppState *state, const AppCommand *c) {
    StrSlice typed = input_edit_text(&state->input);
    return typed.len == strlen(c->name) + 1u;
}

bool app_command_handle_key(AppState *state, SDL_Keycode key) {
    if (state->apps == NULL) {
        return false;
    }
    if (input_edit_text(&state->input).len <= 1u) {
        state->apps->is_dismissed = false;
    }
    AppCommandSuggestions s;
    if (!app_command_suggestions(state, &s)) {
        state->apps->suggestion_index = 0;
        return false;
    }
    if (s.is_hint_only && key != SDLK_ESCAPE) {
        return false;
    }
    uint32_t current = state->apps->suggestion_index % s.count;
    bool is_enter = key == SDLK_RETURN || key == SDLK_KP_ENTER;
    if (is_enter && app_command_is_typed_out(state, s.items[current])) {
        return false;
    }
    if (key == SDLK_UP) {
        state->apps->suggestion_index = (current + s.count - 1u) % s.count;
    } else if (key == SDLK_DOWN) {
        state->apps->suggestion_index = (current + 1u) % s.count;
    } else if (key == SDLK_TAB || is_enter) {
        app_command_accept(state, current);
    } else if (key == SDLK_ESCAPE) {
        state->apps->is_dismissed = true;
    } else {
        return false;
    }
    state->needs_redraw = true;
    return true;
}

bool app_command_try_send(AppState *state, const DirChannel *channel, StrSlice text) {
    SlashCommand typed = {0};
    if (!slash_command_split(text, &typed)) {
        return false;
    }
    const AppCommand *command = app_command_find(state, typed.name, channel->id);
    if (command == NULL || command->bot_id == 0) {
        return false;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        app_apps_reply(state, channel->id, TR("Not connected. Commands need a connection."));
        return true;
    }
    if (typed.args.len > PROTO_MAX_COMMAND_ARGS_BYTES) {
        app_apps_reply(state, channel->id, TR("That is too long for a command."));
        return true;
    }
    NetCommand cmd = {0};
    ErrCode err = net_command_make_command_invoke(channel->id, typed.name, typed.args, &cmd);
    if (err != ERR_OK) {
        app_apps_reply_error(state, TR("Could not run the command."), err);
        return true;
    }
    app_send_command(state, &cmd);
    input_edit_clear(&state->input);
    app_draft_save_active(state);
    state->apps->is_dismissed = false;
    return true;
}

bool app_apps_card_for_row(const AppState *state, uint32_t row, Card *out) {
    if (row >= state->window.count) {
        return false;
    }
    const ChatMessage *msg = &state->window.items[row];
    const DirUser *author = dir_find_user(&state->dir, msg->author_id);
    StrSlice json = mw_msg_card(&state->window, msg);
    return json.len > 0 && !msg->is_deleted && author != NULL && author->is_bot && card_parse(json, out) == ERR_OK;
}

uint32_t app_ephemerals_for(const AppState *state, uint64_t channel_id, uint32_t out[APP_APPS_SHOWN_EPHEMERALS]) {
    uint32_t count = 0;
    const AppApps *apps = state->apps;
    for (uint32_t i = (apps != NULL) ? apps->ephemeral_count : 0u; i > 0 && count < APP_APPS_SHOWN_EPHEMERALS; i--) {
        if (apps->ephemerals[i - 1u].channel_id == channel_id) {
            out[count++] = i - 1u;
        }
    }
    return count;
}

static void app_apps_press(AppState *state, uint64_t message_id, uint32_t slot, uint32_t option) {
    if (state->conn_status != CONN_STATUS_ONLINE) {
        app_apps_reply(state, state->active_channel_id, TR("Not connected. Buttons work once you are back online."));
        return;
    }
    NetCommand cmd = {0};
    ErrCode err = net_command_make_card_action(state->active_channel_id, message_id, (uint8_t)slot, (uint8_t)option,
                                               &cmd);
    if (err != ERR_OK) {
        app_apps_reply_error(state, TR("Could not send that choice."), err);
        return;
    }
    app_send_command(state, &cmd);
    state->apps->open_select_message_id = 0;
}

static void app_apps_toggle_select(AppState *state, uint64_t message_id, uint32_t slot, uint32_t row) {
    AppApps *apps = state->apps;
    bool is_open = apps->open_select_message_id == message_id && apps->open_select_slot == slot;
    apps->open_select_message_id = is_open ? 0u : message_id;
    apps->open_select_slot = slot;
    state->should_scroll_to_bottom |= ui_feed_is_at_bottom();
    state->window.items[row].height = 0.0f;
}

static void app_apps_on_card(AppState *state, AppsAction action, uint32_t slot, uint32_t option, uint32_t row) {
    static Card card;
    if (!app_apps_card_for_row(state, row, &card)) {
        return;
    }
    uint64_t message_id = state->window.items[row].id;
    if (action == APPS_ACT_CARD_TITLE) {
        app_open_link(state, str_from_cstr(card.url));
        return;
    }
    if (slot >= card.action_count) {
        return;
    }
    const CardAction *a = &card.actions[slot];
    if (action == APPS_ACT_CARD_PRESS && a->kind == CARD_ACTION_LINK) {
        app_open_link(state, str_from_cstr(a->url));
    } else if (action == APPS_ACT_CARD_PRESS && a->kind == CARD_ACTION_BUTTON) {
        app_apps_press(state, message_id, slot, 0);
    } else if (action == APPS_ACT_CARD_SELECT && a->kind == CARD_ACTION_SELECT) {
        app_apps_toggle_select(state, message_id, slot, row);
    } else if (action == APPS_ACT_CARD_PICK && a->kind == CARD_ACTION_SELECT && option < a->option_count) {
        app_apps_press(state, message_id, slot, option);
        state->window.items[row].height = 0.0f;
    }
}

void app_apps_on_action(AppState *state, uint32_t index) {
    if (state->apps == NULL) {
        return;
    }
    AppsAction action = (AppsAction)(index >> 28);
    uint32_t slot = (index >> 24) & 0xFu;
    uint32_t option = (index >> 20) & 0xFu;
    uint32_t row = index & 0xFFFFFu;
    state->needs_redraw = true;
    switch (action) {
    case APPS_ACT_CARD_PRESS:
    case APPS_ACT_CARD_SELECT:
    case APPS_ACT_CARD_PICK:
    case APPS_ACT_CARD_TITLE:        app_apps_on_card(state, action, slot, option, row); break;
    case APPS_ACT_COMMAND_PICK:      app_command_on_pick(state, row); break;
    case APPS_ACT_EPHEMERAL_DISMISS: app_apps_remove_ephemeral(state->apps, row); break;
    }
}
