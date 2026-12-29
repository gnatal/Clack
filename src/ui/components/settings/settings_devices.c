#include "ui/components/settings/settings_internal.h"

#include <string.h>

#include "core/i18n.h"
#include "ui/components/dialogs/modals.h"
#include "ui/render/view.h"

static void settings_device_list(const char *heading, const char *id_prefix,
                                 const CallDeviceInfo *items, uint32_t count,
                                 uint32_t selected_id) {
    settings_small(str_from_cstr(heading), THEME_TEXT_DIM);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 4}}) {
        uint32_t shown = (count > 4u) ? 4u : count;
        if (shown == 0) {
            settings_small(str_from_cstr(TR("No devices detected.")), THEME_OFFLINE);
        }
        for (uint32_t i = 0; i < shown; i++) {
            bool is_sel = items[i].id == selected_id;
            Clay_ElementId eid = Clay_GetElementIdWithIndex(clay_str(str_from_cstr(id_prefix)), i);
            Clay_Color bg = is_sel ? THEME_ROW_ACTIVE : THEME_INPUT_BG;
            CLAY({
                .id = eid,
                .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                           .padding = {THEME_PAD_M, THEME_PAD_M, 6, 6}},
                .backgroundColor = (Clay_PointerOver(eid) && !is_sel) ? THEME_ROW_HOVER : bg,
                .cornerRadius = CLAY_CORNER_RADIUS(6),
            }) {
                CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}},
                      .clip = {.horizontal = true}}) {
                    CLAY_TEXT(clay_str(str_from_cstr(items[i].name)), CLAY_TEXT_CONFIG({
                        .fontId = is_sel ? FONT_ID_SMALL_BOLD : FONT_ID_SMALL,
                        .fontSize = FONT_SIZE_SMALL,
                        .textColor = is_sel ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
                        .wrapMode = CLAY_TEXT_WRAP_NONE,
                    }));
                }
            }
        }
    }
}

static void settings_captions_model(const AppState *state, Arena *frame) {
    const char *path = state->prefs.captions_model_path;
    const char *slash = strrchr(path, '/');
    settings_small(str_from_cstr(TR("Captions what others say in a huddle. Needs whisper-cli (whisper.cpp) and a speech model.")),
                   THEME_TEXT_DIM);
    settings_small(path[0] == '\0' ? str_from_cstr(TR("No speech model chosen."))
                                   : ui_frame_format(frame, TR("Speech model: %s"), slash != NULL ? slash + 1 : path),
                   THEME_TEXT);
    settings_action(SETTINGS_CAPTIONS_MODEL_ID, UI_ICON_PLUS, str_from_cstr(TR("Choose speech model...")), frame);
}

void settings_tab_devices(const AppState *state, Arena *frame) {
    settings_heading(TR("Audio & Video Devices"));
    settings_small(str_from_cstr(TR("Select default call hardware and IP privacy mode.")), THEME_TEXT_DIM);
    uint32_t sel_mic = 0, sel_spk = 0, sel_cam = 0;
    if (state->call.engine != NULL) {
        call_engine_selected_devices(state->call.engine, &sel_mic, &sel_spk, &sel_cam);
    }
    settings_device_list(TR("Microphone"), MODAL_CALL_MIC_ID, state->call.devices.mics,
                         state->call.devices.mic_count, sel_mic);
    settings_device_list(TR("Speaker"), MODAL_CALL_SPEAKER_ID, state->call.devices.speakers,
                         state->call.devices.speaker_count, sel_spk);
    settings_device_list(TR("Camera"), MODAL_CALL_CAMERA_ID, state->call.devices.cameras,
                         state->call.devices.camera_count, sel_cam);

    SettingsToggle relay = {
        .id = CLAY_ID(MODAL_CALL_RELAY_ID),
        .label_on = TR("[ON] Relay-Only Privacy Mode (IP hidden from peers)"),
        .label_off = TR("[OFF] Relay-Only Privacy Mode (click to hide your IP)"),
        .is_on = state->call.relay_only_pref,
    };
    settings_toggle(&relay);
    SettingsToggle blur = {
        .id = CLAY_ID(SETTINGS_CALL_BLUR_ID),
        .label_on = TR("[ON] Background Blur (local CPU portrait filter)"),
        .label_off = TR("[OFF] Background Blur (click to enable on outgoing camera)"),
        .is_on = state->prefs.call_background_blur,
    };
    settings_toggle(&blur);
    SettingsToggle captions = {
        .id = CLAY_ID(SETTINGS_CALL_CAPTIONS_ID),
        .label_on = TR("[ON] On-Device Live Captions (zero cloud audio)"),
        .label_off = TR("[OFF] On-Device Live Captions (opt-in local transcription)"),
        .is_on = state->prefs.call_live_captions,
    };
    settings_toggle(&captions);
    settings_captions_model(state, frame);

    if (state->huddle.calendar_loaded && state->huddle.calendar.count > 0) {
        settings_small(ui_frame_format(frame, TR("Calendar (.ics): %u meeting(s) loaded"),
                                       (unsigned)state->huddle.calendar.count),
                       THEME_TEXT_DIM);
    }
}
