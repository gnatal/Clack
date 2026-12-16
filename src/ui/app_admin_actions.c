// Part 21: Admin Console requests. Each button becomes one PACKET_ADMIN;
// the hub answers with ADMIN_RESULT (and list rows), handled in app_admin.c.

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crypto/crypto.h"
#include "ui/app_internal.h"

// ===========================================================================
// Sending
// ===========================================================================

static bool app_admin_online(AppState *state) {
    if (state->conn_status != CONN_STATUS_ONLINE) {
        snprintf(state->admin->result, sizeof(state->admin->result), "Not connected.");
        state->admin->is_result_error = true;
        return false;
    }
    return true;
}

static void app_admin_send(AppState *state, ProtoAdminOp op, uint64_t target, uint64_t target2, uint32_t value,
                           StrSlice text) {
    if (!app_admin_online(state)) {
        return;
    }
    NetCommand cmd = {0};
    ErrCode err = net_command_make_admin(op, target, target2, value, text, &cmd);
    if (err != ERR_OK) {
        snprintf(state->admin->result, sizeof(state->admin->result), "Invalid request (%s).", err_str(err));
        state->admin->is_result_error = true;
        return;
    }
    state->admin->is_busy = true;
    state->admin->pending_op = op;
    state->admin->result[0] = '\0';
    app_send_command(state, &cmd);
}

static void app_admin_simple(AppState *state, ProtoAdminOp op, uint64_t target, uint32_t value) {
    app_admin_send(state, op, target, 0, value, str_make("", 0));
}

// A whole number from a field; false (with a message) when it is not one.
static bool app_admin_field_u32(AppState *state, uint32_t slot, uint32_t max, bool allow_empty, uint32_t *out) {
    StrSlice text = input_edit_trimmed(&state->modal_inputs[slot]);
    *out = 0;
    if (text.len == 0) {
        return allow_empty;
    }
    char buf[16];
    if (text.len >= sizeof(buf)) {
        return false;
    }
    memcpy(buf, text.ptr, text.len);
    buf[text.len] = '\0';
    char *end = NULL;
    errno = 0;
    unsigned long v = strtoul(buf, &end, 10);
    if (errno != 0 || end == buf || *end != '\0' || buf[0] == '-' || v > max) {
        snprintf(state->admin->result, sizeof(state->admin->result), "Enter a whole number from 0 to %u.", max);
        state->admin->is_result_error = true;
        return false;
    }
    *out = (uint32_t)v;
    return true;
}

// ===========================================================================
// Tabs
// ===========================================================================

static void app_admin_load_users(AppState *state, uint64_t after_id) {
    AppAdmin *admin = state->admin;
    if (after_id == 0) {
        admin->user_count = 0;
        admin->has_more_users = false;
    }
    app_admin_send(state, PROTO_ADMIN_LIST_USERS, after_id, 0, 0, input_edit_trimmed(&state->modal_inputs[0]));
}

static void app_admin_load_audit(AppState *state, uint64_t before_id) {
    if (before_id == 0) {
        state->admin->audit_count = 0;
        state->admin->has_more_audit = false;
    }
    app_admin_simple(state, PROTO_ADMIN_AUDIT_QUERY, before_id, APP_ADMIN_AUDIT_PAGE);
}

static void app_admin_load_reports(AppState *state) {
    crypto_wipe(state->admin->reports, sizeof(state->admin->reports));
    state->admin->report_count = 0;
    app_admin_simple(state, PROTO_ADMIN_REPORT_LIST, 0, state->admin->should_show_resolved ? 1u : 0u);
}

static void app_admin_load_channels(AppState *state) {
    if (state->chan == NULL) {
        return;
    }
    state->chan->directory_count = 0;
    state->chan->is_directory_loading = true;
    app_admin_simple(state, PROTO_ADMIN_LIST_CHANNELS, 0, 0);
}

static void app_admin_load_tab(AppState *state) {
    AppAdmin *admin = state->admin;
    switch (admin->tab) {
    case ADMIN_TAB_USERS:      app_admin_load_users(state, 0); break;
    case ADMIN_TAB_CHANNELS:   app_admin_load_channels(state); break;
    case ADMIN_TAB_STORAGE:    app_admin_simple(state, PROTO_ADMIN_STORAGE_STATS, 0, 0); break;
    case ADMIN_TAB_MODERATION: app_admin_load_reports(state); break;
    case ADMIN_TAB_AUDIT:      app_admin_load_audit(state, 0); break;
    case ADMIN_TAB_COMPLIANCE:
        admin->barrier_count = 0;
        admin->is_listing_barriers = true;
        app_admin_simple(state, PROTO_ADMIN_LIST_BARRIERS, 0, 0);
        break;
    case ADMIN_TAB_INVITES:
    case ADMIN_TAB_EMOTES:
    case ADMIN_TAB_COUNT:
        break;
    }
}

