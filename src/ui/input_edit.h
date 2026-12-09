#ifndef CLACK_UI_INPUT_EDIT_H
#define CLACK_UI_INPUT_EDIT_H

#include <stdbool.h>
#include <stddef.h>

#include "core/str.h"

// UTF-8 edit buffer (single-line or multi-line) with a cursor and selection.
// Pure logic (no SDL) so it can be unit tested. Invariants:
//   * text[0..len) is always valid UTF-8 and text[len] == '\0'.
//   * cursor and anchor are always code point boundaries in [0, len].
//   * The selection is the text between anchor and cursor (anchor is where
//     it started, cursor where it ends; either may come first). When they
//     are equal nothing is selected. Typing replaces the selection; plain
//     cursor moves collapse it.

#define INPUT_EDIT_MAX_BYTES 8192u  // Matches PROTO_MAX_TEXT_BYTES.

typedef enum {
    INPUT_FMT_BOLD = 0,
    INPUT_FMT_ITALIC = 1,
    INPUT_FMT_STRIKE = 2,
    INPUT_FMT_INLINE_CODE = 3,
    INPUT_FMT_CODE_BLOCK = 4,
    INPUT_FMT_QUOTE = 5,
    INPUT_FMT_BULLET_LIST = 6,
    INPUT_FMT_NUMBER_LIST = 7,
    INPUT_FMT_LINK = 8,
    INPUT_FMT_COUNT = 9,
} InputFormatKind;

typedef struct {
    char text[INPUT_EDIT_MAX_BYTES + 1];
    size_t len;
    size_t cursor;
    size_t anchor;
    bool multiline;  // When true, preserves '\n' and enables multi-line navigation.
} InputEdit;

void input_edit_clear(InputEdit *edit);

// Inserts at the cursor. Invalid UTF-8 is rejected; in single-line mode
// newlines/tabs become spaces, while in multi-line mode '\r\n'/'\r' normalize
// to '\n' and '\n' is preserved. Other control characters and bidi overrides
// are dropped. Input that does not fit is truncated on a code point boundary.
// Returns true if anything changed.
bool input_edit_insert(InputEdit *edit, StrSlice text);
bool input_edit_insert_newline(InputEdit *edit);

bool input_edit_backspace(InputEdit *edit);
bool input_edit_delete(InputEdit *edit);
bool input_edit_move_left(InputEdit *edit);
bool input_edit_move_right(InputEdit *edit);
bool input_edit_move_up(InputEdit *edit);
bool input_edit_move_down(InputEdit *edit);
bool input_edit_move_home(InputEdit *edit);
bool input_edit_move_end(InputEdit *edit);
// Shift+arrow / Shift+Home / Shift+End: move the cursor, keep the anchor.
bool input_edit_select_left(InputEdit *edit);
bool input_edit_select_right(InputEdit *edit);
bool input_edit_select_up(InputEdit *edit);
bool input_edit_select_down(InputEdit *edit);
bool input_edit_select_home(InputEdit *edit);
bool input_edit_select_end(InputEdit *edit);
bool input_edit_select_all(InputEdit *edit);
// Sets anchor and cursor (each clamped to a code point boundary); equal
// values just place the cursor. Returns true if anything changed.
bool input_edit_select_range(InputEdit *edit, size_t anchor, size_t cursor);
// The selected bytes [start, end); false when nothing is selected.
bool input_edit_selection(const InputEdit *edit, size_t *out_start, size_t *out_end);
bool input_edit_delete_selection(InputEdit *edit);

// Removes text[start, end) (both clamped to code point boundaries of the
// current text) and puts the cursor at start, with nothing selected.
bool input_edit_delete_range(InputEdit *edit, size_t start, size_t end);

// Applies Markdown formatting around the selection (or inserts delimiters at
// the cursor, or prefixes selected/current lines for quote/list formats).
bool input_edit_apply_format(InputEdit *edit, InputFormatKind kind);

size_t input_edit_line_count(const InputEdit *edit);
void input_edit_line_col(const InputEdit *edit, size_t *out_line, size_t *out_col);

StrSlice input_edit_text(const InputEdit *edit);
StrSlice input_edit_before_cursor(const InputEdit *edit);
StrSlice input_edit_after_cursor(const InputEdit *edit);
// The text with surrounding whitespace (spaces/newlines) removed.
StrSlice input_edit_trimmed(const InputEdit *edit);

#endif
