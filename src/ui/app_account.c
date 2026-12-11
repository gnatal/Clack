// Part 15: presence (away / do not disturb, automatic idle), @groups, and
// the routing of v14 account events. Account security (password, 2FA, key
// backup, device linking) lives in app_security.c; notifications and the
// Activity feed in app_notify.c.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "ui/app.h"
#include "ui/app_internal.h"
#include "ui/os_notify.h"

// ===========================================================================
// Lifetime
// ===========================================================================

ErrCode app_account_init(AppState *state) {
    memset(&state->notify, 0, sizeof(state->notify));
    memset(&state->sec, 0, sizeof(state->sec));
    state->notify.groups = calloc(APP_MAX_USER_GROUPS, sizeof(AppUserGroup));
    state->notify.activity = calloc(APP_ACTIVITY_MAX, sizeof(AppActivityItem));
    if (state->notify.groups == NULL || state->notify.activity == NULL) {
        free(state->notify.groups);
        free(state->notify.activity);
        state->notify.groups = NULL;
        state->notify.activity = NULL;
        return ERR_OUT_OF_MEMORY;
    }
    state->notify.chosen = PROTO_PRESENCE_ONLINE;
    state->notify.last_input_ms = (int64_t)SDL_GetTicks();
    state->notify.mention_dismissed_at = SIZE_MAX;
    app_notify_reload_keywords(state);
    return ERR_OK;
}

static void app_groups_clear(AppState *state) {
    for (size_t i = 0; i < state->notify.group_count; i++) {
        free(state->notify.groups[i].member_ids);
        state->notify.groups[i].member_ids = NULL;
    }
    state->notify.group_count = 0;
}

void app_account_shutdown(AppState *state) {
    if (state->notify.groups != NULL) {
        app_groups_clear(state);
    }
    free(state->notify.groups);
    free(state->notify.activity);
    state->notify.groups = NULL;
    state->notify.activity = NULL;
    app_sec_shutdown(state);
}

// ===========================================================================
// Presence
// ===========================================================================

ProtoPresence app_presence_effective(const AppState *state) {
    if (state->notify.chosen == PROTO_PRESENCE_ONLINE && state->notify.is_idle) {
        return PROTO_PRESENCE_AWAY;
    }
    return state->notify.chosen;
}

