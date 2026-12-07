#include "ui/components/modals.h"

#include "ui/clay_util.h"
#include "ui/components/avatar.h"
#include "ui/components/icon.h"
#include "ui/components/input_bar.h"
#include "ui/theme.h"
#include "ui/view.h"

typedef struct {
    StrSlice title;
    StrSlice description;
    StrSlice placeholder;  // Single-field dialogs.
    StrSlice submit_label;
} ModalText;

typedef struct {
    const char *label;
    const char *placeholder;
} ModalField;

static const ModalField MODAL_PROFILE_FIELDS[] = {
    {"Display name", "shown instead of your @name (optional)"},
    {"Status", "what you are up to (optional)"},
    {"Bio", "a few words about you (optional)"},
};

static ModalText modals_text(const AppState *state, Arena *frame) {
    ModalText text = {0};
    switch (state->modal) {
    case MODAL_CREATE_CHANNEL:
        text.title = str_from_cstr("Create a channel");
        text.description = str_from_cstr("Lowercase letters, digits, '-' and '_'. You join it "
                                         "automatically and can invite others.");
        text.placeholder = str_from_cstr("e.g. project-ideas");
        text.submit_label = str_from_cstr("Create");
        break;
    case MODAL_INVITE: {
        const DirChannel *channel = app_active_channel(state);
        const char *name = (channel != NULL) ? channel->name : "";
        text.title = ui_frame_format(frame, "Invite to #%s", name);
        text.description = str_from_cstr("Enter the user name of someone registered on this "
                                         "server.");
        text.placeholder = str_from_cstr("user name");
        text.submit_label = str_from_cstr("Invite");
        break;
    }
    case MODAL_NEW_DM:
        text.title = str_from_cstr("New message");
        text.description = str_from_cstr("Start a private conversation. Only the two of you can read it. "
                                         "Your own name opens a space for notes.");
        text.placeholder = str_from_cstr("user name, e.g. alice");
        text.submit_label = str_from_cstr("Open");
        break;
    case MODAL_ADD_EMOTE:
        text.title = str_from_cstr("Add a custom emote");
        text.description = ui_frame_format(
            frame, "Name it (lowercase letters, digits, '_', '+', '-'), then pick a PNG, JPEG, GIF or WebP "
                   "of up to %u MB, still or animated. It is resized to fit %ux%u. Use it as :name: in "
                   "messages.",
            EMOTE_MAX_SOURCE_BYTES / (1024u * 1024u), EMOTE_MAX_SIDE, EMOTE_MAX_SIDE);
        text.placeholder = str_from_cstr("e.g. party_parrot");
        text.submit_label = str_from_cstr("Choose image...");
        break;
    case MODAL_SIGN_IN:  // The welcome screen (welcome.c), never a dialog.
        break;
    case MODAL_PROFILE:
        text.title = str_from_cstr("Profile");
        text.description = ui_frame_format(frame, "Everyone on this server sees these next to @%s.",
                                           state->config.user_name);
        text.submit_label = str_from_cstr("Save");
        break;
    case MODAL_CALL_DEVICES:
        text.title = str_from_cstr("Call Devices & Privacy");
        text.description = str_from_cstr("Choose microphone, speaker, and camera, or enable "
                                         "Relay-Only mode to hide your IP address from peers.");
        text.submit_label = str_from_cstr("Done");
        break;
    case MODAL_NONE:
        break;
    }
    return text;
}

static void modals_button(const char *id, StrSlice label, bool is_primary) {
    Clay_Color idle = is_primary ? THEME_BUTTON : THEME_BUTTON_QUIET;
    Clay_Color hover = is_primary ? THEME_BUTTON_HOVER : THEME_ROW_HOVER;
    CLAY({
        .id = Clay_GetElementId(clay_str(str_from_cstr(id))),
        .layout = {.padding = {THEME_PAD_L, THEME_PAD_L, 7, 7}},
        .backgroundColor = Clay_Hovered() ? hover : idle,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT,
        }));
    }
}

static void modals_small(StrSlice text, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_WORDS,
    }));
}

