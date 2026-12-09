// Local full-text search, Ctrl/Cmd+F (Part 10).
//
// Queries go to the store thread, which runs them against the FTS5 index
// inside the encrypted local database: the hub never sees what is searched
// (it could not anyway: it only holds ciphertext). Each keystroke sends a new
// request; answers to older ones are dropped by request id.

#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "ui/app_internal.h"

static StrSlice app_search_query(const AppState *state) {
    return input_edit_trimmed(&state->modal_inputs[0]);
}

void app_search_open(AppState *state) {
    uint32_t request_id = state->search.request_id;
    memset(&state->search, 0, sizeof(state->search));
    state->search.request_id = request_id;  // Late answers to a previous search stay stale.
    state->search.last_query_len = 0;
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
    state->search.request_id++;
    state->search.has_failed = false;
    state->search.selected = 0;
    if (query.len == 0 || query.len > DB_SEARCH_MAX_QUERY) {
        state->search.is_pending = false;
        state->search.hit_count = 0;
        state->needs_redraw = true;
        return;
    }
    ErrCode err = store_request_search(state->store, state->search.request_id, query, APP_SEARCH_MAX_HITS);
    state->search.is_pending = err == ERR_OK;
    if (err != ERR_OK) {
        LOG_WARN("search request dropped: %s", err_str(err));
    }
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
    }
    state->needs_redraw = true;
}

void app_search_activate(AppState *state, uint32_t hit) {
    if (hit >= state->search.hit_count) {
        return;
    }
    const AppSearchHit *chosen = &state->search.hits[hit];
    if (dir_find_channel(&state->dir, chosen->channel_id) == NULL) {
        app_notice(state, "That conversation is no longer available.");
        return;
    }
    app_jump_to_message(state, chosen->channel_id, chosen->message_id);
}

bool app_search_handle_key(AppState *state, SDL_Keycode key) {
    AppSearch *search = &state->search;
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
