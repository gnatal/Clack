#include "ui/model/navigation/popout.h"

#include <stdio.h>
#include <string.h>

void popout_registry_init(PopoutRegistry *reg) {
    if (reg != NULL) {
        memset(reg, 0, sizeof(*reg));
    }
}

ErrCode popout_registry_open(PopoutRegistry *reg, uint64_t channel_id, uint64_t thread_parent_id,
                             StrSlice title, uint32_t *out_index, bool *out_already_open) {
    if (reg == NULL || channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    int32_t free_slot = -1;
    for (uint32_t i = 0; i < POPOUT_MAX_WINDOWS; i++) {
        PopoutSlot *s = &reg->slots[i];
        if (s->is_open && s->channel_id == channel_id && s->thread_parent_id == thread_parent_id) {
            s->needs_redraw = true;
            if (out_index != NULL) {
                *out_index = i;
            }
            if (out_already_open != NULL) {
                *out_already_open = true;
            }
            return ERR_OK;
        }
        if (!s->is_open && free_slot < 0) {
            free_slot = (int32_t)i;
        }
    }
    if (free_slot < 0) {
        return ERR_LIMIT_REACHED;
    }
    PopoutSlot *slot = &reg->slots[free_slot];
    memset(slot, 0, sizeof(*slot));
    slot->is_open = true;
    slot->channel_id = channel_id;
    slot->thread_parent_id = thread_parent_id;
    slot->needs_redraw = true;
    if (title.ptr != NULL && title.len > 0) {
        size_t copy = (title.len < POPOUT_TITLE_CAP - 1u) ? title.len : (POPOUT_TITLE_CAP - 1u);
        memcpy(slot->title, title.ptr, copy);
        slot->title[copy] = '\0';
    } else {
        snprintf(slot->title, sizeof(slot->title), "Clack Pop-Out");
    }
    reg->open_count++;
    if (out_index != NULL) {
        *out_index = (uint32_t)free_slot;
    }
    if (out_already_open != NULL) {
        *out_already_open = false;
    }
    return ERR_OK;
}

void popout_registry_close(PopoutRegistry *reg, uint32_t index) {
    if (reg == NULL || index >= POPOUT_MAX_WINDOWS || !reg->slots[index].is_open) {
        return;
    }
    memset(&reg->slots[index], 0, sizeof(reg->slots[index]));
    if (reg->open_count > 0) {
        reg->open_count--;
    }
}

int32_t popout_registry_find_by_sdl_id(const PopoutRegistry *reg, uint32_t sdl_window_id) {
    if (reg == NULL || sdl_window_id == 0) {
        return -1;
    }
    for (uint32_t i = 0; i < POPOUT_MAX_WINDOWS; i++) {
        if (reg->slots[i].is_open && reg->slots[i].sdl_window_id == sdl_window_id) {
            return (int32_t)i;
        }
    }
    return -1;
}

uint32_t popout_registry_sync_channel(PopoutRegistry *reg, uint64_t channel_id, uint64_t latest_msg_id) {
    if (reg == NULL || channel_id == 0) {
        return 0u;
    }
    uint32_t updated = 0;
    for (uint32_t i = 0; i < POPOUT_MAX_WINDOWS; i++) {
        PopoutSlot *s = &reg->slots[i];
        if (s->is_open && s->channel_id == channel_id) {
            s->needs_redraw = true;
            if (latest_msg_id > s->last_synced_msg_id) {
                s->last_synced_msg_id = latest_msg_id;
            }
            updated++;
        }
    }
    return updated;
}
