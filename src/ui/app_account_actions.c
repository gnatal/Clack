// Part 15: what the Part 15 buttons do (components/account_views.c draws
// them), the Notifications tab's Save, and @name / #channel autocomplete.

#include <stdio.h>
#include <string.h>

#include "crypto/crypto.h"
#include "ui/app.h"
#include "ui/app_internal.h"

static StrSlice app_field(const AppState *state, uint32_t slot) {
    return input_edit_trimmed(&state->modal_inputs[slot % APP_MODAL_MAX_FIELDS]);
}

static void app_wipe_field(AppState *state, uint32_t slot) {
    InputEdit *edit = &state->modal_inputs[slot % APP_MODAL_MAX_FIELDS];
    crypto_wipe(edit, sizeof(*edit));
    input_edit_clear(edit);
}

static void app_wipe_security_fields(AppState *state) {
    for (uint32_t i = 0; i < (uint32_t)SECURITY_FIELD_COUNT; i++) {
        app_wipe_field(state, i);
    }
}

// ===========================================================================
// Settings: Notifications tab
// ===========================================================================

void app_settings_notify_submit(AppState *state) {
    state->modal_error[0] = '\0';
    StrSlice start = app_field(state, NOTIFY_FIELD_QUIET_START);
    StrSlice end = app_field(state, NOTIFY_FIELD_QUIET_END);
    if ((start.len > 0 || end.len > 0) && !app_prefs_set_quiet_hours(state, start, end)) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Quiet hours are two times like 22:00 and 08:00.");
        return;
    }
    if (!app_prefs_set_keywords(state, app_field(state, NOTIFY_FIELD_KEYWORDS))) {
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "Up to %u keywords of up to %u bytes each, separated by commas.", NOTIFY_MAX_KEYWORDS,
                 NOTIFY_MAX_KEYWORD_BYTES);
        return;
    }
    app_notice(state, "Notification settings saved.");
}

static void app_settings_fill(AppState *state, uint32_t slot, StrSlice text) {
    input_edit_clear(&state->modal_inputs[slot]);
    if (text.len > 0) {
        input_edit_insert(&state->modal_inputs[slot], text);
    }
}

// Opening the Notifications tab shows what is saved.
void app_settings_notify_fill(AppState *state) {
    char time_text[8];
    app_settings_fill(state, NOTIFY_FIELD_KEYWORDS, str_from_cstr(state->prefs.notify_keywords));
    snprintf(time_text, sizeof(time_text), "%02u:%02u", (unsigned)(state->prefs.quiet_start_min / 60u),
             (unsigned)(state->prefs.quiet_start_min % 60u));
    app_settings_fill(state, NOTIFY_FIELD_QUIET_START, str_from_cstr(time_text));
    snprintf(time_text, sizeof(time_text), "%02u:%02u", (unsigned)(state->prefs.quiet_end_min / 60u),
             (unsigned)(state->prefs.quiet_end_min % 60u));
    app_settings_fill(state, NOTIFY_FIELD_QUIET_END, str_from_cstr(time_text));
}

static void app_group_action(AppState *state, AccountAction action, uint32_t index) {
    if (action == ACCT_ACT_GROUP_SAVE) {
        uint64_t id = 0;
        const AppUserGroup *existing = app_group_by_name(state, app_field(state, NOTIFY_FIELD_GROUP_NAME));
        if (existing != NULL) {
            id = existing->id;  // Same name: replace its members.
        }
        char error[APP_MAX_NOTICE_BYTES];
        if (app_group_save(state, id, app_field(state, NOTIFY_FIELD_GROUP_NAME),
                           app_field(state, NOTIFY_FIELD_GROUP_MEMBERS), error, sizeof(error))) {
            app_wipe_field(state, NOTIFY_FIELD_GROUP_NAME);
            app_wipe_field(state, NOTIFY_FIELD_GROUP_MEMBERS);
            state->modal_error[0] = '\0';
        } else {
            snprintf(state->modal_error, sizeof(state->modal_error), "%s", error);
        }
        return;
    }
    if (index >= state->notify.group_count) {
        return;
    }
    const AppUserGroup *group = &state->notify.groups[index];
    if (action == ACCT_ACT_GROUP_DELETE) {
        app_group_delete(state, group->id);
        return;
    }
    char members[PROTO_MAX_GROUP_MEMBERS * 8u] = {0};  // Names are filled until it is full.
    size_t used = 0;
    for (size_t i = 0; i < group->member_count && used + PROTO_MAX_NAME_BYTES + 3u < sizeof(members); i++) {
        const DirUser *user = dir_find_user(&state->dir, group->member_ids[i]);
        if (user != NULL) {
            int n = snprintf(members + used, sizeof(members) - used, "%s%s", (used > 0) ? ", " : "", user->name);
            used += (n > 0) ? (size_t)n : 0u;
        }
    }
    app_settings_fill(state, NOTIFY_FIELD_GROUP_NAME, str_from_cstr(group->name));
    app_settings_fill(state, NOTIFY_FIELD_GROUP_MEMBERS, str_make(members, used));
}

