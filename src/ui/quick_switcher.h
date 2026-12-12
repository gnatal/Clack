#ifndef CLACK_UI_QUICK_SWITCHER_H
#define CLACK_UI_QUICK_SWITCHER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

// Part 18: VS Code Command Palette-style Quick Switcher (Cmd/Ctrl+K) and
// Back/Forward navigation history (Cmd/Ctrl+[ and ], mouse X1/X2).
// Pure SDL-free logic in clack_ui_logic so it can be unit-tested headlessly.

#define QS_MAX_ITEMS      32u
#define QS_LABEL_CAP      96u
#define QS_DETAIL_CAP     96u
#define NAV_HISTORY_CAP   64u

typedef enum {
    QS_ITEM_CHANNEL = 0,
    QS_ITEM_DM      = 1,
    QS_ITEM_PERSON  = 2,
    QS_ITEM_THREAD  = 3,
    QS_ITEM_FILE    = 4,
    QS_ITEM_COMMAND = 5,
} QsItemKind;

typedef enum {
    QS_CMD_NONE = 0,
    QS_CMD_THEME,
    QS_CMD_SETTINGS,
    QS_CMD_UNREAD,
    QS_CMD_NEW_CHANNEL,
    QS_CMD_FILES,
    QS_CMD_SHORTCUTS,
    QS_CMD_POPOUT,
    QS_CMD_INDEX_HISTORY,
    QS_CMD_SEARCH,
    QS_CMD_SIGN_OUT,
} QsCommandId;

typedef struct {
    QsItemKind kind;
    uint64_t target_id;     // channel_id, user_id, or message_id
    uint64_t aux_id;        // channel_id for threads/files
    QsCommandId command_id; // QS_ITEM_COMMAND only
    int32_t score;
    char label[QS_LABEL_CAP];
    char detail[QS_DETAIL_CAP];
} QsItem;

typedef struct {
    QsItem items[QS_MAX_ITEMS];
    uint32_t count;
    uint32_t selected;
    bool is_command_mode;  // True when query starts with '>'.
} QsResults;

// Fuzzy subsequence scorer (case-insensitive).
// Returns >= 0 on match (higher is better), or -1 if `query` is not a
// subsequence of `candidate`. Empty `query` returns 0.
int32_t qs_fuzzy_score(StrSlice query, StrSlice candidate);

// Inserts `item` into `results` keeping the top QS_MAX_ITEMS sorted by
// descending score (stable on tie).
void qs_results_insert(QsResults *results, const QsItem *item);

// Populates built-in '>' commands matching `query` (pass text after '>' in
// command mode, or full query in general mode).
void qs_add_builtin_commands(QsResults *results, StrSlice query, bool command_mode);

// --- Back / Forward navigation history ------------------------------------

typedef struct {
    uint64_t channel_id;
    uint64_t thread_parent_id;  // 0 = main channel feed.
} NavEntry;

typedef struct {
    NavEntry entries[NAV_HISTORY_CAP];
    uint32_t count;   // Total valid entries [0..count-1].
    uint32_t cursor;  // Current position (valid when count > 0).
} NavHistory;

void nav_history_clear(NavHistory *h);
void nav_history_push(NavHistory *h, uint64_t channel_id, uint64_t thread_parent_id);
bool nav_history_can_back(const NavHistory *h);
bool nav_history_can_forward(const NavHistory *h);
bool nav_history_back(NavHistory *h, NavEntry *out_entry);
bool nav_history_forward(NavHistory *h, NavEntry *out_entry);

#endif
