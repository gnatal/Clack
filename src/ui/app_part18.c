// Part 18 UI controllers: Quick Switcher (Cmd/Ctrl+K), Back/Forward history,
// Pop-Out conversations, Files Browser, and Clipboard Image Paste.

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "platform/plat_fs.h"
#include "ui/app_internal.h"

// ===========================================================================
// Quick Switcher (Cmd/Ctrl+K)
// ===========================================================================

void app_quick_switcher_open(AppState *state) {
    memset(&state->quick_switcher, 0, sizeof(state->quick_switcher));
    app_quick_switcher_rebuild(state);
}

void app_quick_switcher_rebuild(AppState *state) {
    StrSlice raw = input_edit_trimmed(&state->modal_inputs[0]);
    QsResults *res = &state->quick_switcher;
    memset(res, 0, sizeof(*res));
    bool cmd_mode = (raw.len > 0 && raw.ptr[0] == '>');
    res->is_command_mode = cmd_mode;

    if (!cmd_mode) {
        // Channels, DMs, Group DMs.
        for (size_t i = 0; i < state->dir.channel_count; i++) {
            const DirChannel *ch = &state->dir.channels[i];
            char title[QS_LABEL_CAP] = {0};
            bool is_named = (ch->dm_peer_id == 0 && !ch->is_group_dm);
            if (is_named) {
                snprintf(title, sizeof(title), "#%s", ch->name);
            } else if (ch->dm_peer_id != 0) {
                const DirUser *peer = dir_find_user(&state->dir, ch->dm_peer_id);
                snprintf(title, sizeof(title), "@%s", peer != NULL ? peer->name : "dm");
            } else {
                snprintf(title, sizeof(title), "Group DM (%llu)", (unsigned long long)ch->id);
            }
            StrSlice cand = str_from_cstr(title);
            int32_t score = qs_fuzzy_score(raw, cand);
            if (score < 0 && cand.len > 1 && (cand.ptr[0] == '#' || cand.ptr[0] == '@')) {
                score = qs_fuzzy_score(raw, str_make(cand.ptr + 1, cand.len - 1));
            }
            if (score < 0) {
                continue;
            }
            QsItem item = {0};
            item.kind = is_named ? QS_ITEM_CHANNEL : QS_ITEM_DM;
            item.target_id = ch->id;
            item.score = score + (ch->id == state->active_channel_id ? 5 : 0);
            snprintf(item.label, sizeof(item.label), "%s", title);
            snprintf(item.detail, sizeof(item.detail), "%s",
                     ch->topic[0] != '\0' ? ch->topic
                     : (is_named ? "Channel" : "Direct Message"));
            qs_results_insert(res, &item);
        }
        // People (for starting a DM).
        for (size_t i = 0; i < state->dir.user_count; i++) {
            const DirUser *u = &state->dir.users[i];
            if (u->id == state->self_user_id) {
                continue;
            }
            int32_t score = qs_fuzzy_score(raw, str_from_cstr(u->name));
            if (score < 0 && u->display_name[0] != '\0') {
                score = qs_fuzzy_score(raw, str_from_cstr(u->display_name));
            }
            if (score < 0) {
                continue;
            }
            QsItem item = {0};
            item.kind = QS_ITEM_PERSON;
            item.target_id = u->id;
            item.score = score - 5;
            snprintf(item.label, sizeof(item.label), "@%s", u->name);
            snprintf(item.detail, sizeof(item.detail), "%s",
                     u->display_name[0] != '\0' ? u->display_name : "Start DM");
            qs_results_insert(res, &item);
        }
    }
    qs_add_builtin_commands(res, raw, cmd_mode);
    state->needs_redraw = true;
}

