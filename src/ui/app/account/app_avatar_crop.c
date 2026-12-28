#include "ui/app/app_internal.h"
#include "ui/render/view.h"

#define AVATAR_ZOOM_STEP       0.25f
#define AVATAR_ZOOM_PER_NOTCH  0.1f
#define AVATAR_WHEEL_MAX_NOTCH 5.0f

bool app_avatar_crop_is_open(const AppState *state) {
    return state->modal == MODAL_PROFILE && state->settings_tab == SETTINGS_TAB_PROFILE &&
           state->avatar_edit.stage == AVATAR_EDIT_CROPPING;
}

bool app_avatar_edit_is_busy(const AppState *state) {
    AvatarEditStage stage = state->avatar_edit.stage;
    return stage == AVATAR_EDIT_CHOOSING || stage == AVATAR_EDIT_PREPARING || stage == AVATAR_EDIT_SAVING;
}

void app_avatar_crop_set_zoom(AppState *state, float zoom) {
    if (!app_avatar_crop_is_open(state)) {
        return;
    }
    AppAvatarEdit *edit = &state->avatar_edit;
    edit->crop = avatar_crop_zoom_to(edit->crop, edit->preview_w, edit->preview_h, zoom);
    state->needs_redraw = true;
}

void app_avatar_crop_step_zoom(AppState *state, bool is_in) {
    float step = is_in ? AVATAR_ZOOM_STEP : -AVATAR_ZOOM_STEP;
    app_avatar_crop_set_zoom(state, state->avatar_edit.crop.zoom + step);
}

void app_avatar_crop_wheel(AppState *state, float notches) {
    float bounded = SDL_clamp(notches, -AVATAR_WHEEL_MAX_NOTCH, AVATAR_WHEEL_MAX_NOTCH);
    float zoom = state->avatar_edit.crop.zoom;
    app_avatar_crop_set_zoom(state, zoom + zoom * bounded * AVATAR_ZOOM_PER_NOTCH);
}

void app_avatar_drag_begin(AppState *state, AvatarDragKind kind, float x, float y) {
    if (!app_avatar_crop_is_open(state)) {
        return;
    }
    state->avatar_edit.drag = kind;
    state->avatar_edit.drag_x = x;
    state->avatar_edit.drag_y = y;
}

void app_avatar_drag_update(AppState *state, float x, float y) {
    AppAvatarEdit *edit = &state->avatar_edit;
    if (!app_avatar_crop_is_open(state)) {
        edit->drag = AVATAR_DRAG_NONE;
        return;
    }
    float side = ui_avatar_crop_box_side();
    switch (edit->drag) {
    case AVATAR_DRAG_NONE:
        return;
    case AVATAR_DRAG_ZOOM:
        app_avatar_crop_set_zoom(state, avatar_crop_zoom_at_fraction(ui_avatar_zoom_fraction_at(x)));
        return;
    case AVATAR_DRAG_PAN:
        if (side > 0.0f) {
            edit->crop = avatar_crop_pan_by(edit->crop, edit->preview_w, edit->preview_h,
                                            (x - edit->drag_x) / side, (y - edit->drag_y) / side);
        }
        edit->drag_x = x;
        edit->drag_y = y;
        state->needs_redraw = true;
        return;
    }
}

void app_avatar_drag_end(AppState *state) {
    state->avatar_edit.drag = AVATAR_DRAG_NONE;
}

bool app_avatar_drag_is_active(const AppState *state) {
    return state->avatar_edit.drag != AVATAR_DRAG_NONE;
}