// ===========================================================================
// Security tab
// ===========================================================================

static void app_security_action(AppState *state, AccountAction action) {
    StrSlice password = app_field(state, SECURITY_FIELD_PASSWORD);
    StrSlice code = app_field(state, SECURITY_FIELD_CODE);
    switch (action) {
    case ACCT_ACT_PASSWORD_CHANGE:
        app_sec_change_password(state, password, app_field(state, SECURITY_FIELD_NEW_PASSWORD),
                                app_field(state, SECURITY_FIELD_CONFIRM));
        break;
    case ACCT_ACT_TOTP_BEGIN:     app_sec_totp_begin(state, password); break;
    case ACCT_ACT_TOTP_CONFIRM:   app_sec_totp_confirm(state, code); break;
    case ACCT_ACT_TOTP_DISABLE:   app_sec_totp_disable(state, password, code); break;
    case ACCT_ACT_TOTP_DONE:      app_sec_totp_done(state); break;
    case ACCT_ACT_BACKUP_CREATE:  app_sec_backup_create(state); break;
    case ACCT_ACT_BACKUP_DONE:    app_sec_backup_done(state); break;
    case ACCT_ACT_BACKUP_DELETE:  app_sec_backup_delete(state); break;
    case ACCT_ACT_DELETE_ACCOUNT: app_sec_delete_account(state, password, code); break;
    default:                      return;
    }
    app_wipe_security_fields(state);  // Passwords never outlive the click.
}

// ===========================================================================
// Dispatch
// ===========================================================================

static void app_channel_action(AppState *state, AccountAction action, uint32_t param) {
    DirChannel *channel = dir_find_channel(&state->dir, state->notify.notify_channel_id);
    if (action == ACCT_ACT_CHANNEL_NOTIFY_OPEN) {
        const DirChannel *active = app_active_channel(state);
        if (active != NULL && state->modal == MODAL_NONE) {
            state->notify.notify_channel_id = active->id;
            state->modal = MODAL_CHANNEL_NOTIFY;
        }
        return;
    }
    if (channel == NULL) {
        return;
    }
    if (action == ACCT_ACT_CHANNEL_LEVEL && param < NOTIFY_LEVEL_COUNT) {
        app_notify_set_channel(state, channel->id, (NotifyLevel)param, channel->is_muted);
    } else if (action == ACCT_ACT_CHANNEL_MUTE) {
        app_notify_set_channel(state, channel->id, (NotifyLevel)channel->notify_level, !channel->is_muted);
    }
}

static void app_link_action(AppState *state, AccountAction action) {
    switch (action) {
    case ACCT_ACT_LINK_OPEN:
        state->modal = MODAL_DEVICE_LINK;
        state->modal_focus = 0;
        break;
    case ACCT_ACT_LINK_REQUEST:   app_sec_link_request(state); break;
    case ACCT_ACT_LINK_APPROVE:   app_sec_link_approve(state); break;
    case ACCT_ACT_LINK_CONFIRM:   app_sec_link_confirm(state); break;
    case ACCT_ACT_LINK_CANCEL:    app_sec_link_cancel(state); break;
    case ACCT_ACT_IDENTITY_RESET: app_sec_identity_reset(state); break;
    default:                      break;
    }
}

static void app_status_action(AppState *state, AccountAction action, uint32_t param) {
    switch (action) {
    case ACCT_ACT_STATUS_OPEN:
        if (state->modal == MODAL_NONE) {
            state->modal = MODAL_STATUS;
            app_status_open(state);
        }
        break;
    case ACCT_ACT_STATUS_CLEAR_CHOICE:
        if (param < (uint32_t)STATUS_CLEAR_COUNT) {
            state->notify.status_clear = (StatusClearChoice)param;
        }
        break;
    case ACCT_ACT_STATUS_CLEAR: app_status_clear(state); break;
    case ACCT_ACT_PRESENCE:
        if (param <= (uint32_t)PROTO_PRESENCE_DND) {
            app_presence_set(state, (ProtoPresence)param);
        }
        break;
    case ACCT_ACT_SNOOZE:       app_notify_snooze(state, param); break;
    default:                    break;
    }
}

