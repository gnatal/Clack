#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/grow.h"
#include "ui/app/personal/app_productivity_internal.h"

static bool app_prod_b_grow_scheduled(AppProdB *b, size_t need) {
    if (need <= b->scheduled_cap) {
        return true;
    }
    void *items = b->scheduled;
    ErrCode err = grow_reserve(&items, &b->scheduled_cap, need, sizeof(AppScheduledEntry), APP_MAX_SCHEDULED);
    b->scheduled = items;
    return err == ERR_OK;
}

void app_prod_b_on_stored_scheduled(const DbScheduledDraft *d, void *userdata) {
    AppState *state = userdata;
    if (state == NULL || state->prod.b == NULL || d == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (b->scheduled_count >= APP_MAX_SCHEDULED || !app_prod_b_grow_scheduled(b, b->scheduled_count + 1u)) {
        return;
    }
    AppScheduledEntry *e = &b->scheduled[b->scheduled_count++];
    memset(e, 0, sizeof(*e));
    e->scheduled_id = d->scheduled_id;
    e->channel_id = d->channel_id;
    e->deliver_at_ms = d->deliver_at_ms;
    app_prod_b_copy_cstr(e->preview, sizeof(e->preview), str_make(d->body, d->body_len));
    e->preview_len = strlen(e->preview);
}

void app_prod_toggle_send_later_menu(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    state->prod.b->is_send_later_menu_open = !state->prod.b->is_send_later_menu_open;
    state->needs_redraw = true;
}

static bool app_prod_b_schedule_fail(AppState *state, const char *text) {
    if (state->modal == MODAL_SCHEDULE_CUSTOM) {
        snprintf(state->modal_error, sizeof(state->modal_error), "%s", text);
        state->needs_redraw = true;
    }
    return false;
}

static const char *app_prod_b_seal_error_text(ErrCode err) {
    switch (err) {
    case ERR_IDENTITY_CHANGED: return app_e2ee_key_change_warning();
    case ERR_NOT_FOUND:        return "Waiting for peer's E2EE identity key.";
    default:                   return "Could not encrypt the scheduled message.";
    }
}

static bool app_prod_b_may_schedule(AppState *state, StrSlice text, int64_t deliver_at_ms) {
    if (state->conn_status != CONN_STATUS_ONLINE) {
        return app_prod_b_schedule_fail(state, "Connect to schedule a message.");
    }
    if (text.len == 0) {
        return app_prod_b_schedule_fail(state, "Type a message before scheduling.");
    }
    if (text.len > DB_SCHEDULED_BODY_MAX) {
        return app_prod_b_schedule_fail(state, "That message is too long to schedule.");
    }
    int64_t now_wall = app_prod_b_wall_ms();
    if (deliver_at_ms <= now_wall || deliver_at_ms - now_wall > PROTO_MAX_SCHEDULED_AHEAD_MS) {
        return app_prod_b_schedule_fail(state, "Delivery time must be in the future (up to 366 days).");
    }
    return true;
}

static bool app_prod_b_seal_scheduled(AppState *state, const DirChannel *channel, StrSlice text,
                                      int64_t deliver_at_ms, NetCommand *out_cmd) {
    uint8_t *env = malloc(SK_MAX_ENVELOPE_BYTES);
    if (env == NULL) {
        return app_prod_b_schedule_fail(state, "Out of memory.");
    }
    size_t env_len = 0;
    ErrCode err = (channel->dm_peer_id != 0)
                      ? app_e2ee_seal_dm_text(state, channel, text, env, SK_MAX_ENVELOPE_BYTES, &env_len)
                      : app_group_seal_text(state, channel, text, env, SK_MAX_ENVELOPE_BYTES, &env_len);
    if (err != ERR_OK) {
        free(env);
        return app_prod_b_schedule_fail(state, app_prod_b_seal_error_text(err));
    }
    err = net_command_make_scheduled_create(channel->id, deliver_at_ms, 0u, false,
                                            bytes_make(env, env_len), out_cmd);
    free(env);
    if (err != ERR_OK) {
        return app_prod_b_schedule_fail(state, "Could not schedule the message.");
    }
    return true;
}

static bool app_prod_b_schedule_send(AppState *state, int64_t deliver_at_ms) {
    AppProdB *b = state->prod.b;
    const DirChannel *channel = app_active_channel(state);
    if (b == NULL || channel == NULL) {
        return false;
    }
    StrSlice text = input_edit_trimmed(&state->input);
    NetCommand cmd = {0};
    if (!app_prod_b_may_schedule(state, text, deliver_at_ms) ||
        !app_prod_b_seal_scheduled(state, channel, text, deliver_at_ms, &cmd)) {
        return false;
    }
    b->pending_sched_channel_id = channel->id;
    b->pending_sched_deliver_ms = deliver_at_ms;
    app_prod_b_copy_cstr(b->pending_sched_body, sizeof(b->pending_sched_body), text);
    b->pending_sched_body_len = strlen(b->pending_sched_body);
    app_send_command(state, &cmd);

    input_edit_clear(&state->input);
    app_draft_save_active(state);
    b->is_send_later_menu_open = false;
    state->needs_redraw = true;
    return true;
}

void app_prod_schedule_preset(AppState *state, uint32_t preset_index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    int64_t now_wall = app_prod_b_wall_ms();
    int64_t deliver_ms = 0;
    switch (preset_index) {
    case 0: deliver_ms = now_wall + 30ll * 60ll * 1000ll; break;
    case 1: deliver_ms = now_wall + 60ll * 60ll * 1000ll; break;
    case 2: deliver_ms = reminder_tomorrow_9am_ms(now_wall); break;
    case 3:
        app_prod_open_schedule_custom(state);
        return;
    default: return;
    }
    app_prod_b_schedule_send(state, deliver_ms);
}

void app_prod_open_schedule_custom(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    state->prod.b->is_send_later_menu_open = false;
    state->modal = MODAL_SCHEDULE_CUSTOM;
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        input_edit_clear(&state->modal_inputs[i]);
    }
    state->modal_focus = 0;
    state->modal_error[0] = '\0';
    state->needs_redraw = true;
}

