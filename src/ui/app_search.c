// Local full-text & structured Power Search, Ctrl/Cmd+F (Part 10 + Part 18).
//
// Queries go to the store thread, which runs them against the FTS5 index
// inside the encrypted local database: the hub never sees what is searched
// (it could not anyway: it only holds ciphertext). Each keystroke sends a new
// request; answers to older ones are dropped by request id.

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "ui/app_internal.h"

static StrSlice app_search_query(const AppState *state) {
    return input_edit_trimmed(&state->modal_inputs[0]);
}

static bool app_search_contains_ci(const char *hay, StrSlice needle) {
    if (needle.len == 0) {
        return true;
    }
    size_t hlen = strlen(hay);
    if (needle.len > hlen) {
        return false;
    }
    for (size_t i = 0; i + needle.len <= hlen; i++) {
        size_t j = 0;
        while (j < needle.len &&
               tolower((unsigned char)hay[i + j]) == tolower((unsigned char)needle.ptr[j])) {
            j++;
        }
        if (j == needle.len) {
            return true;
        }
    }
    return false;
}

static void app_search_fill_local_tab(AppState *state, StrSlice query) {
    AppSearch *search = &state->search;
    search->is_pending = false;
    search->has_failed = false;
    search->hit_count = 0;
    search->selected = 0;
    if (search->tab == APP_SEARCH_TAB_CHANNELS) {
        for (size_t i = 0; i < state->dir.channel_count && search->hit_count < APP_SEARCH_MAX_HITS; i++) {
            const DirChannel *ch = &state->dir.channels[i];
            if (ch->dm_peer_id != 0 || ch->is_group_dm) {
                continue;
            }
            if (!app_search_contains_ci(ch->name, query) && !app_search_contains_ci(ch->topic, query)) {
                continue;
            }
            AppSearchHit *hit = &search->hits[search->hit_count++];
            memset(hit, 0, sizeof(*hit));
            hit->channel_id = ch->id;
            snprintf(hit->author, sizeof(hit->author), "#%s", ch->name);
            snprintf(hit->snippet, sizeof(hit->snippet), "%s",
                     ch->topic[0] != '\0' ? ch->topic : "Channel");
        }
    } else if (search->tab == APP_SEARCH_TAB_PEOPLE) {
        for (size_t i = 0; i < state->dir.user_count && search->hit_count < APP_SEARCH_MAX_HITS; i++) {
            const DirUser *u = &state->dir.users[i];
            if (!app_search_contains_ci(u->name, query) &&
                !app_search_contains_ci(u->display_name, query)) {
                continue;
            }
            AppSearchHit *hit = &search->hits[search->hit_count++];
            memset(hit, 0, sizeof(*hit));
            hit->author_id = u->id;
            snprintf(hit->author, sizeof(hit->author), "@%s", u->name);
            snprintf(hit->snippet, sizeof(hit->snippet), "%s",
                     u->display_name[0] != '\0' ? u->display_name : u->name);
        }
    }
    state->needs_redraw = true;
}

static void app_search_dispatch(AppState *state, StrSlice query) {
    AppSearch *search = &state->search;
    search->request_id++;
    search->has_failed = false;
    search->selected = 0;
    if (search->tab == APP_SEARCH_TAB_CHANNELS || search->tab == APP_SEARCH_TAB_PEOPLE) {
        app_search_fill_local_tab(state, query);
        return;
    }
    if (query.len == 0 || query.len > DB_SEARCH_MAX_QUERY) {
        search->is_pending = false;
        search->hit_count = 0;
        state->needs_redraw = true;
        return;
    }
    bool files_only = (search->tab == APP_SEARCH_TAB_FILES);
    SearchSort db_sort = (search->sort == APP_SEARCH_SORT_RELEVANCE)
                             ? SEARCH_SORT_RELEVANCE
                             : SEARCH_SORT_RECENT;
    ErrCode err = store_request_search_ex(state->store, search->request_id, query,
                                          db_sort, files_only, -1, APP_SEARCH_MAX_HITS);
    search->is_pending = (err == ERR_OK);
    if (err != ERR_OK) {
        LOG_WARN("search request dropped: %s", err_str(err));
    }
}

void app_search_open(AppState *state) {
    uint32_t request_id = state->search.request_id;
    bool backfill_active = state->search.backfill_active;
    uint32_t bf_done = state->search.backfill_channels_done;
    uint32_t bf_total = state->search.backfill_total_channels;
    uint64_t q_used = state->search.quota_used_bytes;
    uint64_t q_lim = state->search.quota_limit_bytes;
    memset(&state->search, 0, sizeof(state->search));
    state->search.request_id = request_id;  // Late answers to a previous search stay stale.
    state->search.backfill_active = backfill_active;
    state->search.backfill_channels_done = bf_done;
    state->search.backfill_total_channels = bf_total;
    state->search.quota_used_bytes = q_used;
    state->search.quota_limit_bytes = q_lim;
    state->search.sort = APP_SEARCH_SORT_RECENT;
}

void app_search_set_tab(AppState *state, AppSearchTab tab) {
    if (state->search.tab == tab) {
        return;
    }
    state->search.tab = tab;
    app_search_dispatch(state, app_search_query(state));
}

void app_search_toggle_sort(AppState *state) {
    state->search.sort = (state->search.sort == APP_SEARCH_SORT_RECENT)
                             ? APP_SEARCH_SORT_RELEVANCE
                             : APP_SEARCH_SORT_RECENT;
    app_search_dispatch(state, app_search_query(state));
}