static void app_presence_sync(AppState *state) {
    ProtoPresence want = app_presence_effective(state);
    if (state->conn_status != CONN_STATUS_ONLINE || state->notify.sent == want) {
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_SET_PRESENCE;
    cmd.data.set_presence.presence = want;
    app_send_command(state, &cmd);
    state->notify.sent = want;
}

void app_presence_set(AppState *state, ProtoPresence presence) {
    if (presence == PROTO_PRESENCE_OFFLINE) {
        return;  // Only the hub says OFFLINE.
    }
    state->notify.chosen = presence;
    state->notify.is_idle = false;
    state->notify.last_input_ms = (int64_t)SDL_GetTicks();
    app_presence_sync(state);
    state->needs_redraw = true;
}

void app_presence_note_input(AppState *state) {
    state->notify.last_input_ms = (int64_t)SDL_GetTicks();
    if (state->notify.is_idle) {
        state->notify.is_idle = false;
        app_presence_sync(state);
        state->needs_redraw = true;
    }
}

// The system's idle clock is better than ours where the OS offers one: a
// person typing in another app is not away.
static int64_t app_presence_idle_for_ms(const AppState *state, int64_t now_ms) {
    int64_t ours = now_ms - state->notify.last_input_ms;
    int64_t system = os_notify_system_idle_ms();
    return (system >= 0 && system < ours) ? system : ours;
}

int64_t app_account_next_deadline_ms(const AppState *state) {
    int64_t due = -1;
    uint32_t idle_minutes = state->prefs.idle_minutes;
    if (idle_minutes > 0 && !state->notify.is_idle && state->conn_status == CONN_STATUS_ONLINE) {
        due = state->notify.last_input_ms + (int64_t)idle_minutes * 60000;
    }
    if (state->sec.link_stage != LINK_STAGE_IDLE && (due < 0 || state->sec.link_deadline_ms < due)) {
        due = state->sec.link_deadline_ms;
    }
    return due;
}

void app_account_tick(AppState *state, int64_t now_ms) {
    uint32_t idle_minutes = state->prefs.idle_minutes;
    if (idle_minutes > 0 && !state->notify.is_idle && state->conn_status == CONN_STATUS_ONLINE &&
        now_ms - state->notify.last_input_ms >= (int64_t)idle_minutes * 60000) {
        int64_t idle_for = app_presence_idle_for_ms(state, now_ms);
        if (idle_for >= (int64_t)idle_minutes * 60000) {
            state->notify.is_idle = true;
            app_presence_sync(state);
            state->needs_redraw = true;
        } else {
            state->notify.last_input_ms = now_ms - idle_for;  // Busy elsewhere: check again later.
        }
    }
    app_sec_tick(state, now_ms);
}

// ===========================================================================
// @groups
// ===========================================================================

const AppUserGroup *app_group_by_name(const AppState *state, StrSlice name) {
    for (size_t i = 0; i < state->notify.group_count; i++) {
        if (str_equals(str_from_cstr(state->notify.groups[i].name), name)) {
            return &state->notify.groups[i];
        }
    }
    return NULL;
}

bool app_group_has_member(const AppUserGroup *group, uint64_t user_id) {
    size_t lo = 0;
    size_t hi = group->member_count;
    while (lo < hi) {  // member_ids is ascending (the hub sends it so).
        size_t mid = lo + (hi - lo) / 2u;
        if (group->member_ids[mid] == user_id) {
            return true;
        }
        if (group->member_ids[mid] < user_id) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return false;
}

static AppUserGroup *app_group_by_id(AppState *state, uint64_t id) {
    for (size_t i = 0; i < state->notify.group_count; i++) {
        if (state->notify.groups[i].id == id) {
            return &state->notify.groups[i];
        }
    }
    return NULL;
}

static void app_group_remove(AppState *state, AppUserGroup *group) {
    size_t index = (size_t)(group - state->notify.groups);
    free(group->member_ids);
    size_t tail = state->notify.group_count - index - 1u;
    if (tail > 0) {
        memmove(group, group + 1, tail * sizeof(AppUserGroup));
    }
    state->notify.group_count--;
    memset(&state->notify.groups[state->notify.group_count], 0, sizeof(AppUserGroup));
}

static void app_on_user_group(AppState *state, NetEvent *evt) {
    AppUserGroup *group = app_group_by_id(state, evt->data.user_group.group_id);
    if (evt->data.user_group.is_deleted) {
        if (group != NULL) {
            app_group_remove(state, group);
        }
        return;
    }
    if (group == NULL) {
        if (state->notify.group_count >= APP_MAX_USER_GROUPS) {
            LOG_WARN("too many user groups; ignoring @%s", evt->data.user_group.name);
            return;
        }
        group = &state->notify.groups[state->notify.group_count++];
    }
    free(group->member_ids);
    group->id = evt->data.user_group.group_id;
    group->creator_id = evt->data.user_group.creator_id;
    snprintf(group->name, sizeof(group->name), "%s", evt->data.user_group.name);
    group->member_ids = evt->data.user_group.member_ids;  // Ownership moves here.
    group->member_count = evt->data.user_group.member_count;
    evt->data.user_group.member_ids = NULL;
    evt->data.user_group.member_count = 0;
}

// "ana, bo, @cy" -> ascending, de-duplicated ids of known users.
bool app_group_parse_members(const AppState *state, StrSlice csv, uint64_t *out, size_t cap,
                                    size_t *out_count, char *bad, size_t bad_cap) {
    size_t count = 0;
    size_t start = 0;
    for (size_t i = 0; i <= csv.len; i++) {
        if (i < csv.len && csv.ptr[i] != ',' && csv.ptr[i] != ' ') {
            continue;
        }
        StrSlice name = str_make(csv.ptr + start, i - start);
        start = i + 1u;
        if (name.len > 0 && name.ptr[0] == '@') {
            name = str_make(name.ptr + 1, name.len - 1u);
        }
        if (name.len == 0) {
            continue;
        }
        const DirUser *user = dir_find_user_by_name(&state->dir, name);
        if (user == NULL || user->is_deactivated || count >= cap) {
            snprintf(bad, bad_cap, "%.*s", (int)name.len, name.ptr);
            return false;
        }
        size_t at = 0;
        while (at < count && out[at] < user->id) {
            at++;
        }
        if (at < count && out[at] == user->id) {
            continue;
        }
        memmove(out + at + 1, out + at, (count - at) * sizeof(uint64_t));
        out[at] = user->id;
        count++;
    }
    *out_count = count;
    return true;
}

// Creates (group_id 0) or replaces a group. The hub answers with USER_GROUP.
bool app_group_save(AppState *state, uint64_t group_id, StrSlice name, StrSlice members_csv, char *error,
                    size_t error_cap) {
    static uint64_t ids[PROTO_MAX_GROUP_MEMBERS];
    size_t count = 0;
    char bad[PROTO_MAX_NAME_BYTES + 1] = {0};
    if (!app_group_parse_members(state, members_csv, ids, PROTO_MAX_GROUP_MEMBERS, &count, bad, sizeof(bad))) {
        snprintf(error, error_cap, "Unknown member: %s", bad);
        return false;
    }
    NetCommand cmd = {0};
    ErrCode err = net_command_make_user_group_set(group_id, false, name, ids, count, &cmd);
    if (err != ERR_OK) {
        snprintf(error, error_cap, "Group names use letters, digits, '.', '_' and '-' (and need a member).");
        return false;
    }
    app_send_command(state, &cmd);
    return true;
}

void app_group_delete(AppState *state, uint64_t group_id) {
    NetCommand cmd = {0};
    if (net_command_make_user_group_set(group_id, true, str_from_cstr(""), NULL, 0, &cmd) == ERR_OK) {
        app_send_command(state, &cmd);
    }
}

// ===========================================================================
// Connection lifecycle and events
// ===========================================================================

void app_account_on_welcome(AppState *state, const NetEvent *evt) {
    state->sec.account_flags = evt->data.welcome.account_flags;
    // Another device already published this account's identity: do not
    // replace it until we know whether ours is the same one.
    state->sec.is_identity_deferred = (state->sec.account_flags & PROTO_ACCOUNT_HAS_IDENTITY) != 0;
    state->sec.is_totp_retry = false;
    if (state->auth_mode == AUTH_MODE_TOTP) {
        state->auth_mode = AUTH_MODE_SIGN_IN;
    }
    app_groups_clear(state);  // The bootstrap sends every group again.
    state->notify.sent = PROTO_PRESENCE_ONLINE;  // The hub counts a new connection as online.
    app_presence_sync(state);
}

void app_account_on_disconnected(AppState *state) {
    state->notify.sent = PROTO_PRESENCE_OFFLINE;
    state->sec.pending = SEC_PENDING_NONE;
    app_sec_link_reset(state);
}

void app_account_on_net_event(AppState *state, NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_USER_GROUP:
        app_on_user_group(state, evt);
        break;
    case NET_EVT_PASSWORD_CHANGED:
    case NET_EVT_ACCOUNT_DELETED:
    case NET_EVT_TOTP:
    case NET_EVT_TOTP_CHALLENGE:
    case NET_EVT_KEY_BACKUP:
    case NET_EVT_DEVICE_LINK:
        app_sec_on_net_event(state, evt);
        break;
    default:
        break;
    }
    state->needs_redraw = true;
}
