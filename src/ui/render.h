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

// How far an input line is scrolled left (points) so its caret stays
// visible. Shared by the renderer and mouse hit testing so a click lands on
// the character drawn under it.
static inline float render_input_scroll(float caret_x, float caret_w, float box_w) {
    return (caret_x + caret_w > box_w) ? caret_x + caret_w - box_w : 0.0f;
}

static inline float render_input_scroll_y(float caret_y, float line_h, float box_h) {
    return (caret_y + line_h > box_h) ? caret_y + line_h - box_h : 0.0f;
}

// Payload for Clay "custom" elements: things Clay cannot express itself.
// Allocated from the frame arena by the components.
typedef enum {
    UI_CUSTOM_INPUT_LINE,  // Single-line text with a cursor and horizontal scroll.
    UI_CUSTOM_RICH_TEXT,   // Wrapped text with color emoji and emotes (rich_view.h).
    UI_CUSTOM_GLYPH,       // One emoji or emote filling the element.
    UI_CUSTOM_ICON,        // A small vector icon (UiIconKind) filling the element.
} UiCustomKind;

// Drawn as shapes, not font glyphs: the UI font has no reliable symbols for
// these and an emoji fallback would draw them in color.
typedef enum {
    UI_ICON_PLAY,      // Right-pointing triangle.
    UI_ICON_PAUSE,     // Two bars.
    UI_ICON_EXPAND,    // Four corners pointing out: open full screen.
    UI_ICON_COLLAPSE,  // Four corners pointing in: leave full screen.
    UI_ICON_CLOSE,     // An X.
    UI_ICON_PLUS,      // Attach +.
    UI_ICON_SMILE,     // Emoji smiley face.
    UI_ICON_VIDEO,     // Video camera outline.
    UI_ICON_MIC,       // Microphone outline.
    UI_ICON_CODE,          // Code block chevrons < / >.
    UI_ICON_SEND,          // Paper plane send icon.
    UI_ICON_CHEVRON_DOWN,  // Small downward chevron v.
    UI_ICON_ADD_REACTION,  // Smiley with a small + at its top-right.
    UI_ICON_THREAD,        // Speech bubble with two text lines.
    UI_ICON_FORWARD,       // Arrow curving up and to the right.
    UI_ICON_MORE_VERTICAL, // Three stacked dots (overflow menu).
    UI_ICON_BELL,          // Bell outline (Activity).
    UI_ICON_BOOKMARK,      // Bookmark ribbon outline (Later / saved).
    UI_ICON_UNREADS,       // Bulleted list (All Unreads).
    UI_ICON_PLANE,         // Paper plane outline (Scheduled / sent).
    UI_ICON_SEARCH,        // Magnifying glass (Browse channels).
    UI_ICON_PEOPLE,        // Two head-and-shoulders outlines (group DM).
    UI_ICON_SECTIONS,      // Stacked layers (sidebar sections).
    UI_ICON_PHONE,         // Telephone handset (audio call).
    UI_ICON_SLIDERS,       // Three sliders (audio / camera devices).
    UI_ICON_STAR,          // Star outline (not starred).
    UI_ICON_STAR_FILLED,   // Solid star (starred).
    UI_ICON_INFO,          // Circled i (details).
    UI_ICON_DOC,           // Page with a folded corner (canvases & lists).
    UI_ICON_PIN,           // Push pin (pinned messages).
    UI_ICON_BELL_OFF,      // Bell with a slash (muted).
    UI_ICON_GEAR,          // Cog (preferences).
    UI_ICON_CHEVRON_RIGHT, // Small right chevron > (collapsed section).
    UI_ICON_MIC_OFF,       // Microphone with slash (muted).
    UI_ICON_VIDEO_OFF,     // Camera with slash (video off).
    UI_ICON_SCREEN_SHARE,  // Monitor with upward share arrow.
    UI_ICON_RECORD,        // Concentric record ring + center dot.
    UI_ICON_BLUR,          // Soft-focus concentric portrait/blur rings.
    UI_ICON_CAPTIONS,      // Rounded caption box with subtitle bars.
    UI_ICON_SHIELD,        // Shield outline (Relay-Only IP privacy).
} UiIconKind;

typedef struct {
    UiCustomKind kind;
    const EmoteTable *emotes;  // Textures for emote runs and glyphs.
    union {
        struct {
            StrSlice text;
            const RichLayout *layout;  // NULL: draw `text` plainly (placeholder).
            float caret_x;             // Points from the line start.
            float caret_y;             // Points from the top of the text (Part 12 multi-line).
            bool multiline;            // Top-aligned with vertical scroll when true.
            size_t sel_start;          // Selected bytes of `text`; equal = none.
            size_t sel_end;
            bool is_placeholder;
            bool has_focus;  // Only the focused field draws a caret.
        } input_line;
        struct {
            const RichLayout *layout;
            StrSlice source;    // The text laid out (selection measuring).
            Clay_Color color;
            uint16_t font_id;   // FONT_ID_BODY (0) for messages; bold/small for names (Part 11).
            size_t sel_start;   // Selected source bytes; equal = none.
            size_t sel_end;
        } rich_text;
        struct {
            StrSlice cluster;  // Emoji UTF-8, or the emote name.
            int32_t emote;     // Emote table index, or -1 for an emoji.
            bool is_text;      // Unknown name: draw `cluster` as text.
        } glyph;
        struct {
            UiIconKind kind;
            Clay_Color color;
        } icon;
    } data;
} UiCustom;

// Draws one frame. Returns true when something could not be drawn yet
// (emoji waiting for the per-frame rasterization budget): draw again soon.
// `reduced_motion`: freeze animated emotes on frame 0 (Part 11).
bool ui_render(SDL_Renderer *renderer, UiText *text, Clay_RenderCommandArray commands,
               bool reduced_motion);

// Part 22: keyboard focus ring around a laid-out element.
void ui_render_focus_ring(SDL_Renderer *renderer, UiText *text, Clay_BoundingBox box, Clay_Color color);

#endif
