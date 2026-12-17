#ifndef CLACK_UI_COMPONENTS_SETTINGS_MODAL_H
#define CLACK_UI_COMPONENTS_SETTINGS_MODAL_H

#include "core/arena.h"
#include "ui/app.h"

#define SETTINGS_TAB_ID             "SettingsTab"
#define SETTINGS_THEME_PRESET_ID    "SettingsThemePreset"
#define SETTINGS_THEME_CUSTOM_ID    "SettingsThemeCustom"
#define SETTINGS_THEME_IMPORT_ID    "SettingsThemeImport"
#define SETTINGS_ZOOM_OUT_ID        "SettingsZoomOut"
#define SETTINGS_ZOOM_IN_ID         "SettingsZoomIn"
#define SETTINGS_ZOOM_RESET_ID      "SettingsZoomReset"
#define SETTINGS_DENSITY_ID         "SettingsDensity"
#define SETTINGS_REDUCED_MOTION_ID  "SettingsReducedMotion"
#define SETTINGS_LINK_UNFURL_ID     "SettingsLinkUnfurl"
#define SETTINGS_READ_RECEIPTS_ID   "SettingsReadReceipts"    // Part 14A.
#define SETTINGS_TRANSLATE_TOGGLE_ID "SettingsTranslateToggle" // Part 14B.
#define SETTINGS_TRANSLATE_CONFIG_ID "SettingsTranslateConfig" // Part 14B.
#define SETTINGS_INVITE_LINK_ID     "SettingsInviteLink"      // Part 13.
#define SETTINGS_CALL_BLUR_ID       "SettingsCallBlur"        // Part 19.
#define SETTINGS_CALL_CAPTIONS_ID   "SettingsCallCaptions"    // Part 19.
#define POLISH_ACTION_ID            "PolishAction"            // Part 22: CLAY_IDI(.., polish_action_index()).

// Tabbed Preferences / Settings panel (Part 11): Appearance (VS Code themes +
// JSON importer + live syntax preview), Display (zoom, density, reduced
// motion), Profile, Audio & Video devices, and Account.
void settings_modal_panel(const AppState *state, Arena *frame);

#endif
