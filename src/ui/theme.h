#ifndef CLACK_UI_THEME_H
#define CLACK_UI_THEME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "clay.h"
#include "core/str.h"

// All sizes are in logical points; the renderer scales them by the window's
// pixel density so text stays crisp on HiDPI displays.
//
// Part 11: runtime VS Code-compatible theme engine. Built-in presets mirror
// VS Code themes (Dark+, Light+, One Dark Pro, Monokai, Dracula, Solarized,
// GitHub, Tokyo Night, High Contrast), and custom VS Code `*-color-theme.json`
// files can be imported at runtime (ui/theme_json.h).

#define UI_THEME_ID_MAX     64u
#define UI_THEME_NAME_MAX   64u
#define UI_THEME_MAX_CUSTOM 32u

// Syntax palette mapped from VS Code `tokenColors` scopes; used in Settings
// theme previews and Part 12 syntax-highlighted code blocks.
typedef struct {
    Clay_Color keyword;
    Clay_Color string;
    Clay_Color comment;
    Clay_Color number;
    Clay_Color function;
    Clay_Color type;
    Clay_Color operator_tok;
    Clay_Color variable;
    Clay_Color diff_add;
    Clay_Color diff_del;
} UiSyntaxColors;

typedef struct {
    char id[UI_THEME_ID_MAX];
    char name[UI_THEME_NAME_MAX];
    bool is_light;
    bool is_high_contrast;
    bool is_custom;

    // Workbench & chat surfaces.
    Clay_Color bg;
    Clay_Color panel;
    Clay_Color sidebar;
    Clay_Color activity_bar;
    Clay_Color input_bg;
    Clay_Color row_hover;
    Clay_Color row_active;
    Clay_Color row_active_text;
    Clay_Color divider;
    Clay_Color focus_border;
    Clay_Color modal;
    Clay_Color backdrop;
    Clay_Color code_bg;

    // Text & accents.
    Clay_Color text;
    Clay_Color text_dim;
    Clay_Color text_on_accent;
    Clay_Color accent_self;
    Clay_Color accent_peer;
    Clay_Color cursor;
    Clay_Color link;
    Clay_Color link_hover;
    Clay_Color selection;

    // Status, badges & controls.
    Clay_Color status_ok;
    Clay_Color status_wait;
    Clay_Color status_error;
    Clay_Color offline;
    Clay_Color badge;
    Clay_Color button;
    Clay_Color button_hover;
    Clay_Color button_quiet;
    Clay_Color icon_button;
    Clay_Color icon_button_hover;
    Clay_Color media_scrim;
    Clay_Color viewer_bg;

    UiSyntaxColors syntax;
} UiTheme;

// Active runtime theme (UI thread). Defaults to VS Code Dark+.
const UiTheme *ui_theme_active(void);
void ui_theme_set_active(const UiTheme *theme);

// Built-in VS Code theme presets.
size_t ui_theme_preset_count(void);
const UiTheme *ui_theme_preset_at(size_t index);
const UiTheme *ui_theme_find_preset(StrSlice id);
bool ui_theme_select_preset(StrSlice id);

// Returns bright white or near-black text for legible contrast on `bg`.
Clay_Color ui_theme_contrast_text(Clay_Color bg);
// Perceived luminance in 0..255 (BT.601).
float ui_theme_luminance(Clay_Color c);

// --- Active Theme Color Accessors ---
#define THEME_BG                (ui_theme_active()->bg)
#define THEME_PANEL             (ui_theme_active()->panel)
#define THEME_SIDEBAR           (ui_theme_active()->sidebar)
#define THEME_ACTIVITY_BAR      (ui_theme_active()->activity_bar)
#define THEME_INPUT_BG          (ui_theme_active()->input_bg)
#define THEME_ROW_HOVER         (ui_theme_active()->row_hover)
#define THEME_ROW_ACTIVE        (ui_theme_active()->row_active)
#define THEME_ROW_ACTIVE_TEXT   (ui_theme_active()->row_active_text)
#define THEME_DIVIDER           (ui_theme_active()->divider)
#define THEME_FOCUS_BORDER      (ui_theme_active()->focus_border)
#define THEME_TEXT              (ui_theme_active()->text)
#define THEME_TEXT_DIM          (ui_theme_active()->text_dim)
#define THEME_TEXT_ON_ACCENT    (ui_theme_active()->text_on_accent)
#define THEME_ACCENT_SELF       (ui_theme_active()->accent_self)
#define THEME_ACCENT_PEER       (ui_theme_active()->accent_peer)
#define THEME_CURSOR            (ui_theme_active()->cursor)
#define THEME_STATUS_OK         (ui_theme_active()->status_ok)
#define THEME_STATUS_WAIT       (ui_theme_active()->status_wait)
#define THEME_STATUS_ERROR      (ui_theme_active()->status_error)
#define THEME_BADGE             (ui_theme_active()->badge)
#define THEME_BUTTON            (ui_theme_active()->button)
#define THEME_BUTTON_HOVER      (ui_theme_active()->button_hover)
#define THEME_BUTTON_QUIET      (ui_theme_active()->button_quiet)
#define THEME_BACKDROP          (ui_theme_active()->backdrop)
#define THEME_MODAL             (ui_theme_active()->modal)
#define THEME_OFFLINE           (ui_theme_active()->offline)
#define THEME_SELECTION         (ui_theme_active()->selection)
#define THEME_ICON_BUTTON       (ui_theme_active()->icon_button)
#define THEME_ICON_BUTTON_HOVER (ui_theme_active()->icon_button_hover)
#define THEME_MEDIA_SCRIM       (ui_theme_active()->media_scrim)
#define THEME_VIEWER_BG         (ui_theme_active()->viewer_bg)
#define THEME_LINK              (ui_theme_active()->link)
#define THEME_LINK_HOVER        (ui_theme_active()->link_hover)
#define THEME_CODE_BG           (ui_theme_active()->code_bg)

// --- Spacing ---
#define THEME_PAD_S         6
#define THEME_PAD_M         12
#define THEME_PAD_L         18
#define THEME_RADIUS        8
#define THEME_INPUT_HEIGHT  42
#define THEME_CURSOR_WIDTH  2
#define THEME_SIDEBAR_WIDTH 232
#define THEME_MEMBERS_WIDTH THEME_SIDEBAR_WIDTH  // Both side panels look alike.
#define THEME_HEADER_HEIGHT 52
#define THEME_MODAL_WIDTH   420

// --- Fonts (ids index UiText's font table) ---
typedef enum {
    FONT_ID_BODY = 0,
    FONT_ID_BOLD = 1,
    FONT_ID_SMALL = 2,
    FONT_ID_TITLE = 3,       // Bold, large: the welcome screen's headline.
    FONT_ID_HEADING = 4,     // Bold: the welcome screen's form title.
    FONT_ID_SMALL_BOLD = 5,  // Bold at FONT_SIZE_SMALL: buttons, badges, card headings.
    FONT_ID_ITALIC = 6,      // Part 12: italic body text.
    FONT_ID_BOLD_ITALIC = 7, // Part 12: bold italic body text.
    FONT_ID_MONO = 8,        // Part 12: monospace inline code and fenced code blocks.
    FONT_ID_COUNT = 9,
} FontId;

#define FONT_SIZE_BODY    15
#define FONT_SIZE_SMALL   12
#define FONT_SIZE_TITLE   30
#define FONT_SIZE_HEADING 21

#endif
