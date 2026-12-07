#ifndef CLACK_UI_SELECTION_H
#define CLACK_UI_SELECTION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/message_window.h"
#include "ui/rich_text.h"

// Text selection in the chat feed. Pure logic (no SDL), unit tested.
//
// A position is (message id, byte offset into the displayed body), so a
// selection survives scrolling, paging and window trims: messages that
// leave the window simply stop contributing. The anchor is where the drag
// started, the focus where it is now; either may come first.

typedef struct {
    uint64_t message_id;
    uint32_t offset;  // Grapheme boundary in the body.
} TextPos;

typedef struct {
    bool is_active;    // Something was clicked in the feed.
    bool is_dragging;  // The mouse button is still down.
    TextPos anchor;
    TextPos focus;
} FeedSelection;

void selection_clear(FeedSelection *sel);
// Starts a selection of [start, end) in one message (a click selects nothing,
// a double click a word, a triple click the message).
void selection_begin(FeedSelection *sel, uint64_t message_id, uint32_t start, uint32_t end);
void selection_extend(FeedSelection *sel, TextPos focus);
bool selection_is_empty(const FeedSelection *sel);

// The selected bytes of message `id` whose body is `len` bytes long.
bool selection_range(const FeedSelection *sel, uint64_t id, size_t len, size_t *out_start, size_t *out_end);

// The word around `offset`: the run of non-whitespace grapheme clusters
// containing it (or the whitespace run, when clicked between words).
void selection_word_bounds(StrSlice text, size_t offset, size_t *out_start, size_t *out_end);

// The selected text of the loaded messages as the reader sees it (emoji
// shortcodes become emoji; see rich_text_copy_plain), one message per line.
// `style` is the one message bodies are laid out with. Heap allocated,
// NUL-terminated (free() it). ERR_NOT_FOUND when nothing is selected.
ErrCode selection_copy_text(const FeedSelection *sel, const MessageWindow *window, const RichStyle *style,
                            char **out_text, size_t *out_len);

#endif
