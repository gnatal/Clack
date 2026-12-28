#include <stdio.h>
#include <time.h>

#include "core/endian.h"
#include "crypto/crypto.h"
#include "ui/app/apps/app_apps.h"
#include "ui/app/personal/app_productivity_internal.h"

#define APP_REMINDER_ID_MASK ((1ull << 48) - 1ull)

static uint64_t app_prod_b_random_id(void) {
    uint8_t buf[8] = {0};
    crypto_random_bytes(buf, sizeof(buf));
    uint64_t id = clack_read_u64_le(buf) & APP_REMINDER_ID_MASK;
    return (id == 0u) ? 1u : id;
}

static ReminderStatus app_prod_b_stored_status(uint8_t state) {
    switch (state) {
    case 1:  return REMINDER_COMPLETED;
    case 2:  return REMINDER_ARCHIVED;
    default: return REMINDER_PENDING;
    }
}

void app_prod_b_on_stored_reminder(const DbReminder *db_r, void *userdata) {
    AppState *state = userdata;
    if (state == NULL || state->prod.b == NULL || db_r == NULL) {
        return;
    }
    ReminderItem item = {
        .id = db_r->id,
        .channel_id = db_r->channel_id,
        .message_id = db_r->message_id,
        .fire_at_ms = db_r->remind_at_ms,
        .created_at_ms = db_r->created_at_ms,
        .status = app_prod_b_stored_status(db_r->state),
    };
    app_prod_b_copy_cstr(item.text, sizeof(item.text), str_from_cstr(db_r->text));
    reminders_upsert(&state->prod.b->reminders, &item);
    if (item.id >= state->prod.b->next_local_reminder_id) {
        state->prod.b->next_local_reminder_id = item.id + 1u;
    }
}

static void app_prod_b_confirm_reminder(AppState *state, const ReminderItem *item) {
    time_t secs = (time_t)(item->fire_at_ms / 1000);
    struct tm local = {0};
    char when[32] = "";
    if (localtime_r(&secs, &local) != NULL) {
        size_t len = strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &local);
        when[len] = '\0';
    }
    char message[REMINDER_MAX_TEXT_BYTES + 128u];
    snprintf(message, sizeof(message), "%s %s: %s", TR("Reminder set for"), when, item->text);
    app_apps_reply(state, state->active_channel_id, message);
}

static void app_prod_b_make_reminder_room(AppState *state) {
    ReminderTable *table = &state->prod.b->reminders;
    uint64_t id = reminders_evictable_id(table);
    if (id == 0) {
        return;
    }
    reminders_remove(table, id);
    if (state->store != NULL) {
        store_delete_reminder(state->store, id);
    }
}

static void app_prod_b_add_reminder(AppState *state, uint64_t channel_id, uint64_t message_id,
                                    int64_t fire_at_ms, StrSlice text) {
    AppProdB *b = state->prod.b;
    if (b == NULL) {
        return;
    }
    int64_t now_wall = app_prod_b_wall_ms();
    if (fire_at_ms <= now_wall || fire_at_ms - now_wall > REMINDER_MAX_AHEAD_MS) {
        app_apps_reply(state, state->active_channel_id,
                       TR("A reminder must be between now and 366 days ahead."));
        return;
    }
    ReminderItem item = {
        .id = app_prod_b_random_id(),
        .channel_id = channel_id,
        .message_id = message_id,
        .fire_at_ms = fire_at_ms,
        .created_at_ms = now_wall,
        .status = REMINDER_PENDING,
    };
    app_prod_b_copy_single_line(item.text, sizeof(item.text), text);
    if (item.text[0] == '\0') {
        snprintf(item.text, sizeof(item.text), "Message reminder");
    }
    app_prod_b_make_reminder_room(state);
    if (!reminders_upsert(&b->reminders, &item)) {
        app_apps_reply(state, state->active_channel_id,
                       TR("You have too many reminders. Remove one under Later first."));
        return;
    }
    app_prod_b_persist_reminder(state, &item);
    app_prod_b_push_personal_sync(state);
    app_prod_b_confirm_reminder(state, &item);
}

