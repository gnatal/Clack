#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/i18n.h"
#include "core/log.h"
#include "ui/app/app.h"
#include "ui/app/app_internal.h"
#include "ui/platform/os_notify.h"

#define APP_NOTIFY_FRESH_MS (2 * 60 * 1000)
#define APP_NOTIFY_MAX_SELF_GROUPS 32u

static void app_notify_log_store(ErrCode err) {
    if (err != ERR_OK) {
        LOG_ERROR("could not queue a local write: %s", err_str(err));
    }
}

static int64_t app_notify_wall_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

static int32_t app_notify_local_minute(int64_t wall_ms) {
    time_t secs = (time_t)(wall_ms / 1000);
    struct tm local = {0};
    if (localtime_r(&secs, &local) == NULL) {
        return 0;
    }
    return (int32_t)(local.tm_hour * 60 + local.tm_min);
}

void app_notify_reload_keywords(AppState *state) {
    if (!keyword_list_parse(str_from_cstr(state->prefs.notify_keywords), &state->notify.keywords)) {
        memset(&state->notify.keywords, 0, sizeof(state->notify.keywords));
    }
}

void app_notify_on_stored_prefs(const DbChannelPrefs *prefs, void *userdata) {
    AppState *state = userdata;
    DirChannel *channel = dir_find_channel(&state->dir, prefs->channel_id);
    if (channel != NULL && prefs->notify_level < NOTIFY_LEVEL_COUNT) {
        channel->notify_level = prefs->notify_level;
        channel->is_muted = prefs->is_muted;
    }
}

static bool app_activity_ensure(AppState *state) {
    if (state->notify.activity != NULL) {
        return true;
    }
    state->notify.activity = calloc(APP_ACTIVITY_MAX, sizeof(AppActivityItem));
    return state->notify.activity != NULL;
}

void app_notify_on_stored_activity(const DbActivity *activity, void *userdata) {
    AppState *state = userdata;
    if (state->notify.activity_count >= APP_ACTIVITY_MAX || !app_activity_ensure(state)) {
        return;
    }
    AppActivityItem *item = &state->notify.activity[state->notify.activity_count++];
    item->message_id = activity->message_id;
    item->channel_id = activity->channel_id;
    item->author_id = activity->author_id;
    item->kind = (AppActivityKind)activity->kind;
    item->at_ms = activity->at_ms;
    item->is_read = activity->is_read;
    snprintf(item->preview, sizeof(item->preview), "%s", activity->preview);
    DirChannel *channel = dir_find_channel(&state->dir, activity->channel_id);
    if (channel != NULL && !activity->is_read && channel->dm_peer_id == 0) {
        channel->mention_count++;
    }
}

void app_notify_set_channel(AppState *state, uint64_t channel_id, NotifyLevel level, bool is_muted) {
    DirChannel *channel = dir_find_channel(&state->dir, channel_id);
    if (channel == NULL || (uint32_t)level >= NOTIFY_LEVEL_COUNT) {
        return;
    }
    channel->notify_level = (uint8_t)level;
    channel->is_muted = is_muted;
    DbChannelPrefs prefs = {.channel_id = channel_id, .notify_level = (uint8_t)level, .is_muted = is_muted};
    app_notify_log_store(store_set_channel_prefs(state->store, &prefs));
    state->needs_redraw = true;
}

bool app_notify_is_dnd(const AppState *state) {
    DndSchedule dnd = {
        .has_quiet_hours = state->prefs.quiet_hours,
        .quiet_start_min = state->prefs.quiet_start_min,
        .quiet_end_min = state->prefs.quiet_end_min,
        .snooze_until_ms = (int64_t)state->prefs.dnd_until_s * 1000,
    };
    int64_t now = app_notify_wall_ms();
    return state->notify.chosen == PROTO_PRESENCE_DND || dnd_is_active(&dnd, now, app_notify_local_minute(now));
}

void app_notify_snooze(AppState *state, uint32_t minutes) {
    uint32_t until = 0;
    if (minutes > 0) {
        until = (uint32_t)(app_notify_wall_ms() / 1000) + minutes * 60u;
    }
    app_prefs_set_dnd_until(state, until);
    os_notify_set_dnd(state->notify.os, minutes > 0);
}

