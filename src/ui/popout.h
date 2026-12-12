#ifndef CLACK_UI_POPOUT_H
#define CLACK_UI_POPOUT_H

#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Part 18: Multi-Window / Pop-Out Conversations.
// Pure state registry (SDL-free, in clack_ui_logic) tracking up to
// POPOUT_MAX_WINDOWS detached channels, DMs, or threads sharing the main
// thread's event loop and AppState.

#define POPOUT_MAX_WINDOWS 4u
#define POPOUT_TITLE_CAP   96u

typedef struct {
    bool is_open;
    uint32_t sdl_window_id;     // Bound by main.c when the SDL3 window exists.
    uint64_t channel_id;
    uint64_t thread_parent_id;  // 0 = channel/DM feed; >0 = detached thread.
    bool needs_redraw;
    uint64_t last_synced_msg_id;
    char title[POPOUT_TITLE_CAP];
} PopoutSlot;

typedef struct {
    PopoutSlot slots[POPOUT_MAX_WINDOWS];
    uint32_t open_count;
} PopoutRegistry;

void popout_registry_init(PopoutRegistry *reg);

// Opens (or focuses if already open) a pop-out for (channel_id, thread_parent_id).
// Returns ERR_LIMIT_REACHED if all POPOUT_MAX_WINDOWS slots are in use.
ErrCode popout_registry_open(PopoutRegistry *reg, uint64_t channel_id, uint64_t thread_parent_id,
                             StrSlice title, uint32_t *out_index, bool *out_already_open);

void popout_registry_close(PopoutRegistry *reg, uint32_t index);
int32_t popout_registry_find_by_sdl_id(const PopoutRegistry *reg, uint32_t sdl_window_id);

// Marks every open pop-out viewing `channel_id` as needing redraw and records
// the latest message id for multi-window state synchronization.
uint32_t popout_registry_sync_channel(PopoutRegistry *reg, uint64_t channel_id, uint64_t latest_msg_id);

#endif
