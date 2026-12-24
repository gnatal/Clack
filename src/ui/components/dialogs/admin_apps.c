#include "ui/components/dialogs/admin_internal.h"

#include "ui/render/view.h"
#include "ui/theme/theme.h"

typedef struct {
    ProtoBotScope scope;
    const char *label;
} AcScope;

static const AcScope AC_SCOPES[] = {
    {PROTO_SCOPE_MESSAGES_WRITE, "Post messages"},
    {PROTO_SCOPE_MESSAGES_READ, "Read messages"},
    {PROTO_SCOPE_COMMANDS_HANDLE, "Commands & buttons"},
    {PROTO_SCOPE_REACTIONS_WRITE, "React"},
    {PROTO_SCOPE_FILES_UPLOAD, "Upload files"},
};

static void ac_scopes(AdminAction action, uint32_t scopes) {
    AC_ROW {
        for (size_t i = 0; i < sizeof(AC_SCOPES) / sizeof(AC_SCOPES[0]); i++) {
            uint32_t bit = (uint32_t)AC_SCOPES[i].scope;
            ac_link(action, bit, AC_SCOPES[i].label, (scopes & bit) != 0);
        }
    }
}

static const char *ac_bot_name(const AppState *state, uint64_t bot_id) {
    const DirUser *user = dir_find_user(&state->dir, bot_id);
    return (user != NULL) ? user->name : "unknown";
}

static const char *ac_channel_name(const AppState *state, uint64_t channel_id) {
    for (size_t i = 0; i < state->dir.channel_count; i++) {
        if (state->dir.channels[i].id == channel_id) {
            return state->dir.channels[i].name;
        }
    }
    return (channel_id == 0) ? "-" : "(a channel you are not in)";
}

static StrSlice ac_bot_detail(const AdminBotRow *row, Arena *frame) {
    if (row->is_revoked) {
        return str_from_cstr("REVOKED");
    }
    return ui_frame_format(frame, "%s  -  %u channel%s  -  %u command%s", row->is_online ? "connected" : "not connected",
                           row->channel_count, (row->channel_count == 1u) ? "" : "s", row->command_count,
                           (row->command_count == 1u) ? "" : "s");
}

static void ac_bot_actions(const AppState *state, const AdminBotRow *row, Arena *frame) {
    const AdminApps *apps = &state->admin->apps;
    ac_heading("Selected bot");
    ac_scopes(ADM_ACT_BOT_SCOPE_TOGGLE, apps->edit_scopes);
    AC_ROW {
        if (apps->edit_scopes != row->scopes) {
            ac_button(ADM_ACT_BOT_SCOPES_SAVE, 0, "Save permissions");
        }
        ac_link(ADM_ACT_BOT_ROTATE, 0, "New token", false);
        ac_link(ADM_ACT_BOT_REVOKE, 0, "Revoke bot", false);
    }
    AC_ROW {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(200)}}}) {
            ac_field(state, 1, "Channel name", frame);
        }
        ac_link(ADM_ACT_BOT_CHANNEL, 1, "Add to channel", false);
        ac_link(ADM_ACT_BOT_CHANNEL, 0, "Remove", false);
    }
    AC_ROW {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(200)}}}) {
            ac_field(state, 2, "Webhook label (optional)", frame);
        }
        ac_link(ADM_ACT_WEBHOOK_CREATE, 0, "Create webhook URL for that channel", false);
    }
}

static void ac_bots(const AppState *state, Arena *frame) {
    const AdminApps *apps = &state->admin->apps;
    const AdminBotRow *selected = NULL;
    ac_heading("Bots");
    for (uint32_t i = 0; i < apps->bot_count; i++) {
        const AdminBotRow *row = &apps->bots[i];
        bool is_selected = row->user_id == apps->selected_bot_id;
        ac_row(ADM_ACT_BOT_SELECT, i, is_selected, ui_frame_format(frame, "@%s", row->name),
               ac_bot_detail(row, frame));
        selected = is_selected ? row : selected;
    }
    if (apps->bot_count == 0 && !state->admin->is_busy) {
        ac_small(str_from_cstr("No bots yet."), THEME_TEXT_DIM);
    }
    if (selected != NULL && !selected->is_revoked) {
        ac_bot_actions(state, selected, frame);
    }
    ac_heading("New bot");
    ac_scopes(ADM_ACT_BOT_NEW_SCOPE, apps->new_scopes);
    AC_ROW {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(200)}}}) {
            ac_field(state, 0, "Bot name", frame);
        }
        ac_button(ADM_ACT_BOT_CREATE, 0, "Create bot");
    }
}

static void ac_webhooks(const AppState *state, Arena *frame) {
    const AdminApps *apps = &state->admin->apps;
    ac_heading("Incoming webhooks");
    for (uint32_t i = 0; i < apps->webhook_count; i++) {
        const AdminWebhookRow *w = &apps->webhooks[i];
        StrSlice used = ac_time(frame, w->last_used_ms);
        AC_ROW {
            ac_small(ui_frame_format(frame, "%s  -  @%s in #%s  -  %u delivered, %u failed  -  last used %.*s", w->label,
                                     ac_bot_name(state, w->bot_id), ac_channel_name(state, w->channel_id),
                                     w->delivered, w->failed, (int)used.len, used.ptr),
                     (w->failed > 0) ? THEME_STATUS_WAIT : THEME_TEXT);
            ac_link(ADM_ACT_WEBHOOK_REVOKE, i, "Revoke", false);
        }
    }
    if (apps->webhook_count == 0) {
        ac_small(str_from_cstr("None. Select a bot to create a URL another service can post to."), THEME_TEXT_DIM);
    }
}

static const char *ac_delivery_kind(ProtoDeliveryKind kind) {
    switch (kind) {
    case PROTO_DELIVERY_WEBHOOK:  return "webhook";
    case PROTO_DELIVERY_COMMAND:  return "command";
    case PROTO_DELIVERY_ACTION:   return "button";
    case PROTO_DELIVERY_RESPONSE: return "bot reply";
    }
    return "delivery";
}

static void ac_deliveries(const AppState *state, Arena *frame) {
    const AdminApps *apps = &state->admin->apps;
    AC_ROW {
        ac_heading("Recent delivery errors");
        ac_link(ADM_ACT_REFRESH, 0, "Refresh", false);
    }
    for (uint32_t i = 0; i < apps->delivery_count; i++) {
        const AdminDeliveryRow *d = &apps->deliveries[i];
        StrSlice when = ac_time(frame, d->at_ms);
        ac_small(ui_frame_format(frame, "%.*s  %s  @%s in #%s: %s", (int)when.len, when.ptr, ac_delivery_kind(d->kind),
                                 ac_bot_name(state, d->bot_id), ac_channel_name(state, d->channel_id), d->detail),
                 THEME_STATUS_ERROR);
    }
    if (apps->delivery_count == 0) {
        ac_small(str_from_cstr("None since the server started."), THEME_TEXT_DIM);
    }
}

void ac_apps(const AppState *state, Arena *frame) {
    ac_small(str_from_cstr("What a bot posts, and what people send it with commands and buttons, is readable by this "
                           "server: it is not end-to-end encrypted. Bots cannot read encrypted messages."),
             THEME_TEXT_DIM);
    ac_bots(state, frame);
    ac_webhooks(state, frame);
    ac_deliveries(state, frame);
}