static uint32_t app_notify_hits(const AppState *state, StrSlice body) {
    StrSlice groups[APP_NOTIFY_MAX_SELF_GROUPS];
    size_t group_count = 0;
    for (size_t i = 0; i < state->notify.group_count && group_count < APP_NOTIFY_MAX_SELF_GROUPS; i++) {
        if (app_group_has_member(&state->notify.groups[i], state->self_user_id)) {
            groups[group_count++] = str_from_cstr(state->notify.groups[i].name);
        }
    }
    MentionSelf self = {
        .self_name = str_from_cstr(state->config.user_name),
        .group_names = groups,
        .group_count = group_count,
        .is_online = app_presence_effective(state) == PROTO_PRESENCE_ONLINE,
    };
    return mention_hits_self(body, &self);
}

static void app_activity_push(AppState *state, const AppActivityItem *item) {
    if (!app_activity_ensure(state)) {
        return;
    }
    AppActivityItem *list = state->notify.activity;
    for (size_t i = 0; i < state->notify.activity_count; i++) {
        if (list[i].message_id == item->message_id) {
            return;
        }
    }
    size_t keep = state->notify.activity_count;
    if (keep >= APP_ACTIVITY_MAX) {
        keep = APP_ACTIVITY_MAX - 1u;
    }
    memmove(list + 1, list, keep * sizeof(AppActivityItem));
    list[0] = *item;
    state->notify.activity_count = keep + 1u;
    DbActivity row = {
        .message_id = item->message_id,
        .channel_id = item->channel_id,
        .author_id = item->author_id,
        .kind = (uint8_t)item->kind,
        .at_ms = item->at_ms,
        .is_read = item->is_read,
    };
    snprintf(row.preview, sizeof(row.preview), "%s", item->preview);
    app_notify_log_store(store_add_activity(state->store, &row));
}

static void app_activity_preview(StrSlice body, bool has_attachment, char *out, size_t cap) {
    if (body.len == 0) {
        snprintf(out, cap, "%s", has_attachment ? "Sent a file" : "Encrypted message");
        return;
    }
    size_t n = utf8_floor_boundary(body.ptr, body.len, cap - 1u);
    for (size_t i = 0; i < n; i++) {
        char c = body.ptr[i];
        out[i] = (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
    }
    out[n] = '\0';
}

uint32_t app_notify_unread_activity(const AppState *state) {
    uint32_t count = 0;
    for (size_t i = 0; i < state->notify.activity_count; i++) {
        count += state->notify.activity[i].is_read ? 0u : 1u;
    }
    return count;
}

static void app_activity_mark_read(AppState *state, AppActivityItem *item) {
    if (item->is_read) {
        return;
    }
    item->is_read = true;
    app_notify_log_store(store_mark_activity_read(state->store, item->message_id));
    DirChannel *channel = dir_find_channel(&state->dir, item->channel_id);
    if (channel != NULL && channel->mention_count > 0) {
        channel->mention_count--;
    }
}

void app_notify_open_activity(AppState *state, bool is_open) {
    app_alt_view_set(state, &state->notify.is_activity_open, is_open);
}

void app_notify_open_activity_item(AppState *state, size_t index) {
    if (index >= state->notify.activity_count) {
        return;
    }
    AppActivityItem item = state->notify.activity[index];
    app_activity_mark_read(state, &state->notify.activity[index]);
    app_jump_to_message(state, item.channel_id, item.message_id);
}

void app_notify_mark_all_read(AppState *state) {
    for (size_t i = 0; i < state->notify.activity_count; i++) {
        state->notify.activity[i].is_read = true;
    }
    for (size_t i = 0; i < state->dir.channel_count; i++) {
        state->dir.channels[i].mention_count = 0;
    }
    app_notify_log_store(store_mark_activity_read(state->store, 0));
    state->needs_redraw = true;
}

void app_notify_on_channel_open(AppState *state, DirChannel *channel) {
    if (channel == NULL || channel->mention_count == 0) {
        return;
    }
    for (size_t i = 0; i < state->notify.activity_count; i++) {
        if (state->notify.activity[i].channel_id == channel->id) {
            app_activity_mark_read(state, &state->notify.activity[i]);
        }
    }
    channel->mention_count = 0;
}

uint32_t app_notify_badge_count(const AppState *state) {
    uint32_t count = 0;
    for (size_t i = 0; i < state->dir.channel_count; i++) {
        const DirChannel *channel = &state->dir.channels[i];
        if (channel->is_muted) {
            continue;
        }
        count += (channel->dm_peer_id != 0) ? channel->unread_count : channel->mention_count;
    }
    return count;
}

static bool app_notify_is_viewing(const AppState *state, const DirChannel *channel) {
    SDL_Window *window = (state->renderer != NULL) ? SDL_GetRenderWindow(state->renderer) : NULL;
    bool has_focus = window != NULL && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) != 0;
    return has_focus && channel->id == state->active_channel_id && !app_alt_view_is_open(state);
}