void app_prod_schedule_submit_custom(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    StrSlice spec = input_edit_trimmed(&state->modal_inputs[0]);
    int64_t now_wall = app_prod_b_wall_ms();
    int64_t deliver_ms = 0;
    StrSlice rest = {0};
    if (!reminder_parse_time(spec, now_wall, &deliver_ms, &rest) || rest.len > 0) {
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "Enter 'in 30m', 'tomorrow at 9am', or 'YYYY-MM-DD HH:MM'.");
        state->needs_redraw = true;
        return;
    }
    if (app_prod_b_schedule_send(state, deliver_ms)) {
        state->modal = MODAL_NONE;
        state->modal_error[0] = '\0';
    }
}

void app_prod_open_scheduled_view(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    app_alt_view_set(state, &b->is_scheduled_view_open, !b->is_scheduled_view_open);
    if (b->is_scheduled_view_open) {
        if (state->conn_status == CONN_STATUS_ONLINE) {
            NetCommand cmd = {0};
            cmd.type = NET_CMD_SCHEDULED_LIST;
            app_send_command(state, &cmd);
        }
    }
    state->needs_redraw = true;
}

static void app_prod_b_remove_scheduled_idx(AppState *state, size_t idx) {
    AppProdB *b = state->prod.b;
    if (b == NULL || idx >= b->scheduled_count) {
        return;
    }
    uint64_t id = b->scheduled[idx].scheduled_id;
    for (size_t i = idx; i + 1 < b->scheduled_count; i++) {
        b->scheduled[i] = b->scheduled[i + 1];
    }
    b->scheduled_count--;
    if (state->store != NULL && id != 0) {
        store_delete_scheduled_draft(state->store, id);
    }
}

void app_prod_scheduled_cancel(AppState *state, uint32_t index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (index >= b->scheduled_count) {
        return;
    }
    uint64_t id = b->scheduled[index].scheduled_id;
    if (state->conn_status == CONN_STATUS_ONLINE) {
        NetCommand cmd = {0};
        cmd.type = NET_CMD_SCHEDULED_CANCEL;
        cmd.data.scheduled_cancel.scheduled_id = id;
        app_send_command(state, &cmd);
    }
    app_prod_b_remove_scheduled_idx(state, index);
    state->needs_redraw = true;
}

