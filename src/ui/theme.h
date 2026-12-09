#ifndef CLACK_UI_THEME_H
#define CLACK_UI_THEME_H

#include "clay.h"

// All sizes are in logical points; the renderer scales them by the window's
// pixel density so text stays crisp on HiDPI displays.

// --- Colors (0-255 per channel) ---
#define THEME_BG             ((Clay_Color){27, 29, 34, 255})
#define THEME_PANEL          ((Clay_Color){20, 22, 26, 255})
#define THEME_INPUT_BG       ((Clay_Color){40, 43, 50, 255})
#define THEME_ROW_HOVER      ((Clay_Color){34, 37, 43, 255})
#define THEME_DIVIDER        ((Clay_Color){46, 49, 56, 255})
#define THEME_TEXT           ((Clay_Color){222, 224, 228, 255})
#define THEME_TEXT_DIM       ((Clay_Color){140, 145, 155, 255})
#define THEME_ACCENT_SELF    ((Clay_Color){95, 200, 140, 255})
#define THEME_ACCENT_PEER    ((Clay_Color){110, 165, 255, 255})
#define THEME_CURSOR         ((Clay_Color){230, 232, 236, 255})
#define THEME_STATUS_OK      ((Clay_Color){80, 200, 120, 255})
#define THEME_STATUS_WAIT    ((Clay_Color){230, 180, 70, 255})
#define THEME_STATUS_ERROR   ((Clay_Color){230, 90, 90, 255})
#define THEME_SIDEBAR        ((Clay_Color){22, 24, 29, 255})
#define THEME_ROW_ACTIVE     ((Clay_Color){52, 72, 120, 255})
#define THEME_BADGE          ((Clay_Color){220, 70, 80, 255})
#define THEME_BUTTON         ((Clay_Color){56, 96, 190, 255})
#define THEME_BUTTON_HOVER   ((Clay_Color){70, 112, 210, 255})
#define THEME_BUTTON_QUIET   ((Clay_Color){44, 47, 55, 255})
#define THEME_BACKDROP       ((Clay_Color){0, 0, 0, 150})
#define THEME_MODAL          ((Clay_Color){33, 36, 42, 255})
#define THEME_OFFLINE        ((Clay_Color){95, 100, 110, 255})
#define THEME_SELECTION      ((Clay_Color){70, 110, 210, 120})
#define THEME_ICON_BUTTON       ((Clay_Color){255, 255, 255, 28})
#define THEME_ICON_BUTTON_HOVER ((Clay_Color){255, 255, 255, 56})
// Media: the dark disc behind the play icon on a video, and the viewer.
#define THEME_MEDIA_SCRIM    ((Clay_Color){0, 0, 0, 140})
#define THEME_VIEWER_BG      ((Clay_Color){8, 9, 11, 255})
#define THEME_LINK           ((Clay_Color){120, 165, 255, 255})
#define THEME_LINK_HOVER     ((Clay_Color){160, 192, 255, 255})

// --- Spacing ---
#define THEME_PAD_S   6
#define THEME_PAD_M   12
#define THEME_PAD_L   18
#define THEME_RADIUS  8
#define THEME_INPUT_HEIGHT 42
#define THEME_CURSOR_WIDTH 2
#define THEME_SIDEBAR_WIDTH 232
#define THEME_MEMBERS_WIDTH 210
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
    FONT_ID_COUNT = 6,
} FontId;

#define FONT_SIZE_BODY    15
#define FONT_SIZE_SMALL   12
#define FONT_SIZE_TITLE   30
#define FONT_SIZE_HEADING 21

#endif
