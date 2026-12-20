#ifndef CLACK_UI_COMPONENTS_SETTINGS_INTERNAL_H
#define CLACK_UI_COMPONENTS_SETTINGS_INTERNAL_H

#include "ui/render/clay_util.h"
#include "ui/components/widgets/icon.h"
#include "ui/components/settings/settings_modal.h"
#include "ui/theme/theme.h"

typedef struct {
    Clay_ElementId id;
    const char *label_on;
    const char *label_off;
    const char *hint;
    bool is_on;
    bool is_card;
} SettingsToggle;

void settings_small(StrSlice text, Clay_Color color);
void settings_heading(const char *text);
void settings_action_id(Clay_ElementId eid, UiIconKind icon, StrSlice label, Arena *frame);
void settings_action(const char *id, UiIconKind icon, StrSlice label, Arena *frame);
void settings_choice_button(const char *id_prefix, uint32_t index, const char *label,
                            bool is_selected);
void settings_toggle(const SettingsToggle *toggle);

void settings_tab_appearance(const AppState *state, Arena *frame);
void settings_tab_display(const AppState *state, Arena *frame);
void settings_tab_profile(const AppState *state, Arena *frame);
void settings_tab_devices(const AppState *state, Arena *frame);
void settings_tab_account(const AppState *state, Arena *frame);
void settings_tab_about(const AppState *state, Arena *frame);

#endif