static void app_admin_set_tab(AppState *state, AdminTab tab) {
    if (tab >= ADMIN_TAB_COUNT) {
        return;
    }
    for (uint32_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        input_edit_clear(&state->modal_inputs[i]);
    }
    state->modal_focus = 0;
    state->admin->tab = tab;
    state->admin->result[0] = '\0';
    app_admin_load_tab(state);
}

void app_admin_open(AppState *state) {
    if (state->admin == NULL) {
        return;
    }
    if (!app_is_admin(state)) {
        app_notice(state, "Only workspace admins and owners can open the Admin Console.");
        return;
    }
    app_modal_open(state, MODAL_ADMIN);
    app_admin_set_tab(state, state->admin->tab);
}

uint32_t app_admin_field_count(const AppState *state) {
    if (state->admin == NULL) {
        return 0;
    }
    if (state->modal == MODAL_REPORT) {
        return 1;  // Note.
    }
    switch (state->admin->tab) {
    case ADMIN_TAB_USERS:      return 2;  // Search, quota MiB.
    case ADMIN_TAB_CHANNELS:   return 3;  // Filter, manager name, retention days.
    case ADMIN_TAB_EMOTES:     return 1;  // New name.
    case ADMIN_TAB_STORAGE:    return 2;  // Retention days, default quota MiB.
    case ADMIN_TAB_MODERATION: return 1;  // Note to the author (warn).
    case ADMIN_TAB_COMPLIANCE: return 2;  // Two user group names.
    case ADMIN_TAB_INVITES:
    case ADMIN_TAB_AUDIT:
    case ADMIN_TAB_COUNT:      return 0;
    }
    return 0;
}

void app_admin_submit(AppState *state) {
    if (state->modal == MODAL_REPORT) {
        app_report_submit(state);
        return;
    }
    if (state->admin->tab == ADMIN_TAB_USERS) {
        app_admin_load_users(state, 0);  // Enter in the search field.
    }
}

// ===========================================================================
// After a change
// ===========================================================================

static void app_admin_format_done(AppState *state, ProtoAdminOp op, const NetEvent *evt) {
    AppAdmin *admin = state->admin;
    admin->is_result_error = false;
    switch (op) {
    case PROTO_ADMIN_EXPORT:
        snprintf(admin->result, sizeof(admin->result), "Export written to the server's export folder: %s (%llu KiB).",
                 evt->data.admin_result.text, (unsigned long long)(evt->data.admin_result.value / 1024u));
        break;
    case PROTO_ADMIN_RUN_RETENTION:
        snprintf(admin->result, sizeof(admin->result), "Retention ran: %llu messages and %llu KiB removed.",
                 (unsigned long long)evt->data.admin_result.target_id,
                 (unsigned long long)(evt->data.admin_result.value / 1024u));
        break;
    default:
        snprintf(admin->result, sizeof(admin->result), "Done.");
        break;
    }
}

void app_admin_after_success(AppState *state, ProtoAdminOp op, const NetEvent *evt) {
    app_admin_format_done(state, op, evt);
    switch (op) {
    case PROTO_ADMIN_SET_ROLE:
    case PROTO_ADMIN_DEACTIVATE:
    case PROTO_ADMIN_REACTIVATE:
    case PROTO_ADMIN_REVOKE_SESSIONS:
        app_admin_load_users(state, 0);
        break;
    case PROTO_ADMIN_SET_QUOTA:
    case PROTO_ADMIN_SET_RETENTION:
    case PROTO_ADMIN_RUN_RETENTION:
    case PROTO_ADMIN_SET_EMOJI_POLICY:
        if (state->admin->tab == ADMIN_TAB_USERS) {
            app_admin_load_users(state, 0);
        } else if (state->admin->tab == ADMIN_TAB_STORAGE) {
            app_admin_simple(state, PROTO_ADMIN_STORAGE_STATS, 0, 0);
        }
        break;
    case PROTO_ADMIN_CHANNEL_ARCHIVE:
    case PROTO_ADMIN_CHANNEL_DELETE:
        app_admin_load_channels(state);
        break;
    case PROTO_ADMIN_REPORT_RESOLVE:
        app_admin_load_reports(state);
        break;
    case PROTO_ADMIN_BARRIER_SET:
        app_admin_load_tab(state);
        break;
    default:
        break;
    }
    // A refresh started above keeps the "Done." line until its answer.
}

// ===========================================================================
// Buttons
// ===========================================================================

