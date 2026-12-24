#include <stdio.h>
#include <string.h>

#include "crypto/crypto.h"
#include "ui/app/app_internal.h"

static void app_admin_apps_say(AppState *state, const char *text, bool is_error) {
    snprintf(state->admin->result, sizeof(state->admin->result), "%s", text);
    state->admin->is_result_error = is_error;
}

void app_admin_apps_load(AppState *state) {
    AdminApps *apps = &state->admin->apps;
    apps->bot_count = 0;
    apps->webhook_count = 0;
    apps->delivery_count = 0;
    if (apps->new_scopes == 0) {
        apps->new_scopes = (uint32_t)PROTO_SCOPE_MESSAGES_WRITE | (uint32_t)PROTO_SCOPE_COMMANDS_HANDLE;
    }
    app_admin_send(state, PROTO_ADMIN_BOT_LIST, 0, 0, 0, str_make("", 0));
}

static void app_admin_on_bot(AdminApps *apps, const NetEvent *evt) {
    if (apps->bot_count >= APP_ADMIN_MAX_BOTS) {
        return;
    }
    AdminBotRow *row = &apps->bots[apps->bot_count++];
    *row = (AdminBotRow){.user_id = evt->data.admin_bot.user_id, .scopes = evt->data.admin_bot.scopes,
                         .is_online = evt->data.admin_bot.is_online, .is_revoked = evt->data.admin_bot.is_revoked,
                         .channel_count = evt->data.admin_bot.channel_count,
                         .command_count = evt->data.admin_bot.command_count};
    str_copy_truncated(row->name, sizeof(row->name), str_from_cstr(evt->data.admin_bot.name));
    if (row->user_id == apps->selected_bot_id) {
        apps->edit_scopes = row->scopes;
    }
}

static void app_admin_on_webhook(AdminApps *apps, const NetEvent *evt) {
    if (apps->webhook_count >= APP_ADMIN_MAX_WEBHOOKS) {
        return;
    }
    AdminWebhookRow *row = &apps->webhooks[apps->webhook_count++];
    *row = (AdminWebhookRow){.webhook_id = evt->data.admin_webhook.webhook_id,
                             .bot_id = evt->data.admin_webhook.bot_id,
                             .channel_id = evt->data.admin_webhook.channel_id,
                             .last_used_ms = evt->data.admin_webhook.last_used_ms,
                             .delivered = evt->data.admin_webhook.delivered,
                             .failed = evt->data.admin_webhook.failed};
    str_copy_truncated(row->label, sizeof(row->label), str_from_cstr(evt->data.admin_webhook.label));
}

static void app_admin_on_delivery(AdminApps *apps, const NetEvent *evt) {
    if (apps->delivery_count >= APP_ADMIN_MAX_DELIVERIES) {
        return;
    }
    AdminDeliveryRow *row = &apps->deliveries[apps->delivery_count++];
    *row = (AdminDeliveryRow){.at_ms = evt->data.admin_delivery.at_ms, .kind = evt->data.admin_delivery.kind,
                              .bot_id = evt->data.admin_delivery.bot_id,
                              .channel_id = evt->data.admin_delivery.channel_id};
    str_copy_truncated(row->detail, sizeof(row->detail), str_from_cstr(evt->data.admin_delivery.detail));
}

void app_admin_apps_on_event(AppState *state, const NetEvent *evt) {
    AdminApps *apps = &state->admin->apps;
    if (evt->type == NET_EVT_ADMIN_BOT) {
        app_admin_on_bot(apps, evt);
    } else if (evt->type == NET_EVT_ADMIN_WEBHOOK) {
        app_admin_on_webhook(apps, evt);
    } else if (evt->type == NET_EVT_ADMIN_DELIVERY) {
        app_admin_on_delivery(apps, evt);
    }
}

void app_admin_apps_on_list_done(AppState *state, const NetEvent *evt) {
    char kept[APP_ADMIN_RESULT_BYTES];
    bool was_error = state->admin->is_result_error;
    memcpy(kept, state->admin->result, sizeof(kept));
    ProtoAdminOp op = (ProtoAdminOp)evt->data.admin_list_done.op;
    if (op == PROTO_ADMIN_BOT_LIST && evt->data.admin_list_done.has_more) {
        app_admin_send(state, PROTO_ADMIN_BOT_LIST, evt->data.admin_list_done.next_cursor, 0, 0, str_make("", 0));
    } else if (op == PROTO_ADMIN_BOT_LIST) {
        app_admin_send(state, PROTO_ADMIN_WEBHOOK_LIST, 0, 0, 0, str_make("", 0));
    } else if (op == PROTO_ADMIN_WEBHOOK_LIST) {
        app_admin_send(state, PROTO_ADMIN_DELIVERY_LIST, 0, 0, 0, str_make("", 0));
    }
    memcpy(state->admin->result, kept, sizeof(kept));
    state->admin->is_result_error = was_error;
}

static void app_admin_apps_copy_secret(AppState *state, NetEvent *evt, const char *ok_text) {
    char *secret = evt->data.admin_result.text;
    bool is_copied = secret[0] != '\0' && SDL_SetClipboardText(secret);
    crypto_wipe(secret, sizeof(evt->data.admin_result.text));
    app_admin_apps_say(state, is_copied ? ok_text : "Could not copy it. Revoke it and create a new one.", !is_copied);
}

