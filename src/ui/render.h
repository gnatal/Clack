#ifndef CLACK_UI_RENDER_H
#define CLACK_UI_RENDER_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stddef.h>

#include "clay.h"
#include "core/str.h"
#include "ui/emote_table.h"
#include "ui/rich_text.h"
#include "ui/text.h"

// Draws Clay render commands with the SDL3 2D renderer. Clay works in logical
// points; every coordinate is multiplied by the pixel density here.

// Payload for Clay "custom" elements: things Clay cannot express itself.
// Allocated from the frame arena by the components.
typedef enum {
    UI_CUSTOM_INPUT_LINE,  // Single-line text with a cursor and horizontal scroll.
    UI_CUSTOM_RICH_TEXT,   // Wrapped text with color emoji and emotes (rich_view.h).
    UI_CUSTOM_GLYPH,       // One emoji or emote filling the element.
} UiCustomKind;

typedef struct {
    UiCustomKind kind;
    const EmoteTable *emotes;  // Textures for emote runs and glyphs.
    union {
        struct {
            StrSlice text;
            const RichLayout *layout;  // NULL: draw `text` plainly (placeholder).
            float caret_x;             // Points from the line start.
            bool is_placeholder;
            bool has_focus;  // Only the focused field draws a caret.
        } input_line;
        struct {
            const RichLayout *layout;
            Clay_Color color;
        } rich_text;
        struct {
            StrSlice cluster;  // Emoji UTF-8, or the emote name.
            int32_t emote;     // Emote table index, or -1 for an emoji.
            bool is_text;      // Unknown name: draw `cluster` as text.
        } glyph;
    } data;
} UiCustom;

// Draws one frame. Returns true when something could not be drawn yet
// (emoji waiting for the per-frame rasterization budget): draw again soon.
bool ui_render(SDL_Renderer *renderer, UiText *text, Clay_RenderCommandArray commands);

#endif