static void app_quick_switcher_run_command(AppState *state, QsCommandId cmd_id) {
    switch (cmd_id) {
    case QS_CMD_NONE:
        break;
    case QS_CMD_THEME:
        state->settings_tab = SETTINGS_TAB_APPEARANCE;
        app_modal_open(state, MODAL_PROFILE);
        break;
    case QS_CMD_SETTINGS:
        app_modal_open(state, MODAL_PROFILE);
        break;
    case QS_CMD_UNREAD:
        app_prod_toggle_unreads_filter(state);
        break;
    case QS_CMD_NEW_CHANNEL:
        app_modal_open(state, MODAL_CREATE_CHANNEL);
        break;
    case QS_CMD_FILES:
        app_files_browser_open(state, -1);
        break;
    case QS_CMD_SHORTCUTS:
        app_modal_open(state, MODAL_SHORTCUTS);
        break;
    case QS_CMD_POPOUT:
        app_popout_current(state);
        break;
    case QS_CMD_INDEX_HISTORY:
        app_search_start_backfill(state);
        break;
    case QS_CMD_SEARCH:
        app_modal_open(state, MODAL_SEARCH);
        break;
    case QS_CMD_SIGN_OUT:
        if (state->transport != NULL) {
            NetCommand cmd = {.type = NET_CMD_SIGN_OUT};
            (void)transport_send(state->transport, &cmd);
        }
        break;
    }
}

void app_quick_switcher_activate(AppState *state, uint32_t index) {
    if (index >= state->quick_switcher.count) {
        return;
    }
    QsItem chosen = state->quick_switcher.items[index];
    app_modal_close(state);
    switch (chosen.kind) {
    case QS_ITEM_CHANNEL:
    case QS_ITEM_DM:
        app_switch_channel(state, chosen.target_id);
        break;
    case QS_ITEM_PERSON:
        if (state->transport != NULL && chosen.target_id != 0) {
            NetCommand cmd = {.type = NET_CMD_OPEN_DM, .data.open_dm.user_id = chosen.target_id};
            (void)transport_send(state->transport, &cmd);
        }
        break;
    case QS_ITEM_THREAD:
    case QS_ITEM_FILE:
        if (chosen.aux_id != 0 && chosen.target_id != 0) {
            app_jump_to_message(state, chosen.aux_id, chosen.target_id);
        }
        break;
    case QS_ITEM_COMMAND:
        app_quick_switcher_run_command(state, chosen.command_id);
        break;
    }
}

bool app_quick_switcher_handle_key(AppState *state, SDL_Keycode key) {
    QsResults *qs = &state->quick_switcher;
    if (qs->count == 0) {
        return false;
    }
    if (key == SDLK_DOWN) {
        qs->selected = (qs->selected + 1u) % qs->count;
    } else if (key == SDLK_UP) {
        qs->selected = (qs->selected + qs->count - 1u) % qs->count;
    } else {
        return false;
    }
    state->needs_redraw = true;
    return true;
}

// ===========================================================================
// Back / Forward Navigation History
// ===========================================================================

void app_nav_back(AppState *state) {
    NavEntry entry = {0};
    if (!nav_history_back(&state->nav_history, &entry)) {
        return;
    }
    if (dir_find_channel(&state->dir, entry.channel_id) != NULL) {
        app_switch_channel(state, entry.channel_id);
    }
}

void app_nav_forward(AppState *state) {
    NavEntry entry = {0};
    if (!nav_history_forward(&state->nav_history, &entry)) {
        return;
    }
    if (dir_find_channel(&state->dir, entry.channel_id) != NULL) {
        app_switch_channel(state, entry.channel_id);
    }
}

// ===========================================================================
// Multi-Window Pop-Out Conversations
// ===========================================================================

