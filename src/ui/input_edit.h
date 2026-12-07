#ifndef CLACK_UI_INPUT_EDIT_H
#define CLACK_UI_INPUT_EDIT_H

#include <stdbool.h>
#include <stddef.h>

#include "core/str.h"

// Single-line UTF-8 edit buffer with a cursor. Pure logic (no SDL) so it can
// be unit tested. Invariants:
//   * text[0..len) is always valid UTF-8 and text[len] == '\0'.
//   * cursor is always a code point boundary in [0, len].

#define INPUT_EDIT_MAX_BYTES 8192u  // Matches PROTO_MAX_TEXT_BYTES.

typedef struct {
    char text[INPUT_EDIT_MAX_BYTES + 1];
    size_t len;
    size_t cursor;
} InputEdit;

void input_edit_clear(InputEdit *edit);

// Inserts at the cursor. Invalid UTF-8 is rejected; newlines/tabs become
// spaces and other control characters are dropped. Input that does not fit is
// truncated on a code point boundary. Returns true if anything changed.
bool input_edit_insert(InputEdit *edit, StrSlice text);

bool input_edit_backspace(InputEdit *edit);
bool input_edit_delete(InputEdit *edit);
bool input_edit_move_left(InputEdit *edit);
bool input_edit_move_right(InputEdit *edit);
bool input_edit_move_home(InputEdit *edit);
bool input_edit_move_end(InputEdit *edit);
// Removes text[start, end) (both clamped to code point boundaries of the
// current text) and puts the cursor at start.
bool input_edit_delete_range(InputEdit *edit, size_t start, size_t end);

StrSlice input_edit_text(const InputEdit *edit);
StrSlice input_edit_before_cursor(const InputEdit *edit);
StrSlice input_edit_after_cursor(const InputEdit *edit);
// The text with surrounding whitespace removed (what gets sent).
StrSlice input_edit_trimmed(const InputEdit *edit);

#endif
