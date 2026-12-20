#include <stdlib.h>
#include <string.h>

#include "ui/app/input/app_input_internal.h"
#include "ui/render/rich_view.h"

InputEdit *app_focused_input(AppState *state) {
    if (state->modal != MODAL_NONE) {
        return &state->modal_inputs[state->modal_focus % APP_MODAL_MAX_FIELDS];
    }
    if (state->thread.is_open && state->thread.has_focus) {
        return &state->thread.input;
    }
    return &state->input;
}

const InputEdit *app_focused_input_const(const AppState *state) {
    if (state->modal != MODAL_NONE) {
        return &state->modal_inputs[state->modal_focus % APP_MODAL_MAX_FIELDS];
    }
    if (state->thread.is_open && state->thread.has_focus) {
        return &state->thread.input;
    }
    return &state->input;
}

uint32_t app_focus_field(const AppState *state) {
    if (state->modal != MODAL_NONE) {
        return 2u + state->modal_focus % APP_MODAL_MAX_FIELDS;
    }
    if (state->thread.is_open && state->thread.has_focus) {
        return 1u;
    }
    return 0u;
}

void app_text_insert(AppState *state, StrSlice text) {
    if (!input_edit_insert(app_focused_input(state), text)) {
        return;
    }
    state->needs_redraw = true;
    if (state->modal == MODAL_NONE) {
        app_draft_save_active(state);
        app_prod_on_composer_edit(state);
    }
}

void app_paste(AppState *state) {
    if (state->modal == MODAL_NONE && app_media_paste_clipboard(state)) {
        return;
    }
    char *clip = SDL_GetClipboardText();
    if (clip != NULL) {
        InputEdit *input = app_focused_input(state);
        if (input_edit_insert(input, str_from_cstr(clip))) {
            state->needs_redraw = true;
            if (state->modal == MODAL_NONE) {
                app_draft_save_active(state);
            }
        }
        SDL_free(clip);
    }
}

static bool app_copy_feed_selection(AppState *state) {
    char *text = NULL;
    size_t len = 0;
    RichStyle style = rich_view_style(state, true);
    if (state->modal != MODAL_NONE || selection_is_empty(&state->selection) ||
        selection_copy_text(&state->selection, &state->window, &style, &text, &len) != ERR_OK) {
        return false;
    }
    if (!SDL_SetClipboardText(text)) {
        app_notice(state, "Could not copy to the clipboard.");
    }
    free(text);
    text = NULL;
    return true;
}

void app_copy(AppState *state, bool should_cut) {
    if (app_copy_feed_selection(state)) {
        return;
    }
    InputEdit *input = app_focused_input(state);
    size_t start = 0;
    size_t end = 0;
    if (state->modal != MODAL_NONE && app_modal_field_is_secret(state, state->modal_focus)) {
        return;
    }
    if (!input_edit_selection(input, &start, &end)) {
        return;
    }
    char text[INPUT_EDIT_MAX_BYTES + 1];
    memcpy(text, &input->text[start], end - start);
    text[end - start] = '\0';
    if (!SDL_SetClipboardText(text)) {
        app_notice(state, "Could not copy to the clipboard.");
        return;
    }
    if (should_cut) {
        state->needs_redraw |= input_edit_delete_selection(input);
    }
}

void app_select_all(AppState *state) {
    selection_clear(&state->selection);
    input_edit_select_all(app_focused_input(state));
    state->needs_redraw = true;
}

void app_select_begin(AppState *state, uint64_t message_id, uint32_t offset, uint32_t clicks) {
    int64_t row = mw_find(&state->window, message_id);
    if (row < 0) {
        return;
    }
    if (state->is_picker_open) {
        app_emoji_close_picker(state);
    }
    StrSlice body = mw_msg_body(&state->window, &state->window.items[row]);
    size_t start = offset;
    size_t end = offset;
    if (clicks == 2) {
        selection_word_bounds(body, offset, &start, &end);
    } else if (clicks >= 3) {
        start = 0;
        end = body.len;
    }
    selection_begin(&state->selection, message_id, (uint32_t)start, (uint32_t)end);
    InputEdit *input = app_focused_input(state);
    input_edit_select_range(input, input->cursor, input->cursor);
    state->needs_redraw = true;
}

void app_select_drag(AppState *state, uint64_t message_id, uint32_t offset) {
    if (!state->selection.is_dragging) {
        return;
    }
    TextPos focus = {message_id, offset};
    bool has_moved = focus.message_id != state->selection.focus.message_id ||
                     focus.offset != state->selection.focus.offset;
    selection_extend(&state->selection, focus);
    state->needs_redraw |= has_moved;
}

void app_select_release(AppState *state) {
    state->is_input_dragging = false;
    state->selection.is_dragging = false;
    if (selection_is_empty(&state->selection)) {
        selection_clear(&state->selection);
    }
}

void app_input_press(AppState *state, size_t offset, uint32_t clicks, bool is_shift) {
    selection_clear(&state->selection);
    if (state->is_picker_open) {
        app_emoji_close_picker(state);
    }
    InputEdit *input = app_focused_input(state);
    size_t start = offset;
    size_t end = offset;
    if (clicks == 2) {
        selection_word_bounds(input_edit_text(input), offset, &start, &end);
    } else if (clicks >= 3) {
        start = 0;
        end = input->len;
    } else if (is_shift) {
        start = input->anchor;
    }
    input_edit_select_range(input, start, end);
    state->is_input_dragging = true;
    state->needs_redraw = true;
}

void app_input_drag(AppState *state, size_t offset) {
    if (!state->is_input_dragging) {
        return;
    }
    InputEdit *input = app_focused_input(state);
    state->needs_redraw |= input_edit_select_range(input, input->anchor, offset);
}
