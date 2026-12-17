#ifndef CLACK_UI_PREFS_H
#define CLACK_UI_PREFS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/theme.h"

// Local user preferences (Part 11): selected VS Code theme, font zoom,
// message density, and reduced-motion accessibility setting.
// Stored as a small bounded JSON file (`prefs.json`) in `--data-dir`.

#define UI_ZOOM_MIN_PCT       75u
#define UI_ZOOM_MAX_PCT       150u
#define UI_ZOOM_DEFAULT_PCT   100u
#define UI_ZOOM_STEP_PCT      10u
#define PREFS_MAX_BYTES       8192u
#define UI_TRANSLATE_URL_MAX  256u
#define UI_TRANSLATE_LANG_MAX 16u
#define UI_NOTIFY_KEYWORDS_MAX 400u   // Comma-separated (ui/notify_rules.h caps the list).
#define UI_IDLE_MINUTES_DEFAULT 10u
#define UI_IDLE_MINUTES_MAX     240u
#define UI_DEVICE_NAME_MAX      96u
#define UI_CALENDAR_PATH_MAX    256u
#define UI_UPDATE_URL_MAX       256u
#define UI_LANGUAGE_MAX         16u

typedef enum {
    UI_DENSITY_COMFORTABLE = 0,
    UI_DENSITY_COMPACT     = 1,
} UiDensity;

typedef struct {
    char theme_id[UI_THEME_ID_MAX];
    uint32_t zoom_pct;
    UiDensity density;
    bool reduced_motion;
    bool link_unfurling;  // Opt-in client-side OpenGraph previews (Part 12; off by default).
    // Part 14A: send our read cursor to channel members and show theirs
    // ("Seen by"). Off by default: without it the hub only relays our
    // cursor to our own devices.
    bool read_receipts;
    // Part 14B: strictly opt-in message-level translation (off by default).
    bool translate_enabled;
    bool translate_consented;
    char translate_url[UI_TRANSLATE_URL_MAX];
    char translate_lang[UI_TRANSLATE_LANG_MAX];
    // Part 15: notifications (all local).
    bool notify_desktop;       // OS banners.
    bool notify_sounds;
    bool notify_badge;         // Dock / taskbar badge and the tray count.
    bool notify_previews;      // Message text inside banners (off: "New message").
    bool quiet_hours;
    uint16_t quiet_start_min;  // Minute of the day (local time).
    uint16_t quiet_end_min;
    uint32_t dnd_until_s;      // Manual snooze, Unix seconds; 0 = none.
    uint32_t idle_minutes;     // Away after this long without input; 0 = never.
    char notify_keywords[UI_NOTIFY_KEYWORDS_MAX];
    // Part 19: Audio/Video defaults, background blur, opt-in local captions & calendar.
    char default_mic[UI_DEVICE_NAME_MAX];
    char default_speaker[UI_DEVICE_NAME_MAX];
    char default_camera[UI_DEVICE_NAME_MAX];
    bool call_background_blur;
    bool call_live_captions;
    bool calendar_auto_status;
    char calendar_ics_path[UI_CALENDAR_PATH_MAX];
    // Part 22: opt-in update checks (they reveal this IP to the update
    // host), an optional self-hosted mirror for the signed manifest, and
    // the UI language ("" follows the system locale).
    bool update_checks;
    char update_url[UI_UPDATE_URL_MAX];
    char language[UI_LANGUAGE_MAX];
} UiPrefs;

void ui_prefs_defaults(UiPrefs *prefs);
uint32_t ui_prefs_clamp_zoom(uint32_t pct);

bool ui_prefs_parse(StrSlice json, UiPrefs *out_prefs);
ErrCode ui_prefs_format(const UiPrefs *prefs, char *out, size_t cap, size_t *out_len);

ErrCode ui_prefs_load(const char *path, UiPrefs *out_prefs);
ErrCode ui_prefs_save(const char *path, const UiPrefs *prefs);

#endif
