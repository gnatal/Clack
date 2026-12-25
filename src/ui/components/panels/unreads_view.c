#include "ui/components/panels/unreads_view.h"

#include "core/i18n.h"
#include "ui/components/panels/productivity_views.h"
#include "ui/components/panels/side_panel.h"
#include "ui/render/clay_util.h"
#include "ui/render/rich_view.h"
#include "ui/render/view.h"
#include "ui/theme/theme.h"

static uint32_t unreads_view_count(const DirChannel *channel) {
    return (channel->unread_count > 0) ? channel->unread_count : channel->mention_count;
}

static void unreads_view_row(const AppState *state, uint32_t index, Arena *frame) {
    const DirChannel *channel = &state->dir.channels[index];
    Clay_ElementId id = CLAY_IDI(UNREADS_VIEW_ITEM_ID, index);
    CLAY({
        .id = id,
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = CLAY_PADDING_ALL(THEME_PAD_M),
            .childGap = THEME_PAD_S,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = Clay_PointerOver(id) ? THEME_ROW_HOVER : THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}, .clip = {.horizontal = true}}) {
            rich_view_inline(state, ui_channel_title(state, channel, frame), FONT_ID_BOLD, THEME_TEXT, frame);
        }
        side_panel_badge(unreads_view_count(channel), frame);
    }
}

static void unreads_view_rows(const AppState *state, Arena *frame) {
    bool has_rows = false;
    for (uint32_t i = 0; i < (uint32_t)state->dir.channel_count; i++) {
        if (unreads_view_count(&state->dir.channels[i]) > 0) {
            unreads_view_row(state, i, frame);
            has_rows = true;
        }
    }
    if (!has_rows) {
        CLAY_TEXT(clay_str(str_from_cstr(TR("You're all caught up."))), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BODY,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT_DIM,
        }));
    }
}

void unreads_view_layout(const AppState *state, Arena *frame) {
    CLAY({
        .id = CLAY_ID("UnreadsView"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
        .backgroundColor = THEME_BG,
    }) {
        prod_view_header("All Unreads", str_from_cstr("Conversations with messages you have not read."));
        CLAY({
            .id = CLAY_ID("UnreadsScroll"),
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                .layoutDirection = CLAY_TOP_TO_BOTTOM,
                .padding = CLAY_PADDING_ALL(THEME_PAD_L),
                .childGap = 8,
            },
            .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
        }) {
            unreads_view_rows(state, frame);
        }
    }
}