void app_search_start_backfill(AppState *state) {
    if (state->transport == NULL || state->search.backfill_active) {
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_BACKFILL_ALL;
    cmd.data.backfill_all.cursor_channel_id = 0;
    cmd.data.backfill_all.cursor_after_id = 0;
    cmd.data.backfill_all.max_messages = 100u;
    if (transport_send(state->transport, &cmd) == ERR_OK) {
        state->search.backfill_active = true;
        state->search.backfill_channels_done = 0;
        state->search.backfill_total_channels = 0;
        app_notice(state, "Indexing full workspace history...");
        state->needs_redraw = true;
    }
}

void app_search_on_backfill_done(AppState *state, const NetEvent *evt) {
    state->search.backfill_channels_done = evt->data.backfill_done.channels_done;
    state->search.backfill_total_channels = evt->data.backfill_done.total_channels;
    if (evt->data.backfill_done.has_more && state->transport != NULL) {
        NetCommand cmd = {0};
        cmd.type = NET_CMD_BACKFILL_ALL;
        cmd.data.backfill_all.cursor_channel_id = evt->data.backfill_done.next_channel_id;
        cmd.data.backfill_all.cursor_after_id = evt->data.backfill_done.next_after_id;
        cmd.data.backfill_all.max_messages = 100u;
        if (transport_send(state->transport, &cmd) != ERR_OK) {
            state->search.backfill_active = false;
        }
    } else {
        state->search.backfill_active = false;
        app_notice(state, "History indexing complete.");
        if (state->modal == MODAL_SEARCH) {
            app_search_dispatch(state, app_search_query(state));
        }
    }
    state->needs_redraw = true;
}

void app_search_on_query_changed(AppState *state) {
    StrSlice query = app_search_query(state);
    AppSearch *search = &state->search;
    if (query.len <= DB_SEARCH_MAX_QUERY && query.len == search->last_query_len &&
        memcmp(query.ptr, search->last_query, query.len) == 0) {
        return;
    }
    size_t kept = (query.len <= DB_SEARCH_MAX_QUERY) ? query.len : 0u;
    memcpy(search->last_query, query.ptr, kept);
    search->last_query[kept] = '\0';
    search->last_query_len = kept;
    app_search_dispatch(state, query);
}

// The start of a body, cut on a character boundary, newlines flattened.
static void app_search_snippet(StrSlice body, char *out, size_t cap) {
    size_t len = utf8_floor_boundary(body.ptr, body.len, cap - 1u);
    memcpy(out, body.ptr, len);
    out[len] = '\0';
    for (size_t i = 0; i < len; i++) {
        if (out[i] == '\n' || out[i] == '\r' || out[i] == '\t') {
            out[i] = ' ';
        }
    }
}

void app_search_on_page(AppState *state, StorePage *page) {
    if (page->request_id != state->search.request_id || state->modal != MODAL_SEARCH) {
        return;  // Superseded by a newer keystroke, or the dialog closed.
    }
    AppSearch *search = &state->search;
    search->is_pending = false;
    search->has_failed = page->has_failed;
    search->hit_count = 0;
    for (uint32_t i = 0; i < page->count && search->hit_count < APP_SEARCH_MAX_HITS; i++) {
        const StorePageRow *row = &page->rows[i];
        AppSearchHit *hit = &search->hits[search->hit_count++];
        memset(hit, 0, sizeof(*hit));
        hit->message_id = row->id;
        hit->channel_id = row->channel_id;
        hit->author_id = row->author_id;
        hit->sent_at_ms = row->sent_at_ms;
        StrSlice author = store_page_author(page, i);
        size_t author_len = utf8_floor_boundary(author.ptr, author.len, sizeof(hit->author) - 1u);
        memcpy(hit->author, author.ptr, author_len);
        app_search_snippet(store_page_body(page, i), hit->snippet, sizeof(hit->snippet));
        if (row->has_attachment) {
            hit->has_file = true;
            hit->file_kind = row->attachment.kind;
            memcpy(hit->file_name, row->attachment.name, row->attachment.name_len + 1u);
        }
    }
    state->needs_redraw = true;
}

void app_search_activate(AppState *state, uint32_t hit) {
    if (hit >= state->search.hit_count) {
        return;
    }
    const AppSearchHit *chosen = &state->search.hits[hit];
    if (state->search.tab == APP_SEARCH_TAB_CHANNELS) {
        if (dir_find_channel(&state->dir, chosen->channel_id) != NULL) {
            app_switch_channel(state, chosen->channel_id);
        }
        return;
    }
    if (state->search.tab == APP_SEARCH_TAB_PEOPLE) {
        if (state->transport != NULL && chosen->author_id != 0) {
            NetCommand cmd = {.type = NET_CMD_OPEN_DM, .data.open_dm.user_id = chosen->author_id};
            (void)transport_send(state->transport, &cmd);
        }
        return;
    }
    if (dir_find_channel(&state->dir, chosen->channel_id) == NULL) {
        app_notice(state, "That conversation is no longer available.");
        return;
    }
    app_jump_to_message(state, chosen->channel_id, chosen->message_id);
}

bool app_search_handle_key(AppState *state, SDL_Keycode key) {
    AppSearch *search = &state->search;
    if (key == SDLK_TAB) {
        app_search_set_tab(state, (AppSearchTab)(((int)search->tab + 1) % 4));
        return true;
    }
    if (search->hit_count == 0) {
        return false;
    }
    if (key == SDLK_DOWN) {
        search->selected = (search->selected + 1u) % search->hit_count;
    } else if (key == SDLK_UP) {
        search->selected = (search->selected + search->hit_count - 1u) % search->hit_count;
    } else {
        return false;
    }
    state->needs_redraw = true;
    return true;
}