static void app_activity_action(AppState *state, AccountAction action, uint32_t param) {
    switch (action) {
    case ACCT_ACT_ACTIVITY_TOGGLE:
        app_notify_open_activity(state, !state->notify.is_activity_open);
        if (state->notify.is_activity_open && state->prod.b != NULL) {
            state->prod.b->is_later_view_open = false;
            state->prod.b->is_scheduled_view_open = false;
            state->threads_view.is_active = false;
        }
        break;
    case ACCT_ACT_ACTIVITY_ITEM:     app_notify_open_activity_item(state, param); break;
    case ACCT_ACT_ACTIVITY_MARK_ALL: app_notify_mark_all_read(state); break;
    case ACCT_ACT_NOTIFY_TOGGLE:
        if (param <= (uint32_t)APP_NOTIFY_TOGGLE_QUIET) {
            app_prefs_toggle_notify(state, (AppNotifyToggle)param);
        }
        break;
    case ACCT_ACT_IDLE_CYCLE:        app_prefs_cycle_idle_minutes(state); break;
    default:                         break;
    }
}

void app_account_on_action(AppState *state, AccountAction action, uint32_t param) {
    switch (action) {
    case ACCT_ACT_STATUS_OPEN:
    case ACCT_ACT_STATUS_CLEAR_CHOICE:
    case ACCT_ACT_STATUS_CLEAR:
    case ACCT_ACT_PRESENCE:
    case ACCT_ACT_SNOOZE:
        app_status_action(state, action, param);
        break;
    case ACCT_ACT_CARD_MESSAGE: {
        uint64_t user_id = state->notify.card_user_id;
        state->modal = MODAL_NONE;
        app_open_dm(state, user_id);
        break;
    }
    case ACCT_ACT_CHANNEL_NOTIFY_OPEN:
    case ACCT_ACT_CHANNEL_LEVEL:
    case ACCT_ACT_CHANNEL_MUTE:
        app_channel_action(state, action, param);
        break;
    case ACCT_ACT_ACTIVITY_TOGGLE:
    case ACCT_ACT_ACTIVITY_ITEM:
    case ACCT_ACT_ACTIVITY_MARK_ALL:
    case ACCT_ACT_NOTIFY_TOGGLE:
    case ACCT_ACT_IDLE_CYCLE:
        app_activity_action(state, action, param);
        break;
    case ACCT_ACT_GROUP_SAVE:
    case ACCT_ACT_GROUP_EDIT:
    case ACCT_ACT_GROUP_DELETE:
        app_group_action(state, action, param);
        break;
    case ACCT_ACT_PASSWORD_CHANGE:
    case ACCT_ACT_TOTP_BEGIN:
    case ACCT_ACT_TOTP_CONFIRM:
    case ACCT_ACT_TOTP_DISABLE:
    case ACCT_ACT_TOTP_DONE:
    case ACCT_ACT_BACKUP_CREATE:
    case ACCT_ACT_BACKUP_DONE:
    case ACCT_ACT_BACKUP_DELETE:
    case ACCT_ACT_DELETE_ACCOUNT:
        app_security_action(state, action);
        break;
    case ACCT_ACT_LINK_OPEN:
    case ACCT_ACT_LINK_REQUEST:
    case ACCT_ACT_LINK_APPROVE:
    case ACCT_ACT_LINK_CONFIRM:
    case ACCT_ACT_LINK_CANCEL:
    case ACCT_ACT_IDENTITY_RESET:
        app_link_action(state, action);
        break;
    case ACCT_ACT_MENTION_PICK:
        app_mention_accept(state, param);
        break;
    }
    state->needs_redraw = true;
}

// ===========================================================================
// @name / #channel autocomplete
// ===========================================================================

typedef struct {
    int32_t score;
    const char *label;
    const char *detail;
} AppMentionCandidate;

static void app_mention_offer(AppMentionCandidate *best, uint32_t *count, AppMentionCandidate next) {
    if (next.score < 0) {
        return;
    }
    uint32_t at = *count;
    while (at > 0 && best[at - 1u].score < next.score) {
        at--;
    }
    if (at >= APP_MENTION_MAX_SUGGESTIONS) {
        return;
    }
    uint32_t last = (*count < APP_MENTION_MAX_SUGGESTIONS) ? *count : APP_MENTION_MAX_SUGGESTIONS - 1u;
    memmove(best + at + 1, best + at, (last - at) * sizeof(AppMentionCandidate));
    best[at] = next;
    if (*count < APP_MENTION_MAX_SUGGESTIONS) {
        (*count)++;
    }
}

