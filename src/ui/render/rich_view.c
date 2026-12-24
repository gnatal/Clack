#include "ui/render/rich_view.h"

#include <stdalign.h>

#include "core/emoji_data.h"
#include "core/unicode.h"
#include "ui/render/clay_util.h"
#include "ui/render/render.h"
#include "ui/theme/theme.h"

static UiText *g_text = NULL;

void rich_view_begin_frame(UiText *text) {
    g_text = text;
}

static float rich_view_measure(const void *userdata, StrSlice text) {
    (void)userdata;
    return (g_text != NULL) ? ui_text_width_pt(g_text, FONT_ID_BODY, text) : 0.0f;
}

typedef struct {
    uint16_t font_id;
} InlineMeasureCtx;

static float rich_view_measure_inline(const void *userdata, StrSlice text) {
    const InlineMeasureCtx *ctx = userdata;
    return (g_text != NULL) ? ui_text_width_pt(g_text, ctx->font_id, text) : 0.0f;
}

static bool rich_view_has_emoji(StrSlice text) {
    bool has_non_ascii = false;
    for (size_t i = 0; i < text.len; i++) {
        if ((uint8_t)text.ptr[i] >= 0x80u) {
            has_non_ascii = true;
            break;
        }
    }
    if (!has_non_ascii) {
        return false;
    }
    size_t pos = 0;
    while (pos < text.len) {
        size_t next = unicode_next_grapheme(text.ptr, text.len, pos);
        if (next <= pos) {
            break;
        }
        if (unicode_cluster_is_emoji(str_make(text.ptr + pos, next - pos))) {
            return true;
        }
        pos = next;
    }
    return false;
}

static uint16_t rich_view_font_size(uint16_t font_id) {
    switch (font_id) {
    case FONT_ID_SMALL:
    case FONT_ID_SMALL_BOLD: return FONT_SIZE_SMALL;
    case FONT_ID_TITLE:      return FONT_SIZE_TITLE;
    case FONT_ID_HEADING:    return FONT_SIZE_HEADING;
    default:                 return FONT_SIZE_BODY;
    }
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
        .parse_markdown = is_message,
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
        CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({.fontId = FONT_ID_BODY, .fontSize = FONT_SIZE_BODY,
                                                    .textColor = color, .wrapMode = CLAY_TEXT_WRAP_WORDS}));
        return;
    }
    custom->data.rich_text.layout = layout;
    custom->data.rich_text.source = text;
    custom->data.rich_text.color = color;
    custom->data.rich_text.font_id = FONT_ID_BODY;
    custom->data.rich_text.sel_start = sel_start;
    custom->data.rich_text.sel_end = sel_end;
    CLAY({
        .id = id,
        .layout = {.sizing = {CLAY_SIZING_FIXED(layout->width), CLAY_SIZING_FIXED(layout->height)}},
        .custom = {.customData = custom},
    }) {}
}

void rich_view_wrapped(const AppState *state, StrSlice text, uint16_t font_id, Clay_Color color, float max_width,
                       Arena *frame) {
    if (text.len == 0) {
        return;
    }
    if (g_text == NULL || !rich_view_has_emoji(text)) {
        CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
            .fontId = font_id,
            .fontSize = rich_view_font_size(font_id),
            .textColor = color,
            .wrapMode = (max_width == RICH_NO_WRAP) ? CLAY_TEXT_WRAP_NONE : CLAY_TEXT_WRAP_WORDS,
        }));
        return;
    }
    RichLayout *layout = arena_alloc(frame, sizeof(RichLayout), alignof(RichLayout));
    UiCustom *custom = (layout != NULL) ? rich_view_custom(state, UI_CUSTOM_RICH_TEXT, frame) : NULL;
    if (custom == NULL) {
        CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
            .fontId = font_id,
            .fontSize = rich_view_font_size(font_id),
            .textColor = color,
            .wrapMode = (max_width == RICH_NO_WRAP) ? CLAY_TEXT_WRAP_NONE : CLAY_TEXT_WRAP_WORDS,
        }));
        return;
    }
    InlineMeasureCtx mctx = {.font_id = font_id};
    float line_h = ui_text_line_height_pt(g_text, font_id);
    RichStyle style = {
        .measure = rich_view_measure_inline,
        .resolve_emote = NULL,
        .userdata = &mctx,
        .line_height = line_h,
        .emoji_size = line_h,
        .jumbo_size = line_h,
        .resolve_shortcodes = false,
        .allow_jumbo = false,
    };
    if (rich_text_layout(text, max_width, &style, frame, layout) != ERR_OK) {
        CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
            .fontId = font_id,
            .fontSize = rich_view_font_size(font_id),
            .textColor = color,
            .wrapMode = (max_width == RICH_NO_WRAP) ? CLAY_TEXT_WRAP_NONE : CLAY_TEXT_WRAP_WORDS,
        }));
        return;
    }
    custom->data.rich_text.layout = layout;
    custom->data.rich_text.source = text;
    custom->data.rich_text.color = color;
    custom->data.rich_text.font_id = font_id;
    CLAY({
        .layout = {.sizing = {CLAY_SIZING_FIXED(layout->width), CLAY_SIZING_FIXED(layout->height)}},
        .custom = {.customData = custom},
    }) {}
}

void rich_view_inline(const AppState *state, StrSlice text, uint16_t font_id, Clay_Color color, Arena *frame) {
    rich_view_wrapped(state, text, font_id, color, RICH_NO_WRAP, frame);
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
        custom->data.glyph.cluster = name;
        custom->data.glyph.is_text = true;
        rich_view_glyph_element(custom, side);
    }
}
