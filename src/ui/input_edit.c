#include "ui/input_edit.h"

#include <string.h>

void input_edit_clear(InputEdit *edit) {
    edit->len = 0;
    edit->cursor = 0;
    edit->text[0] = '\0';
}

// Copies `text` into `out` replacing tabs/newlines with spaces and dropping
// other ASCII control characters. Multi-byte UTF-8 passes through untouched.
static size_t input_edit_sanitize(StrSlice text, char *out, size_t out_cap) {
    size_t written = 0;
    for (size_t i = 0; i < text.len && written < out_cap; i++) {
        unsigned char c = (unsigned char)text.ptr[i];
        if (c == '\n' || c == '\r' || c == '\t') {
            out[written++] = ' ';
        } else if (c >= 0x20u && c != 0x7Fu) {
            out[written++] = (char)c;
        }
    }
    return written;
}

bool input_edit_insert(InputEdit *edit, StrSlice text) {
    if (text.len == 0 || !utf8_is_valid(text.ptr, text.len)) {
        return false;
    }
    char clean[INPUT_EDIT_MAX_BYTES];
    size_t room = INPUT_EDIT_MAX_BYTES - edit->len;
    // Truncate the (valid) source on a code point boundary first. Sanitizing
    // only drops or replaces single ASCII bytes, so the result stays valid
    // UTF-8 and can only shrink: it always fits in `room`.
    size_t source_len = utf8_floor_boundary(text.ptr, text.len, room);
    size_t take = input_edit_sanitize(str_make(text.ptr, source_len), clean, sizeof(clean));
    if (take == 0) {
        return false;
    }
    memmove(&edit->text[edit->cursor + take], &edit->text[edit->cursor], edit->len - edit->cursor);
    memcpy(&edit->text[edit->cursor], clean, take);
    edit->len += take;
    edit->cursor += take;
    edit->text[edit->len] = '\0';
    return true;
}

bool input_edit_backspace(InputEdit *edit) {
    if (edit->cursor == 0) {
        return false;
    }
    size_t start = utf8_prev_boundary(edit->text, edit->len, edit->cursor);
    size_t removed = edit->cursor - start;
    memmove(&edit->text[start], &edit->text[edit->cursor], edit->len - edit->cursor);
    edit->len -= removed;
    edit->cursor = start;
    edit->text[edit->len] = '\0';
    return true;
}

bool input_edit_delete(InputEdit *edit) {
    if (edit->cursor >= edit->len) {
        return false;
    }
    size_t end = utf8_next_boundary(edit->text, edit->len, edit->cursor);
    size_t removed = end - edit->cursor;
    memmove(&edit->text[edit->cursor], &edit->text[end], edit->len - end);
    edit->len -= removed;
    edit->text[edit->len] = '\0';
    return true;
}

bool input_edit_move_left(InputEdit *edit) {
    size_t before = edit->cursor;
    edit->cursor = utf8_prev_boundary(edit->text, edit->len, edit->cursor);
    return edit->cursor != before;
}

bool input_edit_move_right(InputEdit *edit) {
    size_t before = edit->cursor;
    edit->cursor = utf8_next_boundary(edit->text, edit->len, edit->cursor);
    return edit->cursor != before;
}

bool input_edit_move_home(InputEdit *edit) {
    bool changed = edit->cursor != 0;
    edit->cursor = 0;
    return changed;
}

bool input_edit_move_end(InputEdit *edit) {
    bool changed = edit->cursor != edit->len;
    edit->cursor = edit->len;
    return changed;
}

StrSlice input_edit_text(const InputEdit *edit) {
    return str_make(edit->text, edit->len);
}

StrSlice input_edit_before_cursor(const InputEdit *edit) {
    return str_make(edit->text, edit->cursor);
}

StrSlice input_edit_after_cursor(const InputEdit *edit) {
    return str_make(&edit->text[edit->cursor], edit->len - edit->cursor);
}

StrSlice input_edit_trimmed(const InputEdit *edit) {
    size_t start = 0;
    size_t end = edit->len;
    while (start < end && edit->text[start] == ' ') {
        start++;
    }
    while (end > start && edit->text[end - 1] == ' ') {
        end--;
    }
    return str_make(&edit->text[start], end - start);
}
