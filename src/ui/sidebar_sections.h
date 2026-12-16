#ifndef CLACK_UI_SIDEBAR_SECTIONS_H
#define CLACK_UI_SIDEBAR_SECTIONS_H

// Part 16: the personal sidebar layout: custom sections, starred channels,
// the "unreads only" filter and the sort order. It belongs to one account
// (all its devices) and travels as a sealed blob in SIDEBAR_SYNC, last
// writer wins by version (like Part 14B's Saved Items).
//
// The layout only names channel ids; the view is built each frame from the
// directory's channels, so a channel we left simply stops showing.
//
// Blob (plaintext before sealing), big-endian:
//   u8 version (1), u8 flags (bit0 unreads only, bit1..3 collapsed:
//   starred / channels / direct messages), u8 sort,
//   u8 section count, sections: u64 id (fits u32), u8 collapsed, text name;
//   u16 assignment count, assignments: u64 channel id, u64 section id;
//   u8 starred count, u64 channel ids.
//
// Pure and SDL-free.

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
// Starred + the custom sections + Channels + Direct messages.
#define SIDEBAR_MAX_GROUPS        (SIDEBAR_MAX_SECTIONS + 3u)

typedef enum {
    SIDEBAR_SORT_ALPHA  = 0,
    SIDEBAR_SORT_RECENT = 1,
    SIDEBAR_SORT_CUSTOM = 2,  // Part 20: drag-and-drop channel order.
} SidebarSort;

typedef struct {
    uint32_t id;  // Non-zero.
    bool is_collapsed;
    char name[SIDEBAR_MAX_NAME_BYTES + 1];
} SidebarSection;

typedef struct {
    uint64_t channel_id;
    uint32_t section_id;
} SidebarAssignment;

typedef struct {
    SidebarSection sections[SIDEBAR_MAX_SECTIONS];  // Display order.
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
// Its channels go back to their default group.
ErrCode sidebar_section_delete(SidebarLayout *layout, uint32_t section_id);
// delta -1: up, +1: down.
ErrCode sidebar_section_move(SidebarLayout *layout, uint32_t section_id, int delta);
ErrCode sidebar_section_toggle(SidebarLayout *layout, uint32_t section_id);
// section_id 0: back to the default group.
ErrCode sidebar_assign(SidebarLayout *layout, uint64_t channel_id, uint32_t section_id);
uint32_t sidebar_section_of(const SidebarLayout *layout, uint64_t channel_id);
ErrCode sidebar_set_starred(SidebarLayout *layout, uint64_t channel_id, bool is_starred);
bool sidebar_is_starred(const SidebarLayout *layout, uint64_t channel_id);
// Forgets everything about a channel that is gone (left or deleted).
void sidebar_forget_channel(SidebarLayout *layout, uint64_t channel_id);
// Part 20: drag-and-drop reorder: places dragged_id immediately before
// target_id in custom_order (and moves it into target_id's section).
ErrCode sidebar_channel_reorder(SidebarLayout *layout, uint64_t dragged_id, uint64_t target_id);

ErrCode sidebar_encode(const SidebarLayout *layout, uint8_t *out, size_t cap, size_t *out_len);
// Validates everything (names, unique non-zero ids, counts); on error
// *out_layout is untouched.
ErrCode sidebar_decode(ByteSlice blob, SidebarLayout *out_layout);

// --- The view: built per frame from the channels we are in ---

typedef struct {
    uint64_t id;
    StrSlice label;      // What the row shows (and alphabetical sort uses).
    bool is_direct;      // A DM or group DM.
    bool has_unread;
    bool is_active;      // The open channel: always shown.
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
    uint32_t section_id;      // SECTION only.
    const char *title;        // Borrowed from the layout (SECTION) or static.
    bool is_collapsed;
    uint32_t first;           // Rows rows[first .. first + count) of the view.
    uint32_t count;
} SidebarGroup;

typedef struct {
    SidebarGroup groups[SIDEBAR_MAX_GROUPS];
    uint32_t group_count;
    uint32_t rows[SIDEBAR_MAX_ASSIGNMENTS];  // Indexes into the infos array.
    uint32_t row_count;
} SidebarView;

// Starred first, then custom sections in order, then Channels and Direct
// messages. A starred channel shows only under Starred. Empty custom
// sections still show (so they can receive channels); empty default groups
// do not. With is_unreads_only, rows without unreads hide (the active
// channel never does).
void sidebar_build_view(const SidebarLayout *layout, const SidebarChannelInfo *infos, size_t count,
                        SidebarView *out_view);

#endif
