#include "ui/quick_switcher.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static bool qs_is_boundary(char c) {
    return c == ' ' || c == '-' || c == '_' || c == '/' || c == '#' || c == '@' || c == '>' || c == '.';
}

int32_t qs_fuzzy_score(StrSlice query, StrSlice candidate) {
    if (query.len == 0) {
        return 0;
    }
    if (query.ptr == NULL || candidate.ptr == NULL || candidate.len == 0 || query.len > candidate.len) {
        return -1;
    }
    int32_t score = 0;
    size_t qi = 0;
    int32_t consecutive = 0;
    bool all_prefix = true;

    for (size_t ci = 0; ci < candidate.len && qi < query.len; ci++) {
        int qc = tolower((unsigned char)query.ptr[qi]);
        int cc = tolower((unsigned char)candidate.ptr[ci]);
        if (qc == cc) {
            score += 10;
            if (ci == 0) {
                score += 40;
            } else if (qs_is_boundary(candidate.ptr[ci - 1u])) {
                score += 30;
            }
            if (consecutive > 0) {
                score += 15 * consecutive;
            }
            consecutive++;
            if (ci != qi) {
                all_prefix = false;
            }
            qi++;
        } else {
            consecutive = 0;
            if (qi == 0) {
                all_prefix = false;
            }
        }
    }
    if (qi < query.len) {
        return -1;
    }
    if (all_prefix) {
        score += 100;
    }
    if (query.len == candidate.len) {
        score += 50;
    }
    // Gentle preference for shorter candidate names on tie.
    int32_t penalty = (int32_t)((candidate.len - query.len) > 40u ? 40u : (candidate.len - query.len));
    score -= penalty;
    return (score < 0) ? 0 : score;
}

void qs_results_insert(QsResults *results, const QsItem *item) {
    if (results == NULL || item == NULL) {
        return;
    }
    uint32_t pos = results->count;
    while (pos > 0 && item->score > results->items[pos - 1u].score) {
        if (pos < QS_MAX_ITEMS) {
            results->items[pos] = results->items[pos - 1u];
        }
        pos--;
    }
    if (pos < QS_MAX_ITEMS) {
        results->items[pos] = *item;
        if (results->count < QS_MAX_ITEMS) {
            results->count++;
        }
    }
}

typedef struct {
    QsCommandId id;
    const char *label;
    const char *detail;
} QsBuiltinCmd;

static const QsBuiltinCmd k_builtin_cmds[] = {
    {QS_CMD_THEME,         ">Theme",             "Switch color theme or import VS Code JSON"},
    {QS_CMD_SETTINGS,      ">Settings",          "Open workspace and app settings"},
    {QS_CMD_UNREAD,        ">Unread",            "Jump to All Unreads view"},
    {QS_CMD_NEW_CHANNEL,   ">New Channel",       "Create a new public or private channel"},
    {QS_CMD_FILES,         ">Files",             "Open the Files Browser"},
    {QS_CMD_SHORTCUTS,     ">Shortcuts",         "Show keyboard shortcut cheat sheet (Cmd+/)"},
    {QS_CMD_POPOUT,        ">Pop Out",           "Detach current conversation into a new window"},
    {QS_CMD_INDEX_HISTORY, ">Index All History", "Backfill full server history into local search"},
    {QS_CMD_SEARCH,        ">Search",            "Open Power Search (Cmd+F)"},
    {QS_CMD_SIGN_OUT,      ">Sign Out",          "Sign out of the current workspace"},
};

void qs_add_builtin_commands(QsResults *results, StrSlice query, bool command_mode) {
    if (results == NULL) {
        return;
    }
    // Strip leading '>' and whitespace when matching against command label.
    if (query.len > 0 && query.ptr[0] == '>') {
        query.ptr++;
        query.len--;
    }
    while (query.len > 0 && query.ptr[0] == ' ') {
        query.ptr++;
        query.len--;
    }
    for (size_t i = 0; i < sizeof(k_builtin_cmds) / sizeof(k_builtin_cmds[0]); i++) {
        const QsBuiltinCmd *c = &k_builtin_cmds[i];
        // Match against label without leading '>' so ">theme" and "theme" both score cleanly.
        StrSlice name = str_from_cstr(c->label + 1);
        int32_t s = qs_fuzzy_score(query, name);
        if (s < 0) {
            continue;
        }
        QsItem item = {0};
        item.kind = QS_ITEM_COMMAND;
        item.command_id = c->id;
        item.score = command_mode ? (s + 20) : (s - 10);
        snprintf(item.label, sizeof(item.label), "%s", c->label);
        snprintf(item.detail, sizeof(item.detail), "%s", c->detail);
        qs_results_insert(results, &item);
    }
}

// ===========================================================================
// Navigation History
// ===========================================================================

void nav_history_clear(NavHistory *h) {
    if (h != NULL) {
        memset(h, 0, sizeof(*h));
    }
}

void nav_history_push(NavHistory *h, uint64_t channel_id, uint64_t thread_parent_id) {
    if (h == NULL || channel_id == 0) {
        return;
    }
    if (h->count > 0) {
        const NavEntry *cur = &h->entries[h->cursor];
        if (cur->channel_id == channel_id && cur->thread_parent_id == thread_parent_id) {
            return;
        }
        // Drop forward entries beyond current cursor.
        h->count = h->cursor + 1u;
    }
    if (h->count == NAV_HISTORY_CAP) {
        memmove(&h->entries[0], &h->entries[1], (NAV_HISTORY_CAP - 1u) * sizeof(NavEntry));
        h->count = NAV_HISTORY_CAP - 1u;
    }
    h->entries[h->count].channel_id = channel_id;
    h->entries[h->count].thread_parent_id = thread_parent_id;
    h->cursor = h->count;
    h->count++;
}

bool nav_history_can_back(const NavHistory *h) {
    return h != NULL && h->count > 0 && h->cursor > 0;
}

bool nav_history_can_forward(const NavHistory *h) {
    return h != NULL && h->count > 0 && h->cursor + 1u < h->count;
}

bool nav_history_back(NavHistory *h, NavEntry *out_entry) {
    if (!nav_history_can_back(h) || out_entry == NULL) {
        return false;
    }
    h->cursor--;
    *out_entry = h->entries[h->cursor];
    return true;
}

bool nav_history_forward(NavHistory *h, NavEntry *out_entry) {
    if (!nav_history_can_forward(h) || out_entry == NULL) {
        return false;
    }
    h->cursor++;
    *out_entry = h->entries[h->cursor];
    return true;
}