void app_prod_scheduled_edit(AppState *state, uint32_t index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (index >= b->scheduled_count) {
        return;
    }
    uint64_t ch_id = b->scheduled[index].channel_id;
    char body[4096 + 1];
    size_t body_len = b->scheduled[index].preview_len;
    memcpy(body, b->scheduled[index].preview, body_len + 1u);
    app_prod_scheduled_cancel(state, index);
    app_switch_channel(state, ch_id);
    input_edit_clear(&state->input);
    input_edit_insert(&state->input, str_make(body, body_len));
    app_draft_save_active(state);
    state->needs_redraw = true;
}

void app_prod_scheduled_send_now(AppState *state, uint32_t index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (index >= b->scheduled_count) {
        return;
    }
    const DirChannel *ch = dir_find_channel(&state->dir, b->scheduled[index].channel_id);
    if (ch == NULL || b->scheduled[index].preview_len == 0) {
        return;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        return;
    }
    ErrCode err = app_prod_b_send_text_direct(state, ch,
                                              str_make(b->scheduled[index].preview,
                                                       b->scheduled[index].preview_len));
    if (err == ERR_OK) {
        app_prod_scheduled_cancel(state, index);
    }
    state->needs_redraw = true;
}

static size_t app_prod_b_find_scheduled(const AppProdB *b, uint64_t scheduled_id) {
    for (size_t i = 0; i < b->scheduled_count; i++) {
        if (b->scheduled[i].scheduled_id == scheduled_id) {
            return i;
        }
    }
    return b->scheduled_count;
}

static void app_prod_b_claim_scheduled_body(AppState *state, AppScheduledEntry *entry) {
    AppProdB *b = state->prod.b;
    bool is_ours = entry->preview_len == 0 && b->pending_sched_channel_id == entry->channel_id &&
                   b->pending_sched_deliver_ms == entry->deliver_at_ms && b->pending_sched_body_len > 0;
    if (!is_ours) {
        return;
    }
    memcpy(entry->preview, b->pending_sched_body, b->pending_sched_body_len + 1u);
    entry->preview_len = b->pending_sched_body_len;
    b->pending_sched_channel_id = 0;
    b->pending_sched_deliver_ms = 0;
    b->pending_sched_body_len = 0;
    if (state->store != NULL) {
        DbScheduledDraft draft = {
            .scheduled_id = entry->scheduled_id,
            .channel_id = entry->channel_id,
            .deliver_at_ms = entry->deliver_at_ms,
            .body_len = entry->preview_len,
        };
        memcpy(draft.body, entry->preview, entry->preview_len + 1u);
        store_upsert_scheduled_draft(state->store, &draft);
    }
}

void app_prod_b_on_scheduled_item(AppState *state, const NetEvent *evt) {
    AppProdB *b = state->prod.b;
    if (b == NULL) {
        return;
    }
    uint64_t id = evt->data.scheduled_item.scheduled_id;
    size_t found = app_prod_b_find_scheduled(b, id);
    if (evt->data.scheduled_item.status != PROTO_SCHED_PENDING) {
        if (found < b->scheduled_count) {
            app_prod_b_remove_scheduled_idx(state, found);
        }
        state->needs_redraw = true;
        return;
    }
    if (found == b->scheduled_count) {
        if (b->scheduled_count >= APP_MAX_SCHEDULED || !app_prod_b_grow_scheduled(b, b->scheduled_count + 1u)) {
            return;
        }
        b->scheduled_count++;
        memset(&b->scheduled[found], 0, sizeof(b->scheduled[found]));
        b->scheduled[found].scheduled_id = id;
    }
    AppScheduledEntry *e = &b->scheduled[found];
    e->channel_id = evt->data.scheduled_item.channel_id;
    e->deliver_at_ms = evt->data.scheduled_item.deliver_at_ms;
    app_prod_b_claim_scheduled_body(state, e);
    state->needs_redraw = true;
}
