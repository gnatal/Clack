#ifndef CLACK_UI_RENDER_H
#define CLACK_UI_RENDER_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stddef.h>

#include "clay.h"
#include "core/str.h"
#include "ui/model/tables/emote_table.h"
#include "ui/model/text/rich_text.h"
#include "ui/render/text.h"

static inline float render_input_scroll(float caret_x, float caret_w, float box_w) {
    return (caret_x + caret_w > box_w) ? caret_x + caret_w - box_w : 0.0f;
}

static inline float render_input_scroll_y(float caret_y, float line_h, float box_h) {
    return (caret_y + line_h > box_h) ? caret_y + line_h - box_h : 0.0f;
}

typedef enum {
    UI_CUSTOM_INPUT_LINE,
    UI_CUSTOM_RICH_TEXT,
    UI_CUSTOM_GLYPH,
    UI_CUSTOM_ICON,
    UI_CUSTOM_AVATAR_CROP,
    UI_CUSTOM_SHARED_SCREEN,
} UiCustomKind;

typedef enum {
    UI_ICON_PLAY,
    UI_ICON_PAUSE,
    UI_ICON_EXPAND,
    UI_ICON_COLLAPSE,
    UI_ICON_CLOSE,
    UI_ICON_PLUS,
    UI_ICON_SMILE,
    UI_ICON_VIDEO,
    UI_ICON_MIC,
    UI_ICON_CODE,
    UI_ICON_SEND,
    UI_ICON_CHEVRON_DOWN,
    UI_ICON_ADD_REACTION,
    UI_ICON_THREAD,
    UI_ICON_FORWARD,
    UI_ICON_MORE_VERTICAL,
    UI_ICON_BELL,
    UI_ICON_BOOKMARK,
    UI_ICON_UNREADS,
    UI_ICON_PLANE,
    UI_ICON_SEARCH,
    UI_ICON_PEOPLE,
    UI_ICON_SECTIONS,
    UI_ICON_PHONE,
    UI_ICON_SLIDERS,
    UI_ICON_STAR,
    UI_ICON_STAR_FILLED,
    UI_ICON_INFO,
    UI_ICON_DOC,
    UI_ICON_PIN,
    UI_ICON_BELL_OFF,
    UI_ICON_GEAR,
    UI_ICON_CHEVRON_RIGHT,
    UI_ICON_MIC_OFF,
    UI_ICON_VIDEO_OFF,
    UI_ICON_SCREEN_SHARE,
    UI_ICON_RECORD,
    UI_ICON_BLUR,
    UI_ICON_CAPTIONS,
    UI_ICON_SHIELD,
    UI_ICON_CLOCK,
    UI_ICON_PERSON,
    UI_ICON_MAIL,
    UI_ICON_COPY,
    UI_ICON_CHECKBOX,
    UI_ICON_CHECKBOX_CHECKED,
    UI_ICON_PENCIL,
} UiIconKind;

#define UI_INK_MAX_POINTS 32u

typedef struct {
    Clay_Color color;
    float width;
    uint32_t point_count;
    SDL_FPoint points[UI_INK_MAX_POINTS];
} UiInkStroke;

typedef struct {
    UiCustomKind kind;
    const EmoteTable *emotes;
    union {
        struct {
            StrSlice text;
            const RichLayout *layout;
            float caret_x;
            float caret_y;
            bool multiline;
            size_t sel_start;
            size_t sel_end;
            bool is_placeholder;
            bool has_focus;
        } input_line;
        struct {
            const RichLayout *layout;
            StrSlice source;
            Clay_Color color;
            uint16_t font_id;
            size_t sel_start;
            size_t sel_end;
        } rich_text;
        struct {
            StrSlice cluster;
            int32_t emote;
            bool is_text;
        } glyph;
        struct {
            UiIconKind kind;
            Clay_Color color;
        } icon;
        struct {
            SDL_Texture *texture;
            SDL_FRect source;
            Clay_Color scrim;
            Clay_Color ring;
        } avatar_crop;
        struct {
            SDL_Texture *texture;
            const UiInkStroke *strokes;
            uint32_t stroke_count;
        } shared_screen;
    } data;
} UiCustom;

bool ui_render(SDL_Renderer *renderer, UiText *text, Clay_RenderCommandArray commands,
               bool reduced_motion);

void ui_render_focus_ring(SDL_Renderer *renderer, UiText *text, Clay_BoundingBox box, Clay_Color color);

#endif