static void app_admin_user_action(AppState *state, AdminAction action, uint32_t param) {
    uint64_t user = state->admin->selected_user_id;
    if (user == 0) {
        return;
    }
    switch (action) {
    case ADM_ACT_USER_ROLE:       app_admin_simple(state, PROTO_ADMIN_SET_ROLE, user, param); break;
    case ADM_ACT_USER_DEACTIVATE: app_admin_simple(state, PROTO_ADMIN_DEACTIVATE, user, 0); break;
    case ADM_ACT_USER_REACTIVATE: app_admin_simple(state, PROTO_ADMIN_REACTIVATE, user, 0); break;
    case ADM_ACT_USER_RESET_CODE: app_admin_simple(state, PROTO_ADMIN_RESET_CODE, user, 0); break;
    case ADM_ACT_USER_REVOKE:     app_admin_simple(state, PROTO_ADMIN_REVOKE_SESSIONS, user, 0); break;
    case ADM_ACT_USER_EXPORT:     app_admin_simple(state, PROTO_ADMIN_EXPORT, user, 0); break;
    case ADM_ACT_USER_QUOTA: {
        uint32_t mib = 0;
        if (app_admin_field_u32(state, 1, 1024u * 1024u, true, &mib)) {
            app_admin_simple(state, PROTO_ADMIN_SET_QUOTA, user, mib);
        }
        break;
    }
    default:
        break;
    }
}

static void app_admin_manager(AppState *state, uint64_t channel, uint32_t is_add) {
    StrSlice name = input_edit_trimmed(&state->modal_inputs[1]);
    if (name.len > 0 && name.ptr[0] == '@') {
        name = str_make(name.ptr + 1, name.len - 1u);
    }
    const DirUser *user = dir_find_user_by_name(&state->dir, name);
    if (user == NULL) {
        snprintf(state->admin->result, sizeof(state->admin->result), "Type the manager's user name first.");
        state->admin->is_result_error = true;
        return;
    }
    app_admin_send(state, PROTO_ADMIN_CHANNEL_MANAGER, channel, user->id, is_add, str_make("", 0));
}

static void app_admin_channel_action(AppState *state, AdminAction action, uint32_t param) {
    uint64_t channel = state->admin->selected_channel_id;
    if (channel == 0) {
        return;
    }
    switch (action) {
    case ADM_ACT_CHANNEL_POSTING: app_admin_simple(state, PROTO_ADMIN_CHANNEL_POSTING, channel, param); break;
    case ADM_ACT_CHANNEL_ARCHIVE: app_admin_simple(state, PROTO_ADMIN_CHANNEL_ARCHIVE, channel, param); break;
    case ADM_ACT_CHANNEL_DELETE:  app_admin_simple(state, PROTO_ADMIN_CHANNEL_DELETE, channel, 0); break;
    case ADM_ACT_CHANNEL_MANAGER: app_admin_manager(state, channel, param); break;
    case ADM_ACT_CHANNEL_RETENTION: {
        uint32_t days = 0;
        if (app_admin_field_u32(state, 2, PROTO_MAX_RETENTION_DAYS, true, &days)) {
            app_admin_simple(state, PROTO_ADMIN_SET_RETENTION, channel, days);  // Empty: follow workspace.
        }
        break;
    }
    default:
        break;
    }
}

static void app_admin_emote_action(AppState *state, AdminAction action) {
    uint64_t emote = state->admin->selected_emote_id;
    if (emote == 0) {
        return;
    }
    if (action == ADM_ACT_EMOTE_DELETE) {
        app_admin_simple(state, PROTO_ADMIN_EMOTE_DELETE, emote, 0);
        state->admin->selected_emote_id = 0;
    } else {
        StrSlice name = input_edit_trimmed(&state->modal_inputs[0]);
        app_admin_send(state, PROTO_ADMIN_EMOTE_RENAME, emote, 0, 0, name);
    }
}

static void app_admin_storage_action(AppState *state, AdminAction action) {
    uint32_t value = 0;
    if (action == ADM_ACT_RETENTION_SAVE && app_admin_field_u32(state, 0, PROTO_MAX_RETENTION_DAYS, false, &value)) {
        app_admin_simple(state, PROTO_ADMIN_SET_RETENTION, 0, value);  // 0: keep forever.
    } else if (action == ADM_ACT_DEFAULT_QUOTA && app_admin_field_u32(state, 1, 1024u * 1024u, false, &value)) {
        app_admin_simple(state, PROTO_ADMIN_SET_QUOTA, 0, value);
    } else if (action == ADM_ACT_RUN_GC) {
        app_admin_simple(state, PROTO_ADMIN_RUN_RETENTION, 0, 0);
    } else if (action == ADM_ACT_EXPORT_WORKSPACE) {
        app_admin_simple(state, PROTO_ADMIN_EXPORT, 0, 0);
    }
}

static void app_admin_resolve(AppState *state, uint32_t action) {
    uint64_t report = state->admin->selected_report_id;
    if (report == 0) {
        return;
    }
    app_admin_send(state, PROTO_ADMIN_REPORT_RESOLVE, report, 0, action,
                   input_edit_trimmed(&state->modal_inputs[0]));
    state->admin->selected_report_id = 0;
}

