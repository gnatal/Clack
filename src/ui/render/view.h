#ifndef CLACK_UI_VIEW_H
#define CLACK_UI_VIEW_H

#include <stdbool.h>

#include "clay.h"
#include "core/arena.h"
#include "core/compat.h"
#include "core/str.h"
#include "ui/app/app.h"
#include "ui/render/hit.h"
#include "ui/render/text.h"

Clay_RenderCommandArray ui_build_layout(const AppState *state, UiText *text, Arena *frame);

UiHit ui_hit_test(float x, float y);

bool ui_feed_is_at_bottom(void);
void ui_feed_scroll_to_bottom(void);
void ui_feed_scroll_by(float dy);
FeedAnchor ui_feed_capture_anchor(const AppState *state, Arena *frame);
void ui_feed_restore_anchor(const AppState *state, FeedAnchor anchor, Arena *frame);
typedef struct {
    bool found;
    uint64_t message_id;
    uint32_t offset;
} FeedTextHit;
FeedTextHit ui_feed_text_hit(const AppState *state, float x, float y, bool should_clamp, Arena *frame);
bool ui_feed_pointer_over_text(void);
bool ui_feed_rich_click(const AppState *state, float x, float y, Arena *frame, StrSlice *out_link,
                        StrSlice *out_code_copy);

bool ui_input_text_hit(const AppState *state, float x, float y, bool should_clamp, Arena *frame,
                       size_t *out_offset);
bool ui_feed_bounds(float *out_top, float *out_bottom);
FeedLayoutInfo ui_feed_layout_info(const AppState *state, Arena *frame);

float ui_avatar_crop_box_side(void);
float ui_avatar_zoom_fraction_at(float x);
bool ui_call_screen_point(float x, float y, float *out_norm_x, float *out_norm_y);

SidebarChannelInfo *ui_sidebar_channel_infos(const AppState *state, Arena *frame);
bool ui_sidebar_is_over_row(uint32_t dir_index);
bool ui_sidebar_bounds(float *out_left, float *out_right, float *out_top, float *out_bottom);
bool ui_sidebar_scroll_by(float dy);
SidebarDropTarget ui_sidebar_drop_hit(const AppState *state, uint64_t dragged_id, float x, float y, Arena *frame);

StrSlice ui_channel_title(const AppState *state, const DirChannel *channel, Arena *frame);
const DirUser *ui_dm_peer(const AppState *state, const DirChannel *channel);

CLACK_PRINTF(2, 3)
StrSlice ui_frame_format(Arena *frame, const char *fmt, ...);

#endif
