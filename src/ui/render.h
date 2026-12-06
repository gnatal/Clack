#ifndef CLACK_UI_RENDER_H
#define CLACK_UI_RENDER_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stddef.h>

#include "clay.h"
#include "core/str.h"
#include "ui/text.h"

// Draws Clay render commands with the SDL3 2D renderer. Clay works in logical
// points; every coordinate is multiplied by the pixel density here.

// Payload for Clay "custom" elements: things Clay cannot express itself.
typedef enum {
    UI_CUSTOM_INPUT_LINE,  // Single-line text with a cursor and horizontal scroll.
} UiCustomKind;

typedef struct {
    UiCustomKind kind;
    union {
        struct {
            StrSlice text;
            size_t cursor;  // Byte offset into text (code point boundary).
            bool is_placeholder;
            bool has_focus;  // Only the focused field draws a caret.
        } input_line;
    } data;
} UiCustom;

void ui_render(SDL_Renderer *renderer, UiText *text, Clay_RenderCommandArray commands);

#endif