static void app_admin_barrier(AppState *state, uint32_t is_set) {
    const AppUserGroup *a = app_group_by_name(state, input_edit_trimmed(&state->modal_inputs[0]));
    const AppUserGroup *b = app_group_by_name(state, input_edit_trimmed(&state->modal_inputs[1]));
    if (a == NULL || b == NULL || a->id == b->id) {
        snprintf(state->admin->result, sizeof(state->admin->result), "Type the names of two different user groups.");
        state->admin->is_result_error = true;
        return;
    }
    app_admin_send(state, PROTO_ADMIN_BARRIER_SET, a->id, b->id, is_set, str_make("", 0));
}

static void app_admin_select(AppState *state, AdminAction action, uint32_t param) {
    AppAdmin *admin = state->admin;
    if (action == ADM_ACT_USER_SELECT && param < admin->user_count) {
        admin->selected_user_id = admin->users[param].user_id;
    } else if (action == ADM_ACT_CHANNEL_SELECT && state->chan != NULL && param < state->chan->directory_count) {
        admin->selected_channel_id = state->chan->directory[param].id;
    } else if (action == ADM_ACT_EMOTE_SELECT) {
        const Emote *e = emote_table_at_const(&state->emotes, param);
        admin->selected_emote_id = (e != NULL) ? e->id : 0;
    } else if (action == ADM_ACT_REPORT_SELECT && param < admin->report_count) {
        admin->selected_report_id = admin->reports[param].report_id;
    }
}

void app_admin_on_action(AppState *state, AdminAction action, uint32_t param) {
    AppAdmin *admin = state->admin;
    if (admin == NULL) {
        return;
    }
    state->needs_redraw = true;
    switch (action) {
    case ADM_ACT_OPEN:                app_admin_open(state); break;
    case ADM_ACT_TAB:                 app_admin_set_tab(state, (AdminTab)param); break;
    case ADM_ACT_REFRESH:             app_admin_load_tab(state); break;
    case ADM_ACT_MORE:
        if (admin->tab == ADMIN_TAB_USERS && admin->has_more_users) {
            app_admin_load_users(state, admin->users_cursor);
        }
        break;
    case ADM_ACT_AUDIT_OLDER:
        if (admin->has_more_audit) {
            app_admin_load_audit(state, admin->audit_cursor);
        }
        break;
    case ADM_ACT_USER_SELECT:
    case ADM_ACT_CHANNEL_SELECT:
    case ADM_ACT_EMOTE_SELECT:
    case ADM_ACT_REPORT_SELECT:       app_admin_select(state, action, param); break;
    case ADM_ACT_USER_ROLE:
    case ADM_ACT_USER_DEACTIVATE:
    case ADM_ACT_USER_REACTIVATE:
    case ADM_ACT_USER_RESET_CODE:
    case ADM_ACT_USER_REVOKE:
    case ADM_ACT_USER_QUOTA:
    case ADM_ACT_USER_EXPORT:         app_admin_user_action(state, action, param); break;
    case ADM_ACT_CHANNEL_POSTING:
    case ADM_ACT_CHANNEL_ARCHIVE:
    case ADM_ACT_CHANNEL_DELETE:
    case ADM_ACT_CHANNEL_MANAGER:
    case ADM_ACT_CHANNEL_RETENTION:   app_admin_channel_action(state, action, param); break;
    case ADM_ACT_INVITE_CREATE:       app_workspace_create_invite(state); break;
    case ADM_ACT_EMOTE_DELETE:
    case ADM_ACT_EMOTE_RENAME:        app_admin_emote_action(state, action); break;
    case ADM_ACT_EMOJI_POLICY:        app_admin_simple(state, PROTO_ADMIN_SET_EMOJI_POLICY, 0, param); break;
    case ADM_ACT_RETENTION_SAVE:
    case ADM_ACT_DEFAULT_QUOTA:
    case ADM_ACT_RUN_GC:
    case ADM_ACT_EXPORT_WORKSPACE:    app_admin_storage_action(state, action); break;
    case ADM_ACT_REPORT_RESOLVE:      app_admin_resolve(state, param); break;
    case ADM_ACT_REPORT_SHOW_RESOLVED:
        admin->should_show_resolved = !admin->should_show_resolved;
        app_admin_load_reports(state);
        break;
    case ADM_ACT_BARRIER_SET:         app_admin_barrier(state, param); break;
    case ADM_ACT_REPORT_REASON:
        if (param >= (uint32_t)PROTO_REPORT_SPAM && param <= (uint32_t)PROTO_REPORT_OTHER) {
            admin->report_reason = (ProtoReportReason)param;
        }
        break;
    }
}