// Progress shown instead of an error (empty when there is none).
static StrSlice modals_status(const AppState *state, Arena *frame) {
    if (state->modal == MODAL_PROFILE) {
        switch (state->avatar_edit.stage) {
        case AVATAR_EDIT_CHOOSING:  return str_from_cstr("Choose a photo...");
        case AVATAR_EDIT_PREPARING: return str_from_cstr("Cropping the photo...");
        case AVATAR_EDIT_KEEP:
        case AVATAR_EDIT_NEW:
        case AVATAR_EDIT_REMOVE:    break;
        }
        return (StrSlice){0};
    }
    if (state->modal != MODAL_ADD_EMOTE) {
        return (StrSlice){0};
    }
    switch (state->add_emote_stage) {
    case ADD_EMOTE_CHOOSING:  return str_from_cstr("Choose an image file...");
    case ADD_EMOTE_CHECKING:  return str_from_cstr("Resizing the image...");
    case ADD_EMOTE_UPLOADING: return ui_frame_format(frame, "Uploading :%s:...", state->add_emote_name);
    case ADD_EMOTE_NAMING:    break;
    }
    return (StrSlice){0};
}

static const ModalField *modals_fields(const AppState *state) {
    switch (state->modal) {
    case MODAL_PROFILE: return MODAL_PROFILE_FIELDS;
    case MODAL_SIGN_IN:
    case MODAL_CREATE_CHANNEL:
    case MODAL_INVITE:
    case MODAL_NEW_DM:
    case MODAL_ADD_EMOTE:
    case MODAL_CALL_DEVICES:
    case MODAL_NONE:    return NULL;
    }
    return NULL;
}

static void modals_text_fields(const AppState *state, const ModalText *text, Arena *frame) {
    const ModalField *fields = modals_fields(state);
    uint32_t count = app_modal_field_count(state);
    for (uint32_t i = 0; i < count && i < APP_MODAL_MAX_FIELDS; i++) {
        StrSlice placeholder = text->placeholder;
        if (fields != NULL) {
            modals_small(str_from_cstr(fields[i].label), THEME_TEXT_DIM);
            placeholder = str_from_cstr(fields[i].placeholder);
        }
        InputFieldIndex index = (InputFieldIndex)(INPUT_FIELD_MODAL + i);
        input_bar_field(state, &state->modal_inputs[i], placeholder, i == state->modal_focus, index,
                        app_modal_field_is_secret(state, i), frame);
    }
}

// Our avatar as it will be after "Save": the cropped preview, none, or the current one.
static void modals_avatar_preview(const AppState *state, Arena *frame) {
    const float size = 96.0f;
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

static void modals_avatar_row(const AppState *state, Arena *frame) {
    CLAY({.layout = {.childGap = THEME_PAD_M, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        modals_avatar_preview(state, frame);
        CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = THEME_PAD_S}}) {
            modals_button(MODAL_AVATAR_PICK_ID, str_from_cstr("Upload photo..."), false);
            modals_button(MODAL_AVATAR_REMOVE_ID, str_from_cstr("Remove photo"), false);
            modals_small(str_from_cstr("Cropped to a square from the center."), THEME_TEXT_DIM);
        }
    }
}

static void modals_device_section(const char *heading, const char *id_prefix,
                                  const CallDeviceInfo *items, uint32_t count,
                                  uint32_t selected_id) {
    modals_small(str_from_cstr(heading), THEME_TEXT_DIM);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 4}}) {
        uint32_t shown = (count > 5u) ? 5u : count;
        for (uint32_t i = 0; i < shown; i++) {
            bool is_sel = items[i].id == selected_id;
            Clay_Color bg = is_sel ? THEME_ROW_ACTIVE : THEME_INPUT_BG;
            CLAY({
                .id = Clay_GetElementIdWithIndex(clay_str(str_from_cstr(id_prefix)), i),
                .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                           .padding = {THEME_PAD_M, THEME_PAD_M, 6, 6}},
                .backgroundColor = Clay_Hovered() && !is_sel ? THEME_ROW_HOVER : bg,
                .cornerRadius = CLAY_CORNER_RADIUS(6),
            }) {
                CLAY_TEXT(clay_str(str_from_cstr(items[i].name)), CLAY_TEXT_CONFIG({
                    .fontId = is_sel ? FONT_ID_BOLD : FONT_ID_SMALL,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = THEME_TEXT,
                    .wrapMode = CLAY_TEXT_WRAP_NONE,
                }));
            }
        }
    }
}

