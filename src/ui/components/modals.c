#include "ui/components/modals.h"

#include "ui/clay_util.h"
#include "ui/components/input_bar.h"
#include "ui/theme.h"
#include "ui/view.h"

typedef struct {
    StrSlice title;
    StrSlice description;
    StrSlice placeholder;
    StrSlice submit_label;
} ModalText;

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

// Progress of an emote being added (empty when there is none).
static StrSlice modals_status(const AppState *state, Arena *frame) {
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

static void modals_panel(const AppState *state, const ModalText *text, Arena *frame) {
    CLAY({
        .id = CLAY_ID(MODAL_PANEL_ID),
        .layout = {
            .sizing = {.width = CLAY_SIZING_FIXED(THEME_MODAL_WIDTH)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = CLAY_PADDING_ALL(THEME_PAD_L),
            .childGap = THEME_PAD_M,
        },
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        CLAY_TEXT(clay_str(text->title), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT,
        }));
        modals_small(text->description, THEME_TEXT_DIM);
        input_bar_field(state, &state->modal_input, text->placeholder, true, INPUT_FIELD_MODAL, frame);
        StrSlice status = modals_status(state, frame);
        if (status.len > 0) {
            modals_small(status, THEME_TEXT_DIM);
        } else if (state->modal_error[0] != '\0') {
            modals_small(str_from_cstr(state->modal_error), THEME_STATUS_ERROR);
        }
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = THEME_PAD_S}}) {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
            modals_button(MODAL_CANCEL_ID, str_from_cstr("Cancel"), false);
            modals_button(MODAL_SUBMIT_ID, text->submit_label, status.len == 0);
        }
    }
}

void modals_layout(const AppState *state, Arena *frame) {
    if (state->modal == MODAL_NONE) {
        return;
    }
    ModalText text = modals_text(state, frame);
    // Floating GROW elements take their parent's size: the whole window.
    CLAY({
        .id = CLAY_ID(MODAL_BACKDROP_ID),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = THEME_BACKDROP,
        .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .zIndex = 10},
    }) {
        modals_panel(state, &text, frame);
    }
}
