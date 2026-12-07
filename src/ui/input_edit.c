#include "ui/input_edit.h"

#include <string.h>

#include "core/unicode.h"

void input_edit_clear(InputEdit *edit) {
    edit->len = 0;
    edit->cursor = 0;
    edit->anchor = 0;
    edit->text[0] = '\0';
}

// Copies `text` into `out` replacing tabs/newlines with spaces and dropping
// other control characters, including bidi overrides and isolates (they
// would make the text display in a different order than typed).
static size_t input_edit_sanitize(StrSlice text, char *out, size_t out_cap) {
    size_t written = 0;
    size_t pos = 0;
    uint32_t cp = 0;
    size_t step = utf8_decode(text.ptr, text.len, pos, &cp);
    while (step > 0) {
        if (cp == '\n' || cp == '\r' || cp == '\t') {
            if (written < out_cap) {
                out[written++] = ' ';
            }
        } else if (cp >= 0x20u && cp != 0x7Fu && !unicode_is_bidi_control(cp) && written + step <= out_cap) {
            memcpy(&out[written], &text.ptr[pos], step);
            written += step;
        }
        pos += step;
        step = utf8_decode(text.ptr, text.len, pos, &cp);
    }
    return written;
}

bool input_edit_insert(InputEdit *edit, StrSlice text) {
    if (text.len == 0 || !utf8_is_valid(text.ptr, text.len)) {
        return false;  // Rejected input leaves the selection alone.
    }
    bool has_removed = input_edit_delete_selection(edit);
    char clean[INPUT_EDIT_MAX_BYTES];
    size_t room = INPUT_EDIT_MAX_BYTES - edit->len;
    // Truncate the (valid) source on a code point boundary first. Sanitizing
    // only drops or replaces single ASCII bytes, so the result stays valid
    // UTF-8 and can only shrink: it always fits in `room`.
    size_t source_len = utf8_floor_boundary(text.ptr, text.len, room);
    size_t take = input_edit_sanitize(str_make(text.ptr, source_len), clean, sizeof(clean));
    if (take == 0) {
        return has_removed;
    }
    memmove(&edit->text[edit->cursor + take], &edit->text[edit->cursor], edit->len - edit->cursor);
    memcpy(&edit->text[edit->cursor], clean, take);
    edit->len += take;
    edit->cursor += take;
    edit->anchor = edit->cursor;
    edit->text[edit->len] = '\0';
    return true;
}

bool input_edit_backspace(InputEdit *edit) {
    if (input_edit_delete_selection(edit)) {
        return true;
    }
    if (edit->cursor == 0) {
        return false;
    }
    // A whole grapheme: one press removes a family emoji or a flag, never
    // half of one.
    size_t start = unicode_prev_grapheme(edit->text, edit->len, edit->cursor);
    size_t removed = edit->cursor - start;
    memmove(&edit->text[start], &edit->text[edit->cursor], edit->len - edit->cursor);
    edit->len -= removed;
    edit->cursor = start;
    edit->anchor = start;
    edit->text[edit->len] = '\0';
    return true;
}

bool input_edit_delete(InputEdit *edit) {
    if (input_edit_delete_selection(edit)) {
        return true;
    }
    if (edit->cursor >= edit->len) {
        return false;
    }
    size_t end = unicode_next_grapheme(edit->text, edit->len, edit->cursor);
    size_t removed = end - edit->cursor;
    memmove(&edit->text[edit->cursor], &edit->text[end], edit->len - end);
    edit->len -= removed;
    edit->text[edit->len] = '\0';
    return true;
}

// Plain arrows on a selection collapse it to the side they point to.
bool input_edit_move_left(InputEdit *edit) {
    size_t start = 0;
    size_t end = 0;
    if (input_edit_selection(edit, &start, &end)) {
        return input_edit_select_range(edit, start, start);
    }
    size_t prev = unicode_prev_grapheme(edit->text, edit->len, edit->cursor);
    return input_edit_select_range(edit, prev, prev);
}

bool input_edit_move_right(InputEdit *edit) {
    size_t start = 0;
    size_t end = 0;
    if (input_edit_selection(edit, &start, &end)) {
        return input_edit_select_range(edit, end, end);
    }
    size_t next = unicode_next_grapheme(edit->text, edit->len, edit->cursor);
    return input_edit_select_range(edit, next, next);
}

bool input_edit_select_left(InputEdit *edit) {
    return input_edit_select_range(edit, edit->anchor,
                                   unicode_prev_grapheme(edit->text, edit->len, edit->cursor));
}

bool input_edit_select_right(InputEdit *edit) {
    return input_edit_select_range(edit, edit->anchor,
                                   unicode_next_grapheme(edit->text, edit->len, edit->cursor));
}

bool input_edit_select_home(InputEdit *edit) {
    return input_edit_select_range(edit, edit->anchor, 0);
}

bool input_edit_select_end(InputEdit *edit) {
    return input_edit_select_range(edit, edit->anchor, edit->len);
}

bool input_edit_select_all(InputEdit *edit) {
    return input_edit_select_range(edit, 0, edit->len);
}

bool input_edit_select_range(InputEdit *edit, size_t anchor, size_t cursor) {
    anchor = utf8_floor_boundary(edit->text, edit->len, (anchor < edit->len) ? anchor : edit->len);
    cursor = utf8_floor_boundary(edit->text, edit->len, (cursor < edit->len) ? cursor : edit->len);
    bool changed = anchor != edit->anchor || cursor != edit->cursor;
    edit->anchor = anchor;
    edit->cursor = cursor;
    return changed;
}

bool input_edit_selection(const InputEdit *edit, size_t *out_start, size_t *out_end) {
    if (edit->anchor == edit->cursor) {
        return false;
    }
    *out_start = (edit->anchor < edit->cursor) ? edit->anchor : edit->cursor;
    *out_end = (edit->anchor < edit->cursor) ? edit->cursor : edit->anchor;
    return true;
}

bool input_edit_delete_selection(InputEdit *edit) {
    size_t start = 0;
    size_t end = 0;
    return input_edit_selection(edit, &start, &end) && input_edit_delete_range(edit, start, end);
}

bool input_edit_delete_range(InputEdit *edit, size_t start, size_t end) {
    end = utf8_floor_boundary(edit->text, edit->len, (end < edit->len) ? end : edit->len);
    start = utf8_floor_boundary(edit->text, edit->len, (start < end) ? start : end);
    if (start == end) {
        return false;
    }
    memmove(&edit->text[start], &edit->text[end], edit->len - end);
    edit->len -= end - start;
    edit->cursor = start;
    edit->anchor = start;
    edit->text[edit->len] = '\0';
    return true;
}

bool input_edit_move_home(InputEdit *edit) {
    return input_edit_select_range(edit, 0, 0);
}

bool input_edit_move_end(InputEdit *edit) {
    return input_edit_select_range(edit, edit->len, edit->len);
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