static void app_mention_people(const AppState *state, StrSlice query, AppMentionCandidate *best, uint32_t *count) {
    static const char *const SPECIAL[3] = {"here", "channel", "everyone"};
    for (uint32_t i = 0; i < 3u; i++) {
        AppMentionCandidate c = {mention_fuzzy_score(query, str_from_cstr(SPECIAL[i])), SPECIAL[i], "notify"};
        c.score -= (c.score >= 0) ? 500 : 0;  // People first.
        app_mention_offer(best, count, c);
    }
    for (size_t i = 0; i < state->notify.group_count; i++) {
        const AppUserGroup *g = &state->notify.groups[i];
        app_mention_offer(best, count, (AppMentionCandidate){mention_fuzzy_score(query, str_from_cstr(g->name)),
                                                             g->name, "group"});
    }
    for (size_t i = 0; i < state->dir.user_count; i++) {
        const DirUser *u = &state->dir.users[i];
        if (u->is_deactivated) {
            continue;
        }
        int32_t by_name = mention_fuzzy_score(query, str_from_cstr(u->name));
        int32_t by_display = mention_fuzzy_score(query, str_from_cstr(u->display_name)) - 50;
        int32_t score = (by_name > by_display) ? by_name : by_display;
        app_mention_offer(best, count, (AppMentionCandidate){score, u->name, u->display_name});
    }
}

static void app_mention_channels(const AppState *state, StrSlice query, AppMentionCandidate *best,
                                 uint32_t *count) {
    for (size_t i = 0; i < state->dir.channel_count; i++) {
        const DirChannel *ch = &state->dir.channels[i];
        if (ch->dm_peer_id == 0) {
            app_mention_offer(best, count,
                              (AppMentionCandidate){mention_fuzzy_score(query, str_from_cstr(ch->name)), ch->name, ""});
        }
    }
}

bool app_mention_suggestions(const AppState *state, AppMentionSuggestions *out) {
    memset(out, 0, sizeof(*out));
    const InputEdit *input = &state->input;
    if (state->thread.is_open && state->thread.has_focus) {
        return false;
    }
    StrSlice query = {0};
    if (!mention_query_at(input_edit_text(input), input->cursor, &out->sigil, &out->start, &query) ||
        out->start == state->notify.mention_dismissed_at) {
        return false;
    }
    AppMentionCandidate best[APP_MENTION_MAX_SUGGESTIONS];
    uint32_t count = 0;
    if (out->sigil == '@') {
        app_mention_people(state, query, best, &count);
    } else {
        app_mention_channels(state, query, best, &count);
    }
    for (uint32_t i = 0; i < count; i++) {
        snprintf(out->labels[i], sizeof(out->labels[i]), "%s", best[i].label);
        snprintf(out->details[i], sizeof(out->details[i]), "%s", best[i].detail);
    }
    out->count = count;
    return count > 0;
}

void app_mention_accept(AppState *state, uint32_t index) {
    AppMentionSuggestions s;
    if (!app_mention_suggestions(state, &s) || index >= s.count) {
        return;
    }
    char text[PROTO_MAX_NAME_BYTES + 4];
    snprintf(text, sizeof(text), "%c%s ", s.sigil, s.labels[index]);
    InputEdit *input = &state->input;
    if (input_edit_select_range(input, s.start, input->cursor) || s.start == input->cursor) {
        input_edit_insert(input, str_from_cstr(text));
    }
    state->notify.mention_index = 0;
    app_draft_save_active(state);
    state->needs_redraw = true;
}

bool app_mention_handle_key(AppState *state, SDL_Keycode key) {
    AppMentionSuggestions s;
    if (!app_mention_suggestions(state, &s)) {
        state->notify.mention_index = 0;
        return false;
    }
    uint32_t current = state->notify.mention_index % s.count;
    switch (key) {
    case SDLK_UP:       state->notify.mention_index = (current + s.count - 1u) % s.count; break;
    case SDLK_DOWN:     state->notify.mention_index = (current + 1u) % s.count; break;
    case SDLK_TAB:
    case SDLK_RETURN:
    case SDLK_KP_ENTER: app_mention_accept(state, current); break;
    case SDLK_ESCAPE:   state->notify.mention_dismissed_at = s.start; break;
    default:            return false;
    }
    state->needs_redraw = true;
    return true;
}