bool app_admin_apps_on_result(AppState *state, NetEvent *evt) {
    AdminApps *apps = &state->admin->apps;
    switch ((ProtoAdminOp)evt->data.admin_result.op) {
    case PROTO_ADMIN_BOT_CREATE:
        apps->selected_bot_id = evt->data.admin_result.target_id;
        input_edit_clear(&state->modal_inputs[0]);
        app_admin_apps_copy_secret(state, evt, "Bot created. Its token is on the clipboard and is not shown again.");
        break;
    case PROTO_ADMIN_BOT_ROTATE:
        app_admin_apps_copy_secret(state, evt, "New token copied to the clipboard. The old one stopped working.");
        break;
    case PROTO_ADMIN_WEBHOOK_CREATE:
        app_admin_apps_copy_secret(state, evt, "Webhook URL copied. Anyone who has it can post, so keep it private.");
        break;
    case PROTO_ADMIN_BOT_SCOPES:
    case PROTO_ADMIN_BOT_CHANNEL:
    case PROTO_ADMIN_BOT_REVOKE:
    case PROTO_ADMIN_WEBHOOK_REVOKE:
        app_admin_apps_say(state, "Done.", false);
        break;
    default:
        return false;
    }
    char kept[APP_ADMIN_RESULT_BYTES];
    bool was_error = state->admin->is_result_error;
    memcpy(kept, state->admin->result, sizeof(kept));
    if (state->admin->tab == ADMIN_TAB_APPS) {
        app_admin_apps_load(state);
    }
    memcpy(state->admin->result, kept, sizeof(kept));
    state->admin->is_result_error = was_error;
    return true;
}

static uint64_t app_admin_apps_channel(AppState *state) {
    StrSlice name = input_edit_trimmed(&state->modal_inputs[1]);
    if (name.len > 0 && name.ptr[0] == '#') {
        name = str_make(name.ptr + 1, name.len - 1u);
    }
    for (size_t i = 0; name.len > 0 && i < state->dir.channel_count; i++) {
        const DirChannel *c = &state->dir.channels[i];
        if (c->dm_peer_id == 0 && !c->is_group_dm && str_equals(str_from_cstr(c->name), name)) {
            return c->id;
        }
    }
    app_admin_apps_say(state, "Type the name of a channel you are in.", true);
    return 0;
}

static void app_admin_apps_create(AppState *state) {
    StrSlice name = input_edit_trimmed(&state->modal_inputs[0]);
    if (!proto_user_name_is_valid(name)) {
        app_admin_apps_say(state, "Type a user name for the bot.", true);
        return;
    }
    if (state->admin->apps.new_scopes == 0) {
        app_admin_apps_say(state, "Pick at least one permission.", true);
        return;
    }
    app_admin_send(state, PROTO_ADMIN_BOT_CREATE, 0, 0, state->admin->apps.new_scopes, name);
}

static void app_admin_apps_bot_action(AppState *state, AdminAction action, uint32_t param) {
    AdminApps *apps = &state->admin->apps;
    uint64_t bot = apps->selected_bot_id;
    if (bot == 0) {
        return;
    }
    if (action == ADM_ACT_BOT_SCOPE_TOGGLE) {
        apps->edit_scopes ^= param & (uint32_t)PROTO_SCOPE_MASK;
    } else if (action == ADM_ACT_BOT_SCOPES_SAVE && apps->edit_scopes == 0) {
        app_admin_apps_say(state, "Pick at least one permission, or revoke the bot.", true);
    } else if (action == ADM_ACT_BOT_SCOPES_SAVE) {
        app_admin_send(state, PROTO_ADMIN_BOT_SCOPES, bot, 0, apps->edit_scopes, str_make("", 0));
    } else if (action == ADM_ACT_BOT_ROTATE) {
        app_admin_send(state, PROTO_ADMIN_BOT_ROTATE, bot, 0, 0, str_make("", 0));
    } else if (action == ADM_ACT_BOT_REVOKE) {
        apps->selected_bot_id = 0;
        app_admin_send(state, PROTO_ADMIN_BOT_REVOKE, bot, 0, 0, str_make("", 0));
    } else {
        uint64_t channel = app_admin_apps_channel(state);
        if (channel == 0) {
            return;
        }
        if (action == ADM_ACT_BOT_CHANNEL) {
            app_admin_send(state, PROTO_ADMIN_BOT_CHANNEL, bot, channel, param, str_make("", 0));
        } else {
            app_admin_send(state, PROTO_ADMIN_WEBHOOK_CREATE, bot, channel, 0,
                           input_edit_trimmed(&state->modal_inputs[2]));
        }
    }
}

void app_admin_apps_on_action(AppState *state, AdminAction action, uint32_t param) {
    AdminApps *apps = &state->admin->apps;
    switch (action) {
    case ADM_ACT_BOT_NEW_SCOPE: apps->new_scopes ^= param & (uint32_t)PROTO_SCOPE_MASK; break;
    case ADM_ACT_BOT_CREATE:    app_admin_apps_create(state); break;
    case ADM_ACT_BOT_SELECT:
        if (param < apps->bot_count) {
            apps->selected_bot_id = apps->bots[param].user_id;
            apps->edit_scopes = apps->bots[param].scopes;
        }
        break;
    case ADM_ACT_WEBHOOK_REVOKE:
        if (param < apps->webhook_count) {
            app_admin_send(state, PROTO_ADMIN_WEBHOOK_REVOKE, apps->webhooks[param].webhook_id, 0, 0,
                           str_make("", 0));
        }
        break;
    default: app_admin_apps_bot_action(state, action, param); break;
    }
}
