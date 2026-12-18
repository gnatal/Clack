#ifndef CLACK_UI_INPUT_EDIT_H
#define CLACK_UI_INPUT_EDIT_H

#include <stdbool.h>
#include <stddef.h>

#include "core/str.h"

#define INPUT_EDIT_MAX_BYTES 32768u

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
    bool multiline;
} InputEdit;

void input_edit_clear(InputEdit *edit);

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
bool input_edit_select_left(InputEdit *edit);
bool input_edit_select_right(InputEdit *edit);
bool input_edit_select_up(InputEdit *edit);
bool input_edit_select_down(InputEdit *edit);
bool input_edit_select_home(InputEdit *edit);
bool input_edit_select_end(InputEdit *edit);
bool input_edit_select_all(InputEdit *edit);
bool input_edit_select_range(InputEdit *edit, size_t anchor, size_t cursor);
bool input_edit_selection(const InputEdit *edit, size_t *out_start, size_t *out_end);
bool input_edit_delete_selection(InputEdit *edit);

bool input_edit_delete_range(InputEdit *edit, size_t start, size_t end);

bool input_edit_apply_format(InputEdit *edit, InputFormatKind kind);

size_t input_edit_line_count(const InputEdit *edit);
void input_edit_line_col(const InputEdit *edit, size_t *out_line, size_t *out_col);

StrSlice input_edit_text(const InputEdit *edit);
StrSlice input_edit_trimmed(const InputEdit *edit);

#endif
