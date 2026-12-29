#ifndef CLACK_UI_COMPONENTS_SETTINGS_MODAL_H
#define CLACK_UI_COMPONENTS_SETTINGS_MODAL_H

#include "core/arena.h"
#include "ui/app/app.h"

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
#define SETTINGS_READ_RECEIPTS_ID   "SettingsReadReceipts"
#define SETTINGS_TRANSLATE_TOGGLE_ID "SettingsTranslateToggle"
#define SETTINGS_TRANSLATE_CONFIG_ID "SettingsTranslateConfig"
#define SETTINGS_INVITE_LINK_ID     "SettingsInviteLink"
#define SETTINGS_CALL_BLUR_ID       "SettingsCallBlur"
#define SETTINGS_CALL_CAPTIONS_ID   "SettingsCallCaptions"
#define SETTINGS_CAPTIONS_MODEL_ID  "SettingsCaptionsModel"
#define POLISH_ACTION_ID            "PolishAction"

void settings_modal_panel(const AppState *state, Arena *frame);

#endif