static void app_notify_alert(AppState *state, const AppIncoming *msg, const NotifyDecision *decision) {
    const DirUser *author = dir_find_user(&state->dir, msg->author_id);
    const char *who = dir_user_label(author);
    char title[160];
    if (msg->channel->dm_peer_id != 0) {
        snprintf(title, sizeof(title), "%s", who);
    } else {
        snprintf(title, sizeof(title), "#%s: %s", msg->channel->name, who);
    }
    char body[APP_ACTIVITY_PREVIEW_MAX + 1];
    if (state->prefs.notify_previews) {
        app_activity_preview(msg->body, msg->has_attachment, body, sizeof(body));
    } else {
        snprintf(body, sizeof(body), "New message");
    }
    OsNotifyTarget target = {.channel_id = msg->channel->id, .message_id = msg->message_id};
    os_notify_banner_for(state->notify.os, str_from_cstr(title), str_from_cstr(body), target);
    os_notify_attention(state->notify.os);
    if (decision->should_sound) {
        os_notify_sound(state->notify.os);
    }
}

static bool app_notify_is_reply_to_self(const AppState *state, uint64_t parent_id) {
    if (parent_id == 0 || state->self_user_id == 0) {
        return false;
    }
    int64_t row = mw_find(&state->window, parent_id);
    if (row >= 0 && state->window.items[row].author_id == state->self_user_id) {
        return true;
    }
    if (state->thread.is_open && state->thread.root_id == parent_id) {
        int64_t trow = mw_find(&state->thread.window, parent_id);
        if (trow >= 0 && state->thread.window.items[trow].author_id == state->self_user_id) {
            return true;
        }
    }
    return false;
}

static NotifyInput app_notify_input(const AppState *state, const AppIncoming *msg, uint32_t hits, bool is_keyword) {
    int64_t age = app_notify_wall_ms() - msg->sent_at_ms;
    NotifyInput in = {
        .is_own_message = msg->author_id == state->self_user_id,
        .is_dm = msg->channel->dm_peer_id != 0,
        .mention_hits = hits,
        .is_keyword = is_keyword,
        .level = (NotifyLevel)msg->channel->notify_level,
        .is_muted = msg->channel->is_muted,
        .is_dnd = app_notify_is_dnd(state),
        .is_viewing = app_notify_is_viewing(state, msg->channel),
        .is_fresh = age > -APP_NOTIFY_FRESH_MS && age < APP_NOTIFY_FRESH_MS,
        .desktop_enabled = state->prefs.notify_desktop && state->notify.os != NULL,
        .sounds_enabled = state->prefs.notify_sounds,
    };
    return in;
}