bool app_prod_try_remind_command(AppState *state, StrSlice text) {
    if (state == NULL || state->prod.b == NULL || !reminder_is_command(text)) {
        return false;
    }
    int64_t now_wall = app_prod_b_wall_ms();
    ReminderParsed parsed = {0};
    if (!reminder_parse_command(text, now_wall, &parsed)) {
        app_apps_reply(state, state->active_channel_id,
                       TR("Say when, then what: /remind 20m stretch, /remind 2h call Ana, /remind tomorrow at 9am standup"));
        return true;
    }
    app_prod_b_add_reminder(state, state->active_channel_id, 0u, parsed.fire_at_ms, parsed.text);
    input_edit_clear(&state->input);
    app_draft_save_active(state);
    return true;
}

void app_prod_open_remind_modal(AppState *state, uint32_t row) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    const ChatMessage *msg = app_prod_b_row(state, row);
    if (msg == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    b->msg_menu_message_id = 0;
    b->remind_channel_id = state->active_channel_id;
    b->remind_message_id = msg->id;
    app_prod_b_copy_single_line(b->remind_preview, sizeof(b->remind_preview),
                                mw_msg_body(&state->window, msg));
    if (b->remind_preview[0] == '\0' && msg->has_attachment) {
        const Attachment *att = mw_msg_attachment(&state->window, msg);
        if (att != NULL) {
            app_prod_b_copy_single_line(b->remind_preview, sizeof(b->remind_preview),
                                        str_from_cstr(att->name));
        }
    }
    state->modal = MODAL_REMIND;
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        input_edit_clear(&state->modal_inputs[i]);
    }
    state->modal_focus = 0;
    state->modal_error[0] = '\0';
    state->needs_redraw = true;
}

void app_prod_remind_preset(AppState *state, uint32_t preset_index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    int64_t now_wall = app_prod_b_wall_ms();
    int64_t fire_ms = 0;
    switch (preset_index) {
    case 0: fire_ms = now_wall + 20ll * 60ll * 1000ll; break;
    case 1: fire_ms = now_wall + 60ll * 60ll * 1000ll; break;
    case 2: fire_ms = now_wall + 3ll * 60ll * 60ll * 1000ll; break;
    case 3: fire_ms = reminder_tomorrow_9am_ms(now_wall); break;
    default: return;
    }
    app_prod_b_add_reminder(state, b->remind_channel_id, b->remind_message_id,
                            fire_ms, str_from_cstr(b->remind_preview));
    state->modal = MODAL_NONE;
    state->modal_error[0] = '\0';
}

void app_prod_remind_submit_custom(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    StrSlice spec = input_edit_trimmed(&state->modal_inputs[0]);
    int64_t now_wall = app_prod_b_wall_ms();
    int64_t fire_ms = 0;
    StrSlice rest = {0};
    if (!reminder_parse_time(spec, now_wall, &fire_ms, &rest)) {
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "Try 'in 20m', 'tomorrow at 9am', or 'YYYY-MM-DD HH:MM'.");
        state->needs_redraw = true;
        return;
    }
    StrSlice label = (rest.len > 0) ? rest : str_from_cstr(b->remind_preview);
    app_prod_b_add_reminder(state, b->remind_channel_id, b->remind_message_id, fire_ms, label);
    state->modal = MODAL_NONE;
    state->modal_error[0] = '\0';
}

int64_t app_prod_b_next_reminder_deadline_ms(const AppState *state, int64_t now_mono_ms) {
    if (state == NULL || state->prod.b == NULL) {
        return -1;
    }
    int64_t fire_wall = reminders_next_fire_wall_ms(&state->prod.b->reminders);
    if (fire_wall <= 0) {
        return -1;
    }
    int64_t now_wall = app_prod_b_wall_ms();
    if (now_wall <= 0 || fire_wall <= now_wall) {
        return now_mono_ms;
    }
    int64_t delta = fire_wall - now_wall;
    if (delta > 60000ll) {
        delta = 60000ll;
    }
    return now_mono_ms + delta;
}

