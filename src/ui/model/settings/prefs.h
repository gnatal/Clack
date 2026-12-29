#ifndef CLACK_UI_PREFS_H
#define CLACK_UI_PREFS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/theme/theme.h"

#define UI_ZOOM_MIN_PCT       75u
#define UI_ZOOM_MAX_PCT       150u
#define UI_ZOOM_DEFAULT_PCT   100u
#define UI_ZOOM_STEP_PCT      10u
#define PREFS_MAX_BYTES       8192u
#define UI_TRANSLATE_URL_MAX  256u
#define UI_TRANSLATE_LANG_MAX 16u
#define UI_NOTIFY_KEYWORDS_MAX 400u
#define UI_IDLE_MINUTES_DEFAULT 10u
#define UI_IDLE_MINUTES_MAX     240u
#define UI_DEVICE_NAME_MAX      96u
#define UI_CALENDAR_PATH_MAX    256u
#define UI_CAPTIONS_MODEL_MAX   512u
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
    bool link_unfurling;
    bool read_receipts;
    bool translate_enabled;
    bool translate_consented;
    char translate_url[UI_TRANSLATE_URL_MAX];
    char translate_lang[UI_TRANSLATE_LANG_MAX];
    bool notify_desktop;
    bool notify_sounds;
    bool notify_badge;
    bool notify_previews;
    bool quiet_hours;
    uint16_t quiet_start_min;
    uint16_t quiet_end_min;
    uint32_t dnd_until_s;
    uint32_t idle_minutes;
    char notify_keywords[UI_NOTIFY_KEYWORDS_MAX];
    char default_mic[UI_DEVICE_NAME_MAX];
    char default_speaker[UI_DEVICE_NAME_MAX];
    char default_camera[UI_DEVICE_NAME_MAX];
    bool call_background_blur;
    bool call_live_captions;
    char captions_model_path[UI_CAPTIONS_MODEL_MAX];
    bool calendar_auto_status;
    char calendar_ics_path[UI_CALENDAR_PATH_MAX];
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
