#include "ui/input_edit.h"

#include <stdio.h>
#include <string.h>

#include "core/unicode.h"

void input_edit_clear(InputEdit *edit) {
    edit->len = 0;
    edit->cursor = 0;
    edit->anchor = 0;
    edit->text[0] = '\0';
}

// Copies `text` into `out` normalizing line endings when `multiline` is true
// (or replacing tabs/newlines with spaces in single-line mode) and dropping
// other control characters, including bidi overrides and isolates.
static size_t input_edit_sanitize(StrSlice text, bool multiline, char *out, size_t out_cap) {
    size_t written = 0;
    size_t pos = 0;
    uint32_t cp = 0;
    size_t step = utf8_decode(text.ptr, text.len, pos, &cp);
    while (step > 0) {
        if (cp == '\r') {
            if (multiline) {
                // Collapse CRLF into a single newline in multi-line mode.
                if (pos + step < text.len && text.ptr[pos + step] == '\n') {
                    pos += step;
                    step = utf8_decode(text.ptr, text.len, pos, &cp);
                }
                if (written < out_cap) {
                    out[written++] = '\n';
                }
            } else if (written < out_cap) {
                out[written++] = ' ';
            }
        } else if (cp == '\n') {
            if (written < out_cap) {
                out[written++] = multiline ? '\n' : ' ';
            }
        } else if (cp == '\t') {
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
    size_t take = input_edit_sanitize(str_make(text.ptr, source_len), edit->multiline, clean, sizeof(clean));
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

bool input_edit_insert_newline(InputEdit *edit) {
    if (!edit->multiline) {
        return false;
    }
    return input_edit_insert(edit, str_make("\n", 1u));
}

bool input_edit_backspace(InputEdit *edit) {
    if (input_edit_delete_selection(edit)) {
        return true;
    }
    if (edit->cursor == 0) {
        return false;
    }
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

// ===========================================================================
// Line boundary helpers (multi-line navigation)
// ===========================================================================

static size_t edit_line_start(const InputEdit *edit, size_t offset) {
    size_t i = offset;
    while (i > 0 && edit->text[i - 1] != '\n') {
        i--;
    }
    return i;
}

static size_t edit_line_end(const InputEdit *edit, size_t offset) {
    size_t i = offset;
    while (i < edit->len && edit->text[i] != '\n') {
        i++;
    }
    return i;
}

static size_t edit_grapheme_col(const InputEdit *edit, size_t line_start, size_t offset) {
    size_t col = 0;
    size_t pos = line_start;
    while (pos < offset && pos < edit->len) {
        size_t next = unicode_next_grapheme(edit->text, edit->len, pos);
        if (next <= pos) {
            break;
        }
        pos = next;
        col++;
    }
    return col;
}

static size_t edit_advance_graphemes(const InputEdit *edit, size_t line_start, size_t line_end,
                                     size_t target_col) {
    size_t pos = line_start;
    size_t col = 0;
    while (col < target_col && pos < line_end) {
        size_t next = unicode_next_grapheme(edit->text, edit->len, pos);
        if (next <= pos || next > line_end) {
            break;
        }
        pos = next;
        col++;
    }
    return pos;
}

static bool edit_vertical_target(const InputEdit *edit, size_t from, int delta, size_t *out_target) {
    size_t cur_start = edit_line_start(edit, from);
    size_t cur_end = edit_line_end(edit, from);
    size_t col = edit_grapheme_col(edit, cur_start, from);
    if (delta < 0) {
        if (cur_start == 0) {
            return false;
        }
        size_t prev_end = cur_start - 1u;  // The '\n' separating previous line.
        size_t prev_start = edit_line_start(edit, prev_end);
        *out_target = edit_advance_graphemes(edit, prev_start, prev_end, col);
        return true;
    }
    if (cur_end >= edit->len) {
        return false;
    }
    size_t next_start = cur_end + 1u;
    size_t next_end = edit_line_end(edit, next_start);
    *out_target = edit_advance_graphemes(edit, next_start, next_end, col);
    return true;
}

// ===========================================================================
// Cursor movement & selection
// ===========================================================================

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

bool input_edit_move_up(InputEdit *edit) {
    if (!edit->multiline) {
        return false;
    }
    size_t start = 0;
    size_t end = 0;
    size_t from = input_edit_selection(edit, &start, &end) ? start : edit->cursor;
    size_t target = 0;
    if (!edit_vertical_target(edit, from, -1, &target)) {
        if (start != end) {
            return input_edit_select_range(edit, start, start);
        }
        return false;
    }
    return input_edit_select_range(edit, target, target);
}

bool input_edit_move_down(InputEdit *edit) {
    if (!edit->multiline) {
        return false;
    }
    size_t start = 0;
    size_t end = 0;
    size_t from = input_edit_selection(edit, &start, &end) ? end : edit->cursor;
    size_t target = 0;
    if (!edit_vertical_target(edit, from, 1, &target)) {
        if (start != end) {
            return input_edit_select_range(edit, end, end);
        }
        return false;
    }
    return input_edit_select_range(edit, target, target);
}

bool input_edit_select_left(InputEdit *edit) {
    return input_edit_select_range(edit, edit->anchor,
                                   unicode_prev_grapheme(edit->text, edit->len, edit->cursor));
}

bool input_edit_select_right(InputEdit *edit) {
    return input_edit_select_range(edit, edit->anchor,
                                   unicode_next_grapheme(edit->text, edit->len, edit->cursor));
}

bool input_edit_select_up(InputEdit *edit) {
    if (!edit->multiline) {
        return false;
    }
    size_t target = 0;
    if (!edit_vertical_target(edit, edit->cursor, -1, &target)) {
        return input_edit_select_range(edit, edit->anchor, 0);
    }
    return input_edit_select_range(edit, edit->anchor, target);
}

bool input_edit_select_down(InputEdit *edit) {
    if (!edit->multiline) {
        return false;
    }
    size_t target = 0;
    if (!edit_vertical_target(edit, edit->cursor, 1, &target)) {
        return input_edit_select_range(edit, edit->anchor, edit->len);
    }
    return input_edit_select_range(edit, edit->anchor, target);
}

bool input_edit_select_home(InputEdit *edit) {
    size_t target = edit->multiline ? edit_line_start(edit, edit->cursor) : 0u;
    return input_edit_select_range(edit, edit->anchor, target);
}

bool input_edit_select_end(InputEdit *edit) {
    size_t target = edit->multiline ? edit_line_end(edit, edit->cursor) : edit->len;
    return input_edit_select_range(edit, edit->anchor, target);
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
    size_t target = edit->multiline ? edit_line_start(edit, edit->cursor) : 0u;
    return input_edit_select_range(edit, target, target);
}

bool input_edit_move_end(InputEdit *edit) {
    size_t target = edit->multiline ? edit_line_end(edit, edit->cursor) : edit->len;
    return input_edit_select_range(edit, target, target);
}

// ===========================================================================
// Formatting helpers (Part 12)
// ===========================================================================

static bool edit_wrap_selection(InputEdit *edit, const char *prefix, const char *suffix) {
    size_t plen = strlen(prefix);
    size_t slen = strlen(suffix);
    if (edit->len + plen + slen > INPUT_EDIT_MAX_BYTES) {
        return false;
    }
    size_t start = edit->cursor;
    size_t end = edit->cursor;
    bool has_sel = input_edit_selection(edit, &start, &end);

    // Insert suffix first so `start` remains valid.
    memmove(&edit->text[end + slen], &edit->text[end], edit->len - end);
    memcpy(&edit->text[end], suffix, slen);
    edit->len += slen;

    memmove(&edit->text[start + plen], &edit->text[start], edit->len - start);
    memcpy(&edit->text[start], prefix, plen);
    edit->len += plen;
    edit->text[edit->len] = '\0';

    if (has_sel) {
        // Keep the inner text selected.
        edit->anchor = start + plen;
        edit->cursor = end + plen;
    } else {
        // Place caret between prefix and suffix.
        edit->anchor = start + plen;
        edit->cursor = start + plen;
    }
    return true;
}

static bool edit_prefix_lines(InputEdit *edit, const char *fixed_prefix, bool numbered) {
    size_t sel_start = edit->cursor;
    size_t sel_end = edit->cursor;
    input_edit_selection(edit, &sel_start, &sel_end);

    size_t line_start = edit_line_start(edit, sel_start);
    size_t range_end = sel_end;
    size_t pos = line_start;
    unsigned item_num = 1u;
    bool changed = false;

    for (;;) {
        char pbuf[16];
        const char *pfx = fixed_prefix;
        size_t plen = 0;
        if (numbered) {
            int n = snprintf(pbuf, sizeof(pbuf), "%u. ", item_num++);
            if (n <= 0 || (size_t)n >= sizeof(pbuf)) {
                break;
            }
            pfx = pbuf;
            plen = (size_t)n;
        } else {
            plen = strlen(pfx);
        }
        if (edit->len + plen > INPUT_EDIT_MAX_BYTES) {
            break;
        }
        memmove(&edit->text[pos + plen], &edit->text[pos], edit->len - pos);
        memcpy(&edit->text[pos], pfx, plen);
        edit->len += plen;
        edit->text[edit->len] = '\0';
        range_end += plen;
        if (pos <= edit->cursor) {
            edit->cursor += plen;
        }
        if (pos <= edit->anchor) {
            edit->anchor += plen;
        }
        changed = true;

        size_t eol = edit_line_end(edit, pos);
        if (eol >= range_end || eol >= edit->len) {
            break;
        }
        pos = eol + 1u;
        if (pos > range_end) {
            break;
        }
    }
    return changed;
}

bool input_edit_apply_format(InputEdit *edit, InputFormatKind kind) {
    if (edit == NULL) {
        return false;
    }
    switch (kind) {
    case INPUT_FMT_BOLD:        return edit_wrap_selection(edit, "**", "**");
    case INPUT_FMT_ITALIC:      return edit_wrap_selection(edit, "*", "*");
    case INPUT_FMT_STRIKE:      return edit_wrap_selection(edit, "~~", "~~");
    case INPUT_FMT_INLINE_CODE: return edit_wrap_selection(edit, "`", "`");
    case INPUT_FMT_CODE_BLOCK:
        if (!edit->multiline) {
            return edit_wrap_selection(edit, "``` ", " ```");
        }
        return edit_wrap_selection(edit, "```\n", "\n```");
    case INPUT_FMT_QUOTE:       return edit_prefix_lines(edit, "> ", false);
    case INPUT_FMT_BULLET_LIST: return edit_prefix_lines(edit, "- ", false);
    case INPUT_FMT_NUMBER_LIST: return edit_prefix_lines(edit, "", true);
    case INPUT_FMT_LINK: {
        size_t start = edit->cursor;
        size_t end = edit->cursor;
        bool has_sel = input_edit_selection(edit, &start, &end);
        if (has_sel && ((end - start >= 7u && memcmp(&edit->text[start], "http://", 7u) == 0) ||
                        (end - start >= 8u && memcmp(&edit->text[start], "https://", 8u) == 0))) {
            return edit_wrap_selection(edit, "[link](", ")");
        }
        if (!has_sel) {
            if (!edit_wrap_selection(edit, "[", "](https://)")) {
                return false;
            }
            return true;
        }
        return edit_wrap_selection(edit, "[", "](https://)");
    }
    case INPUT_FMT_COUNT:
        return false;
    }
    return false;
}

size_t input_edit_line_count(const InputEdit *edit) {
    size_t count = 1u;
    for (size_t i = 0; i < edit->len; i++) {
        if (edit->text[i] == '\n') {
            count++;
        }
    }
    return count;
}

void input_edit_line_col(const InputEdit *edit, size_t *out_line, size_t *out_col) {
    size_t line = 0;
    size_t line_start = 0;
    for (size_t i = 0; i < edit->cursor && i < edit->len; i++) {
        if (edit->text[i] == '\n') {
            line++;
            line_start = i + 1u;
        }
    }
    if (out_line != NULL) {
        *out_line = line;
    }
    if (out_col != NULL) {
        *out_col = edit_grapheme_col(edit, line_start, edit->cursor);
    }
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
    while (start < end && (edit->text[start] == ' ' || edit->text[start] == '\n')) {
        start++;
    }
    while (end > start && (edit->text[end - 1] == ' ' || edit->text[end - 1] == '\n')) {
        end--;
    }
    return str_make(&edit->text[start], end - start);
}
