#include "ui/components/settings/settings_internal.h"

#include "core/i18n.h"
#include "ui/components/settings/account_views.h"
#include "ui/components/widgets/avatar.h"
#include "ui/components/chat/input_bar.h"
#include "ui/components/dialogs/modals.h"
#include "ui/render/view.h"

#define CROP_BOX_SIZE    200.0f
#define CROP_TRACK_WIDTH 140.0f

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

static bool settings_has_crop_view(const AppState *state) {
    AvatarEditStage stage = state->avatar_edit.stage;
    return (stage == AVATAR_EDIT_CROPPING || stage == AVATAR_EDIT_SAVING) && state->avatar_edit.preview != NULL;
}

static void settings_crop_box(const AppState *state, Arena *frame) {
    const AppAvatarEdit *edit = &state->avatar_edit;
    UiCustom *custom = arena_alloc(frame, sizeof(*custom), _Alignof(UiCustom));
    if (custom == NULL) {
        return;
    }
    AvatarCropRect rect = avatar_crop_rect(edit->crop, edit->preview_w, edit->preview_h);
    Clay_ElementId id = CLAY_ID(MODAL_AVATAR_CROP_ID);
    bool is_live = edit->drag == AVATAR_DRAG_PAN || Clay_PointerOver(id);
    *custom = (UiCustom){.kind = UI_CUSTOM_AVATAR_CROP};
    custom->data.avatar_crop.texture = edit->preview;
    custom->data.avatar_crop.source = (SDL_FRect){rect.x, rect.y, rect.side, rect.side};
    custom->data.avatar_crop.scrim = THEME_MEDIA_SCRIM;
    custom->data.avatar_crop.ring = is_live ? THEME_FOCUS_BORDER : THEME_DIVIDER;
    CLAY({
        .id = id,
        .layout = {.sizing = {CLAY_SIZING_FIXED(CROP_BOX_SIZE), CLAY_SIZING_FIXED(CROP_BOX_SIZE)}},
        .custom = {.customData = custom},
    }) {}
}

static void settings_crop_track(const AppState *state) {
    const float height = 4.0f;
    const float knob = 12.0f;
    CLAY({
        .id = CLAY_ID(MODAL_AVATAR_ZOOM_ID),
        .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(24)},
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
    }) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(knob)},
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            float fraction = avatar_crop_zoom_fraction(state->avatar_edit.crop);
            CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(fraction * (CROP_TRACK_WIDTH - knob)),
                                        CLAY_SIZING_FIXED(height)}},
                  .backgroundColor = THEME_ACCENT_PEER,
                  .cornerRadius = CLAY_CORNER_RADIUS(height / 2.0f)}) {}
            CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(knob), CLAY_SIZING_FIXED(knob)}},
                  .backgroundColor = THEME_TEXT,
                  .cornerRadius = CLAY_CORNER_RADIUS(knob / 2.0f)}) {}
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(height)}},
                  .backgroundColor = THEME_DIVIDER,
                  .cornerRadius = CLAY_CORNER_RADIUS(height / 2.0f)}) {}
        }
    }
}

static void settings_crop_view(const AppState *state, Arena *frame) {
    CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = THEME_PAD_S,
                     .childAlignment = {.x = CLAY_ALIGN_X_CENTER}}}) {
        settings_crop_box(state, frame);
        CLAY({.layout = {.childGap = THEME_PAD_S, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            settings_choice_button(MODAL_AVATAR_ZOOM_STEP_ID, 0u, "-", false);
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(CROP_TRACK_WIDTH)}}}) {
                settings_crop_track(state);
            }
            settings_choice_button(MODAL_AVATAR_ZOOM_STEP_ID, 1u, "+", false);
        }
    }
}

static void settings_avatar_preview(const AppState *state, Arena *frame) {
    if (settings_has_crop_view(state)) {
        settings_crop_view(state, frame);
        return;
    }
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
            if (settings_has_crop_view(state)) {
                settings_small(str_from_cstr(TR("Drag to move. Scroll or use the slider to zoom.")), THEME_TEXT_DIM);
            } else {
                settings_small(str_from_cstr(TR("You can move and zoom the photo after picking it.")), THEME_TEXT_DIM);
            }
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
        status = TR("Opening the photo...");
    } else if (state->avatar_edit.stage == AVATAR_EDIT_SAVING) {
        status = TR("Cropping the photo...");
    }
    if (status != NULL) {
        settings_small(str_from_cstr(status), THEME_TEXT_DIM);
    } else if (state->modal_error[0] != '\0') {
        settings_small(str_from_cstr(state->modal_error), THEME_STATUS_ERROR);
    }
}