static void modals_call_devices(const AppState *state) {
    uint32_t sel_mic = 0, sel_spk = 0, sel_cam = 0;
    call_engine_selected_devices(state->call.engine, &sel_mic, &sel_spk, &sel_cam);
    modals_device_section("Microphone", MODAL_CALL_MIC_ID, state->call.devices.mics,
                          state->call.devices.mic_count, sel_mic);
    modals_device_section("Speaker", MODAL_CALL_SPEAKER_ID, state->call.devices.speakers,
                          state->call.devices.speaker_count, sel_spk);
    modals_device_section("Camera", MODAL_CALL_CAMERA_ID, state->call.devices.cameras,
                          state->call.devices.camera_count, sel_cam);
    Clay_Color relay_bg = state->call.relay_only_pref ? THEME_ROW_ACTIVE : THEME_BUTTON_QUIET;
    CLAY({
        .id = CLAY_ID(MODAL_CALL_RELAY_ID),
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                   .padding = {THEME_PAD_M, THEME_PAD_M, 8, 8}},
        .backgroundColor = Clay_Hovered() ? THEME_ROW_HOVER : relay_bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        const char *label = state->call.relay_only_pref
                                ? "[ON] Relay-Only Privacy Mode (IP hidden from peers)"
                                : "[OFF] Relay-Only Privacy Mode (click to hide your IP)";
        CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT,
        }));
    }
}

static void modals_buttons(const AppState *state, const ModalText *text, bool is_busy) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = THEME_PAD_S}}) {
        if (state->modal == MODAL_PROFILE) {
            modals_button(MODAL_SIGN_OUT_ID, str_from_cstr("Sign out"), false);
        }
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
        if (state->modal == MODAL_CALL_DEVICES) {
            modals_button(MODAL_CANCEL_ID, str_from_cstr("Close"), true);
        } else {
            modals_button(MODAL_CANCEL_ID, str_from_cstr("Cancel"), false);
            modals_button(MODAL_SUBMIT_ID, text->submit_label, !is_busy);
        }
    }
}

// The title, and an X that closes the dialog.
static void modals_header(StrSlice title, Arena *frame) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = THEME_PAD_S,
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
            CLAY_TEXT(clay_str(title), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_BOLD,
                .fontSize = FONT_SIZE_BODY,
                .textColor = THEME_TEXT,
                .wrapMode = CLAY_TEXT_WRAP_WORDS,
            }));
        }
        icon_button(CLAY_ID(MODAL_CLOSE_ID), UI_ICON_CLOSE, 26.0f, false, frame);
    }
}

static void modals_panel(const AppState *state, const ModalText *text, Arena *frame) {
    CLAY({
        .id = CLAY_ID(MODAL_PANEL_ID),
        .layout = {
            .sizing = {.width = CLAY_SIZING_FIXED(THEME_MODAL_WIDTH)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_L, THEME_PAD_M, THEME_PAD_M, THEME_PAD_L},
            .childGap = THEME_PAD_M,
        },
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        modals_header(text->title, frame);
        modals_small(text->description, THEME_TEXT_DIM);
        if (state->modal == MODAL_PROFILE) {
            modals_avatar_row(state, frame);
        } else if (state->modal == MODAL_CALL_DEVICES) {
            modals_call_devices(state);
        }
        modals_text_fields(state, text, frame);
        StrSlice status = modals_status(state, frame);
        if (status.len > 0) {
            modals_small(status, THEME_TEXT_DIM);
        } else if (state->modal_error[0] != '\0') {
            modals_small(str_from_cstr(state->modal_error), THEME_STATUS_ERROR);
        }
        modals_buttons(state, text, status.len > 0);
    }
}

void modals_layout(const AppState *state, Arena *frame) {
    if (state->modal == MODAL_NONE || state->modal == MODAL_SIGN_IN) {
        return;  // The welcome screen is welcome.c's.
    }
    ModalText text = modals_text(state, frame);
    // Floating GROW elements take their parent's size: the whole window.
    CLAY({
        .id = CLAY_ID(MODAL_BACKDROP_ID),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
            .childGap = THEME_PAD_L,
        },
        .backgroundColor = THEME_BACKDROP,
        .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .zIndex = 10},
    }) {
        modals_panel(state, &text, frame);
    }
}