void app_notify_on_message(AppState *state, const AppIncoming *msg) {
    if (msg == NULL || msg->channel == NULL || msg->author_id == state->self_user_id) {
        return;
    }
    uint32_t hits = (msg->body.len > 0) ? app_notify_hits(state, msg->body) : 0u;
    bool is_keyword = msg->body.len > 0 && keyword_list_matches(&state->notify.keywords, msg->body);
    bool is_thread_reply = app_notify_is_reply_to_self(state, msg->parent_id);
    NotifyInput in = app_notify_input(state, msg, hits, is_keyword);
    NotifyDecision decision = notify_decide(&in);
    bool is_read = msg->message_id <= msg->channel->last_read_id || in.is_viewing;
    bool is_mention = hits != MENTION_HIT_NONE || is_keyword;
    if ((decision.counts_as_mention && is_mention) || (!msg->channel->is_muted && is_thread_reply)) {
        AppActivityKind kind = APP_ACTIVITY_REPLY;
        if (hits != MENTION_HIT_NONE) {
            kind = APP_ACTIVITY_MENTION;
        } else if (is_keyword) {
            kind = APP_ACTIVITY_KEYWORD;
        }
        AppActivityItem item = {
            .message_id = msg->message_id,
            .channel_id = msg->channel->id,
            .author_id = msg->author_id,
            .kind = kind,
            .at_ms = msg->sent_at_ms,
            .is_read = is_read,
        };
        app_activity_preview(msg->body, msg->has_attachment, item.preview, sizeof(item.preview));
        app_activity_push(state, &item);
        if (!is_read && msg->channel->dm_peer_id == 0) {
            msg->channel->mention_count++;
        }
    }
    if (decision.should_alert) {
        app_notify_alert(state, msg, &decision);
    }
    state->needs_redraw = true;
}

void app_notify_on_reaction(AppState *state, uint64_t channel_id, uint64_t message_id, uint64_t actor_id,
                            StrSlice emoji) {
    if (state == NULL || actor_id == 0 || actor_id == state->self_user_id ||
        message_id == 0 || emoji.len == 0) {
        return;
    }
    DirChannel *channel = dir_find_channel(&state->dir, channel_id);
    if (channel == NULL || channel->is_muted) {
        return;
    }
    bool is_own_msg = false;
    int64_t row = mw_find(&state->window, message_id);
    if (row >= 0 && state->window.items[row].author_id == state->self_user_id) {
        is_own_msg = true;
    } else if (state->thread.is_open && state->thread.channel_id == channel_id) {
        int64_t trow = mw_find(&state->thread.window, message_id);
        if (trow >= 0 && state->thread.window.items[trow].author_id == state->self_user_id) {
            is_own_msg = true;
        }
    }
    if (!is_own_msg) {
        return;
    }
    AppActivityItem item = {
        .message_id = message_id,
        .channel_id = channel_id,
        .author_id = actor_id,
        .kind = APP_ACTIVITY_REACTION,
        .at_ms = app_notify_wall_ms(),
        .is_read = app_notify_is_viewing(state, channel),
    };
    snprintf(item.preview, sizeof(item.preview), "Reacted %.*s", (int)emoji.len, emoji.ptr);
    app_activity_push(state, &item);
    if (!item.is_read && channel->dm_peer_id == 0) {
        channel->mention_count++;
    }
    state->needs_redraw = true;
}

void app_notify_on_moderation_warning(AppState *state, uint64_t channel_id, uint64_t message_id, StrSlice note) {
    if (state == NULL || !state->prefs.notify_desktop || state->notify.os == NULL || app_notify_is_dnd(state)) {
        return;
    }
    SDL_Window *window = (state->renderer != NULL) ? SDL_GetRenderWindow(state->renderer) : NULL;
    if (window != NULL && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) != 0) {
        return;
    }
    const DirChannel *channel = dir_find_channel(&state->dir, channel_id);
    char title[NOTIFY_BANNER_TITLE_BYTES + 1];
    if (channel != NULL && channel->dm_peer_id == 0 && !channel->is_group_dm && channel->name[0] != '\0') {
        snprintf(title, sizeof(title), TR("Admin warning in #%s"), channel->name);
    } else {
        snprintf(title, sizeof(title), "%s", TR("Admin warning"));
    }
    char body[NOTIFY_BANNER_BODY_BYTES + 1];
    if (state->prefs.notify_previews && note.len > 0) {
        notify_clean_banner_text(note, body, sizeof(body));
    } else {
        snprintf(body, sizeof(body), "%s", TR("An admin sent you a warning."));
    }
    OsNotifyTarget target = {.channel_id = channel_id, .message_id = message_id};
    os_notify_banner_for(state->notify.os, str_from_cstr(title), str_from_cstr(body), target);
    os_notify_attention(state->notify.os);
    if (state->prefs.notify_sounds) {
        os_notify_sound(state->notify.os);
    }
}
