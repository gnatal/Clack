#include "ui/components/settings/settings_internal.h"

#include "core/i18n.h"
#include "ui/components/settings/account_views.h"
#include "ui/render/view.h"

static void settings_text_action(const char *id, StrSlice label) {
    Clay_ElementId eid = Clay_GetElementId(clay_str(str_from_cstr(id)));
    bool hovered = Clay_PointerOver(eid);
    CLAY({
        .id = eid,
        .layout = {.padding = {8, 8, 5, 5}},
        .backgroundColor = hovered ? THEME_ROW_HOVER : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static void settings_zoom_card(const AppState *state, Arena *frame) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = CLAY_PADDING_ALL(10),
                     .childGap = 8},
          .backgroundColor = THEME_INPUT_BG,
          .cornerRadius = CLAY_CORNER_RADIUS(6),
          .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)}}) {
        CLAY_TEXT(clay_str(str_from_cstr(TR("Text Zoom (Cmd/Ctrl +, -, 0)"))), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT,
        }));
        CLAY({.layout = {.childGap = 8, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            settings_text_action(SETTINGS_ZOOM_OUT_ID, str_from_cstr(" - "));
            CLAY_TEXT(clay_str(ui_frame_format(frame, "%u%%", (unsigned)state->prefs.zoom_pct)),
                      CLAY_TEXT_CONFIG({
                          .fontId = FONT_ID_BOLD,
                          .fontSize = FONT_SIZE_BODY,
                          .textColor = THEME_TEXT,
                          .wrapMode = CLAY_TEXT_WRAP_NONE,
                      }));
            settings_text_action(SETTINGS_ZOOM_IN_ID, str_from_cstr(" + "));
            settings_text_action(SETTINGS_ZOOM_RESET_ID, str_from_cstr(TR("Reset 100%")));
        }
    }
}

static void settings_density_card(const AppState *state) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = CLAY_PADDING_ALL(10),
                     .childGap = 8},
          .backgroundColor = THEME_INPUT_BG,
          .cornerRadius = CLAY_CORNER_RADIUS(6),
          .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)}}) {
        CLAY_TEXT(clay_str(str_from_cstr(TR("Message Density"))), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT,
        }));
        CLAY({.layout = {.childGap = 8}}) {
            settings_choice_button(SETTINGS_DENSITY_ID, (uint32_t)UI_DENSITY_COMFORTABLE,
                                   TR("Comfortable"), state->prefs.density == UI_DENSITY_COMFORTABLE);
            settings_choice_button(SETTINGS_DENSITY_ID, (uint32_t)UI_DENSITY_COMPACT,
                                   TR("Compact"), state->prefs.density == UI_DENSITY_COMPACT);
        }
    }
}

static void settings_read_receipts_toggle(const AppState *state) {
    bool is_on = state->prefs.read_receipts;
    Clay_ElementId eid = CLAY_ID(SETTINGS_READ_RECEIPTS_ID);
    bool hovered = Clay_PointerOver(eid);
    CLAY({
        .id = eid,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                   .padding = {12, 12, 10, 10},
                   .layoutDirection = CLAY_TOP_TO_BOTTOM,
                   .childGap = 3},
        .backgroundColor = hovered ? THEME_ROW_HOVER : THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(8),
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 12,
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
                CLAY_TEXT(clay_str(str_from_cstr(TR("Send & show read receipts (Seen by)"))), CLAY_TEXT_CONFIG({
                    .fontId = FONT_ID_SMALL_BOLD,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = THEME_TEXT,
                }));
            }
            account_switch_pill(is_on);
        }
        settings_small(str_from_cstr(TR("When on, channel members can see how far you have read, and you see "
                                        "\"Seen by\" under your messages. Off: your read position stays private.")),
                       THEME_TEXT_DIM);
    }
}

static void settings_translate_card(const AppState *state, Arena *frame) {
    bool tr_on = state->prefs.translate_enabled;
    CLAY({
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                   .padding = {12, 12, 10, 10},
                   .layoutDirection = CLAY_TOP_TO_BOTTOM,
                   .childGap = 6},
        .backgroundColor = THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = tr_on ? THEME_FOCUS_BORDER : THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        Clay_ElementId tr_id = CLAY_ID(SETTINGS_TRANSLATE_TOGGLE_ID);
        CLAY({
            .id = tr_id,
            .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
            .backgroundColor = Clay_PointerOver(tr_id) ? THEME_ROW_HOVER : THEME_INPUT_BG,
            .cornerRadius = CLAY_CORNER_RADIUS(4),
        }) {
            const char *tr_lbl = tr_on
                                     ? TR("[ON] Message Translation (Opt-in LibreTranslate)")
                                     : TR("[OFF] Message Translation (Disabled by default for E2EE privacy)");
            CLAY_TEXT(clay_str(str_from_cstr(tr_lbl)), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL_BOLD,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = tr_on ? THEME_BUTTON : THEME_TEXT,
            }));
        }
        settings_small(ui_frame_format(frame, TR("Endpoint: %s  |  Target: %s"),
                                       state->prefs.translate_url, state->prefs.translate_lang),
                       THEME_TEXT_DIM);
        CLAY({.layout = {.childGap = 8}}) {
            settings_action(SETTINGS_TRANSLATE_CONFIG_ID, UI_ICON_SLIDERS,
                            str_from_cstr(TR("Configure endpoint & language...")), frame);
        }
    }
}

void settings_tab_display(const AppState *state, Arena *frame) {
    settings_heading(TR("Display & Accessibility"));
    settings_small(str_from_cstr(TR("Adjust text scale, message density, and motion preferences. "
                                    "Changes apply immediately and are saved automatically.")),
                   THEME_TEXT_DIM);

    settings_zoom_card(state, frame);
    settings_density_card(state);
    SettingsToggle motion = {
        .id = CLAY_ID(SETTINGS_REDUCED_MOTION_ID),
        .label_on = TR("[ON] Reduced Motion (animated emotes paused on frame 0)"),
        .label_off = TR("[OFF] Reduced Motion (click to pause animated emotes)"),
        .is_on = state->prefs.reduced_motion,
        .is_card = true,
    };
    settings_toggle(&motion);
    SettingsToggle previews = {
        .id = CLAY_ID(SETTINGS_LINK_UNFURL_ID),
        .label_on = TR("[ON] Link Previews (Client-Side OpenGraph Unfurling)"),
        .label_off = TR("[OFF] Link Previews (Opt-in; off by default for IP privacy)"),
        .hint = TR("Fetches link titles directly from your device (never via the hub) "
                   "with no cookies and strict private-IP blocking."),
        .is_on = state->prefs.link_unfurling,
        .is_card = true,
    };
    settings_toggle(&previews);
    settings_read_receipts_toggle(state);
    settings_translate_card(state, frame);
}
