#include "ui/components/settings/settings_internal.h"

#include "core/i18n.h"
#include "ui/components/settings/account_views.h"
#include "ui/components/widgets/avatar.h"
#include "ui/components/chat/input_bar.h"
#include "ui/components/dialogs/modals.h"
#include "ui/render/view.h"

static void settings_profile_field(const AppState *state, uint32_t i, const char *label,
                                   const char *placeholder, Arena *frame) {
    InputFieldIndex index = (InputFieldIndex)(INPUT_FIELD_MODAL + i);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 6}}) {
        settings_small(str_from_cstr(label), THEME_TEXT_DIM);
        input_bar_field(state, &state->modal_inputs[i], str_from_cstr(placeholder),
                        i == state->modal_focus, index, false, frame);
    }
}

static void settings_avatar_preview(const AppState *state, Arena *frame) {
    const float size = 84.0f;
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    if (state->avatar_edit.stage == AVATAR_EDIT_NEW && state->avatar_edit.preview != NULL) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(size), CLAY_SIZING_FIXED(size)}},
              .image = {.imageData = state->avatar_edit.preview}}) {}
        return;
    }
    if (state->avatar_edit.stage == AVATAR_EDIT_REMOVE && self != NULL) {
        DirUser without = *self;
        without.avatar.has_avatar = false;
        avatar_view(state, &without, size, true, frame);
        return;
    }
    avatar_view(state, self, size, true, frame);
}

void settings_tab_profile(const AppState *state, Arena *frame) {
    settings_heading(TR("Profile"));
    settings_small(ui_frame_format(frame, TR("Everyone on this server sees these next to @%s."),
                                   state->config.user_name),
                   THEME_TEXT_DIM);

    CLAY({.layout = {.childGap = THEME_PAD_M, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        settings_avatar_preview(state, frame);
        CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = THEME_PAD_S}}) {
            settings_action(MODAL_AVATAR_PICK_ID, UI_ICON_PLUS, str_from_cstr(TR("Upload photo...")), frame);
            settings_action(MODAL_AVATAR_REMOVE_ID, UI_ICON_CLOSE, str_from_cstr(TR("Remove photo")), frame);
            settings_small(str_from_cstr(TR("Cropped to a square from the center.")), THEME_TEXT_DIM);
        }
    }

    settings_profile_field(state, 0u, TR("Display name"), TR("shown instead of your @name (optional)"), frame);
    settings_profile_field(state, 1u, TR("Status"), TR("what you are up to (optional)"), frame);
    settings_profile_field(state, 2u, TR("Bio"), TR("a few words about you (optional)"), frame);
    account_settings_profile_extras(state, frame);

    const char *status = NULL;
    if (state->avatar_edit.stage == AVATAR_EDIT_CHOOSING) {
        status = TR("Choose a photo...");
    } else if (state->avatar_edit.stage == AVATAR_EDIT_PREPARING) {
        status = TR("Cropping the photo...");
    }
    if (status != NULL) {
        settings_small(str_from_cstr(status), THEME_TEXT_DIM);
    } else if (state->modal_error[0] != '\0') {
        settings_small(str_from_cstr(state->modal_error), THEME_STATUS_ERROR);
    }
}