void app_popout_current(AppState *state) {
    if (state->active_channel_id == 0) {
        app_notice(state, "Select a channel or DM to pop out.");
        return;
    }
    const DirChannel *ch = dir_find_channel(&state->dir, state->active_channel_id);
    char title[POPOUT_TITLE_CAP] = {0};
    if (ch != NULL && ch->dm_peer_id == 0 && !ch->is_group_dm) {
        snprintf(title, sizeof(title), "Clack - #%s", ch->name);
    } else {
        snprintf(title, sizeof(title), "Clack - Conversation");
    }
    uint64_t thread_id = state->thread.is_open ? state->thread.root_id : 0u;
    uint32_t slot = 0;
    bool already = false;
    ErrCode err = popout_registry_open(&state->popouts, state->active_channel_id, thread_id,
                                       str_from_cstr(title), &slot, &already);
    if (err == ERR_LIMIT_REACHED) {
        app_notice(state, "Maximum %u pop-out windows already open.", (unsigned)POPOUT_MAX_WINDOWS);
        return;
    }
    if (err == ERR_OK) {
        app_notice(state, already ? "Conversation is already popped out." : "Popped out conversation.");
        state->needs_redraw = true;
    }
}

// ===========================================================================
// Files Browser
// ===========================================================================

void app_files_browser_open(AppState *state, int8_t kind_filter) {
    state->files_kind_filter = kind_filter;
    app_modal_open(state, MODAL_FILES_BROWSER);
    state->files_request_id++;
    if (state->store != NULL) {
        StrSlice q = input_edit_trimmed(&state->modal_inputs[0]);
        (void)store_request_files(state->store, state->files_request_id, q, kind_filter,
                                  APP_SEARCH_MAX_HITS);
    }
    state->needs_redraw = true;
}

void app_files_browser_on_page(AppState *state, StorePage *page) {
    if (page->request_id != state->files_request_id || state->modal != MODAL_FILES_BROWSER) {
        return;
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
        size_t alen = utf8_floor_boundary(author.ptr, author.len, sizeof(hit->author) - 1u);
        memcpy(hit->author, author.ptr, alen);
        if (row->has_attachment) {
            hit->has_file = true;
            hit->file_kind = row->attachment.kind;
            memcpy(hit->file_name, row->attachment.name, row->attachment.name_len + 1u);
            snprintf(hit->snippet, sizeof(hit->snippet), "%s (%llu B)", hit->file_name,
                     (unsigned long long)row->attachment.size);
        }
    }
    state->needs_redraw = true;
}

// ===========================================================================
// Clipboard Image Paste (SDL_GetClipboardData)
// ===========================================================================

bool app_media_paste_clipboard(AppState *state) {
    if (state == NULL || state->active_channel_id == 0 || state->media_worker == NULL) {
        return false;
    }
    static const char *const k_mimes[] = {"image/png", "image/bmp", "image/tiff"};
    static const char *const k_exts[] = {"png", "bmp", "tiff"};
    for (size_t i = 0; i < sizeof(k_mimes) / sizeof(k_mimes[0]); i++) {
        if (!SDL_HasClipboardData(k_mimes[i])) {
            continue;
        }
        size_t len = 0;
        void *data = SDL_GetClipboardData(k_mimes[i], &len);
        if (data == NULL || len == 0 || len > ATTACH_MAX_BYTES) {
            SDL_free(data);
            continue;
        }
        uint8_t rnd[6] = {0};
        crypto_random_bytes(rnd, sizeof(rnd));
        char path[256] = {0};
        snprintf(path, sizeof(path), "/tmp/clack-paste-%02x%02x%02x%02x%02x%02x.%s",
                 rnd[0], rnd[1], rnd[2], rnd[3], rnd[4], rnd[5], k_exts[i]);
        int fd = plat_open(path, O_WRONLY | O_CREAT | O_EXCL | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC,
                           PLAT_MODE_PRIVATE_FILE);
        bool ok = false;
        if (fd >= 0) {
            size_t done = 0;
            const uint8_t *p = data;
            while (done < len) {
                ssize_t n = plat_write(fd, p + done, len - done);
                if (n <= 0) {
                    break;
                }
                done += (size_t)n;
            }
            plat_close(fd);
            ok = (done == len);
        }
        SDL_free(data);
        if (ok) {
            app_media_stage_path(state, state->thread.is_open && state->thread.has_focus, path);
            return true;
        }
        plat_unlink(path);
    }
    return false;
}
