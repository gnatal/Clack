#include "ui/rich_view.h"

#include <stdalign.h>

#include "core/emoji_data.h"
#include "ui/clay_util.h"
#include "ui/render.h"
#include "ui/theme.h"

// UI thread only: the layout pass runs on it, once per frame.
static UiText *g_text = NULL;

void rich_view_begin_frame(UiText *text) {
    g_text = text;
}

static float rich_view_measure(const void *userdata, StrSlice text) {
    (void)userdata;
    return (g_text != NULL) ? ui_text_width_pt(g_text, FONT_ID_BODY, text) : 0.0f;
}

static bool rich_view_resolve_emote(const void *userdata, StrSlice name, uint32_t *out_ref) {
    const AppState *state = userdata;
    int32_t index = emote_table_find(&state->emotes, name);
    if (index < 0) {
        return false;
    }
    *out_ref = (uint32_t)index;
    return true;
}

RichStyle rich_view_style(const AppState *state, bool is_message) {
    float line_h = (g_text != NULL) ? ui_text_line_height_pt(g_text, FONT_ID_BODY) : 18.0f;
    RichStyle style = {
        .measure = rich_view_measure,
        .resolve_emote = rich_view_resolve_emote,
        .userdata = state,
        .line_height = line_h,
        .emoji_size = line_h,
        .jumbo_size = RICH_VIEW_JUMBO_PT,
        .resolve_shortcodes = is_message,
        .allow_jumbo = is_message,
    };
    return style;
}

const RichLayout *rich_view_layout(const AppState *state, StrSlice text, float max_width, bool is_message,
                                   Arena *frame) {
    RichLayout *layout = arena_alloc(frame, sizeof(RichLayout), alignof(RichLayout));
    if (layout == NULL || g_text == NULL) {
        return NULL;
    }
    RichStyle style = rich_view_style(state, is_message);
    if (rich_text_layout(text, max_width, &style, frame, layout) != ERR_OK) {
        return NULL;
    }
    return layout;
}

static UiCustom *rich_view_custom(const AppState *state, UiCustomKind kind, Arena *frame) {
    UiCustom *custom = arena_alloc(frame, sizeof(UiCustom), alignof(UiCustom));
    if (custom != NULL) {
        *custom = (UiCustom){.kind = kind, .emotes = &state->emotes};
    }
    return custom;
}

void rich_view_body(const AppState *state, Clay_ElementId id, StrSlice text, float max_width, Clay_Color color,
                    size_t sel_start, size_t sel_end, Arena *frame) {
    const RichLayout *layout = rich_view_layout(state, text, max_width, true, frame);
    UiCustom *custom = (layout != NULL) ? rich_view_custom(state, UI_CUSTOM_RICH_TEXT, frame) : NULL;
    if (custom == NULL) {
        // Out of frame memory: plain text still shows the message.
        CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({.fontId = FONT_ID_BODY, .fontSize = FONT_SIZE_BODY,
                                                    .textColor = color, .wrapMode = CLAY_TEXT_WRAP_WORDS}));
        return;
    }
    custom->data.rich_text.layout = layout;
    custom->data.rich_text.source = text;
    custom->data.rich_text.color = color;
    custom->data.rich_text.sel_start = sel_start;
    custom->data.rich_text.sel_end = sel_end;
    CLAY({
        .id = id,
        .layout = {.sizing = {CLAY_SIZING_FIXED(layout->width), CLAY_SIZING_FIXED(layout->height)}},
        .custom = {.customData = custom},
    }) {}
}

static void rich_view_glyph_element(UiCustom *custom, float side) {
    CLAY({
        .layout = {.sizing = {CLAY_SIZING_FIXED(side), CLAY_SIZING_FIXED(side)}},
        .custom = {.customData = custom},
    }) {}
}

void rich_view_glyph_item(const AppState *state, bool is_custom, uint32_t index, float side, Arena *frame) {
    UiCustom *custom = rich_view_custom(state, UI_CUSTOM_GLYPH, frame);
    if (custom == NULL) {
        return;
    }
    custom->data.glyph.emote = -1;
    if (is_custom && index < state->emotes.count) {
        custom->data.glyph.emote = (int32_t)index;
        custom->data.glyph.cluster = str_from_cstr(state->emotes.items[index].name);
    } else if (!is_custom && index < emoji_count()) {
        custom->data.glyph.cluster = str_from_cstr(emoji_at(index)->utf8);
    }
    rich_view_glyph_element(custom, side);
}

void rich_view_glyph(const AppState *state, StrSlice name, float side, Arena *frame) {
    int32_t standard = emoji_find(name);
    if (standard >= 0) {
        rich_view_glyph_item(state, false, (uint32_t)standard, side, frame);
        return;
    }
    int32_t custom_index = emote_table_find(&state->emotes, name);
    if (custom_index >= 0) {
        rich_view_glyph_item(state, true, (uint32_t)custom_index, side, frame);
        return;
    }
    UiCustom *custom = rich_view_custom(state, UI_CUSTOM_GLYPH, frame);
    if (custom != NULL) {
        custom->data.glyph.emote = -1;
        custom->data.glyph.cluster = name;  // Drawn as plain text.
        custom->data.glyph.is_text = true;
        rich_view_glyph_element(custom, side);
    }
}
