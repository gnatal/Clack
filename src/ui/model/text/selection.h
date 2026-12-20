#ifndef CLACK_UI_SELECTION_H
#define CLACK_UI_SELECTION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/model/tables/message_window.h"
#include "ui/model/text/rich_text.h"

typedef struct {
    uint64_t message_id;
    uint32_t offset;
} TextPos;

typedef struct {
    bool is_active;
    bool is_dragging;
    TextPos anchor;
    TextPos focus;
} FeedSelection;

void selection_clear(FeedSelection *sel);
void selection_begin(FeedSelection *sel, uint64_t message_id, uint32_t start, uint32_t end);
void selection_extend(FeedSelection *sel, TextPos focus);
bool selection_is_empty(const FeedSelection *sel);

bool selection_range(const FeedSelection *sel, uint64_t id, size_t len, size_t *out_start, size_t *out_end);

void selection_word_bounds(StrSlice text, size_t offset, size_t *out_start, size_t *out_end);

ErrCode selection_copy_text(const FeedSelection *sel, const MessageWindow *window, const RichStyle *style,
                            char **out_text, size_t *out_len);

#endif
