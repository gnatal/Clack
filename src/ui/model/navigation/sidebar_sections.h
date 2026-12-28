#ifndef CLACK_UI_SIDEBAR_SECTIONS_H
#define CLACK_UI_SIDEBAR_SECTIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define SIDEBAR_MAX_SECTIONS      16u
#define SIDEBAR_MAX_ASSIGNMENTS   256u
#define SIDEBAR_MAX_STARRED       64u
#define SIDEBAR_MAX_NAME_BYTES    40u
#define SIDEBAR_MAX_PLAIN_BYTES   8192u
#define SIDEBAR_MAX_GROUPS        (SIDEBAR_MAX_SECTIONS + 3u)

typedef enum {
    SIDEBAR_SORT_ALPHA  = 0,
    SIDEBAR_SORT_RECENT = 1,
    SIDEBAR_SORT_CUSTOM = 2,
} SidebarSort;

typedef struct {
    uint32_t id;
    bool is_collapsed;
    char name[SIDEBAR_MAX_NAME_BYTES + 1];
} SidebarSection;

typedef struct {
    uint64_t channel_id;
    uint32_t section_id;
} SidebarAssignment;

typedef struct {
    SidebarSection sections[SIDEBAR_MAX_SECTIONS];
    uint32_t section_count;
    SidebarAssignment assignments[SIDEBAR_MAX_ASSIGNMENTS];
    uint32_t assignment_count;
    uint64_t starred[SIDEBAR_MAX_STARRED];
    uint32_t starred_count;
    uint64_t custom_order[SIDEBAR_MAX_ASSIGNMENTS];
    uint32_t custom_order_count;
    bool is_unreads_only;
    SidebarSort sort;
    bool is_starred_collapsed;
    bool is_channels_collapsed;
    bool is_dms_collapsed;
} SidebarLayout;

void sidebar_init(SidebarLayout *layout);
ErrCode sidebar_section_create(SidebarLayout *layout, StrSlice name, uint32_t *out_id);
ErrCode sidebar_section_rename(SidebarLayout *layout, uint32_t section_id, StrSlice name);
ErrCode sidebar_section_delete(SidebarLayout *layout, uint32_t section_id);
ErrCode sidebar_section_move(SidebarLayout *layout, uint32_t section_id, int delta);
ErrCode sidebar_assign(SidebarLayout *layout, uint64_t channel_id, uint32_t section_id);
uint32_t sidebar_section_of(const SidebarLayout *layout, uint64_t channel_id);
ErrCode sidebar_set_starred(SidebarLayout *layout, uint64_t channel_id, bool is_starred);
bool sidebar_is_starred(const SidebarLayout *layout, uint64_t channel_id);
void sidebar_forget_channel(SidebarLayout *layout, uint64_t channel_id);
ErrCode sidebar_channel_reorder(SidebarLayout *layout, uint64_t dragged_id, uint64_t target_id);
ErrCode sidebar_channel_reorder_after(SidebarLayout *layout, uint64_t dragged_id, uint64_t target_id);

ErrCode sidebar_encode(const SidebarLayout *layout, uint8_t *out, size_t cap, size_t *out_len);
ErrCode sidebar_decode(ByteSlice blob, SidebarLayout *out_layout);

typedef struct {
    uint64_t id;
    StrSlice label;
    bool is_direct;
    bool has_unread;
    bool is_active;
    int64_t last_activity_ms;
} SidebarChannelInfo;

typedef enum {
    SIDEBAR_GROUP_STARRED,
    SIDEBAR_GROUP_SECTION,
    SIDEBAR_GROUP_CHANNELS,
    SIDEBAR_GROUP_DIRECT,
} SidebarGroupKind;

typedef struct {
    SidebarGroupKind kind;
    uint32_t section_id;
    const char *title;
    bool is_collapsed;
    uint32_t first;
    uint32_t count;
} SidebarGroup;

typedef struct {
    SidebarGroup groups[SIDEBAR_MAX_GROUPS];
    uint32_t group_count;
    uint32_t rows[SIDEBAR_MAX_ASSIGNMENTS];
    uint32_t row_count;
} SidebarView;

void sidebar_build_view(const SidebarLayout *layout, const SidebarChannelInfo *infos, size_t count,
                        SidebarView *out_view);
bool sidebar_group_accepts_channel(SidebarGroupKind kind, bool is_direct);
ErrCode sidebar_channel_move_to_group(SidebarLayout *layout, uint64_t channel_id,
                                      SidebarGroupKind kind, uint32_t section_id);
void sidebar_seed_custom_order(SidebarLayout *layout, const SidebarChannelInfo *infos, size_t count);

#endif