static void app_prod_b_pick_next_due(AppProdB *b) {
    b->active_due_reminder_id = 0;
    for (uint32_t i = 0; i < b->reminders.count; i++) {
        if (b->reminders.items[i].status == REMINDER_DUE) {
            b->active_due_reminder_id = b->reminders.items[i].id;
            return;
        }
    }
}

void app_prod_b_check_reminders(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    int64_t now_wall = app_prod_b_wall_ms();
    if (now_wall <= 0) {
        return;
    }
    if (reminders_check_due(&b->reminders, now_wall) > 0u) {
        const ReminderItem *active = reminders_find_const(&b->reminders, b->active_due_reminder_id);
        if (active == NULL || active->status != REMINDER_DUE) {
            app_prod_b_pick_next_due(b);
        }
        state->needs_redraw = true;
    }
}

void app_prod_reminder_snooze(AppState *state, uint32_t snooze_mins) {
    if (state == NULL || state->prod.b == NULL || snooze_mins == 0) {
        return;
    }
    AppProdB *b = state->prod.b;
    uint64_t id = b->active_due_reminder_id;
    if (id == 0) {
        return;
    }
    int64_t next_wall = app_prod_b_wall_ms() + (int64_t)snooze_mins * 60ll * 1000ll;
    if (reminders_snooze(&b->reminders, id, next_wall)) {
        const ReminderItem *r = reminders_find_const(&b->reminders, id);
        if (r != NULL) {
            app_prod_b_persist_reminder(state, r);
        }
        app_prod_b_push_personal_sync(state);
        app_prod_b_pick_next_due(b);
        state->needs_redraw = true;
    }
}

void app_prod_reminder_complete(AppState *state, uint32_t index_or_active) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    uint64_t id = (index_or_active == UINT32_MAX)
                      ? b->active_due_reminder_id
                      : (index_or_active < b->reminders.count ? b->reminders.items[index_or_active].id : 0u);
    if (id == 0) {
        return;
    }
    if (reminders_complete(&b->reminders, id)) {
        const ReminderItem *r = reminders_find_const(&b->reminders, id);
        if (r != NULL) {
            app_prod_b_persist_reminder(state, r);
        }
        app_prod_b_push_personal_sync(state);
        if (id == b->active_due_reminder_id) {
            app_prod_b_pick_next_due(b);
        }
        state->needs_redraw = true;
    }
}

void app_prod_reminder_restore(AppState *state, uint32_t index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (index >= b->reminders.count) {
        return;
    }
    uint64_t id = b->reminders.items[index].id;
    if (!reminders_restore(&b->reminders, id)) {
        return;
    }
    const ReminderItem *r = reminders_find_const(&b->reminders, id);
    if (r != NULL) {
        app_prod_b_persist_reminder(state, r);
    }
    app_prod_b_push_personal_sync(state);
    app_prod_b_check_reminders(state);
    state->needs_redraw = true;
}

static void app_prod_b_archive_or_delete(AppState *state, const ReminderItem *item) {
    uint64_t id = item->id;
    ReminderTable *table = &state->prod.b->reminders;
    if (item->status != REMINDER_ARCHIVED) {
        reminders_archive(table, id);
        app_prod_b_persist_reminder(state, item);
        return;
    }
    reminders_remove(table, id);
    if (state->store != NULL) {
        store_delete_reminder(state->store, id);
    }
}

void app_prod_reminder_remove(AppState *state, uint32_t index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (index >= b->reminders.count) {
        return;
    }
    uint64_t id = b->reminders.items[index].id;
    app_prod_b_archive_or_delete(state, &b->reminders.items[index]);
    app_prod_b_push_personal_sync(state);
    if (id == b->active_due_reminder_id) {
        app_prod_b_pick_next_due(b);
    }
    state->needs_redraw = true;
}

void app_prod_reminder_jump(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    const ReminderItem *r = reminders_find_const(&state->prod.b->reminders,
                                                 state->prod.b->active_due_reminder_id);
    if (r == NULL || r->channel_id == 0) {
        return;
    }
    if (r->message_id != 0) {
        app_jump_to_message(state, r->channel_id, r->message_id);
    } else {
        app_switch_channel(state, r->channel_id);
    }
}
