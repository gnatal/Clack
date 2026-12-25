#include "ui/app/app_internal.h"

bool app_alt_view_is_open(const AppState *state) {
    const AppProdB *b = state->prod.b;
    return state->threads_view.is_active || state->notify.is_activity_open || state->prod.is_unreads_open ||
           (b != NULL && (b->is_later_view_open || b->is_scheduled_view_open));
}

void app_alt_view_clear(AppState *state) {
    state->threads_view.is_active = false;
    state->notify.is_activity_open = false;
    state->prod.is_unreads_open = false;
    if (state->prod.b != NULL) {
        state->prod.b->is_later_view_open = false;
        state->prod.b->is_scheduled_view_open = false;
    }
}

void app_alt_view_set(AppState *state, bool *flag, bool is_open) {
    app_alt_view_clear(state);
    *flag = is_open;
    state->needs_redraw = true;
    DirChannel *active = dir_find_channel(&state->dir, state->active_channel_id);
    if (!is_open && active != NULL) {
        app_mark_read(state, active);
    }
}

void app_count_incoming(AppState *state, DirChannel *channel, uint64_t author_id) {
    if (channel->id == state->active_channel_id && !app_alt_view_is_open(state)) {
        app_mark_read(state, channel);
    } else if (author_id != state->self_user_id) {
        channel->unread_count++;
    }
}
