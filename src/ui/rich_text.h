#ifndef CLACK_UI_RICH_TEXT_H
#define CLACK_UI_RICH_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/arena.h"
#include "core/err.h"
#include "core/str.h"

// Rich text layout (Part 4): turns a message body into positioned runs of
// plain text, color emoji and custom emotes, wrapped to a width.
//
// Pure logic, no SDL: text widths come from an injected callback so the
// module is unit-tested with a fake font. Units are whatever the callback
// and the style use (the chat feed passes logical points).
//
// Pipeline (see documentation/text_rendering.md):
//   1. Tokenize grapheme clusters into words, spaces, newlines, emoji and
//      `:shortcode:` emotes. Grapheme clusters are never split, so ZWJ
//      sequences, skin tones and flags survive wrapping.
//   2. Resolve word-level bidi levels per paragraph (a simplified UAX #9:
//      strong words set direction, numbers follow W7, neutrals follow N1/N2).
//   3. Wrap greedily in logical order; a word wider than the line is split at
//      grapheme boundaries.
//   4. Reorder each line visually (UAX #9 L1/L2) and assign x positions;
//      right-to-left paragraphs are right-aligned.
//
// Input must be valid UTF-8 (validated at the network/disk boundary) and
// should already be sanitized (unicode_sanitize), so no bidi controls remain.

typedef enum {
    RICH_RUN_TEXT,   // Plain glyphs: draw `text` with the body font.
    RICH_RUN_EMOJI,  // One color emoji cluster: `text` is its UTF-8.
    RICH_RUN_EMOTE,  // A custom emote: `emote_ref` from the resolver.
    RICH_RUN_SPACE,  // Whitespace that is not drawn (kept for caret mapping).
} RichRunKind;

typedef struct {
    RichRunKind kind;
    StrSlice text;       // Glyphs / emoji cluster (may point at static data).
    uint32_t emote_ref;  // RICH_RUN_EMOTE only.
    uint32_t src_start;  // Source byte range this run came from.
    uint32_t src_len;
    float x;             // Box relative to the layout origin.
    float y;             // Top of the line.
    float w;
    float line_h;        // Height of the line the run sits on.
    float glyph_h;       // Emoji/emote side, or 0 for text.
    bool is_rtl;         // Odd bidi level: glyphs read right to left.
} RichRun;

typedef struct {
    RichRun *runs;  // Visual order, line by line.
    size_t count;
    float width;    // Widest line (max_width if any line is right-aligned).
    float height;
    uint32_t line_count;
    bool is_jumbo;  // Only emoji: drawn large.
} RichLayout;

// Width of `text` in the layout's units (the body font).
typedef float (*RichMeasureFn)(const void *userdata, StrSlice text);
// Maps a custom emote name (without colons) to a renderer reference.
typedef bool (*RichEmoteFn)(const void *userdata, StrSlice name, uint32_t *out_ref);

typedef struct {
    RichMeasureFn measure;
    RichEmoteFn resolve_emote;  // May be NULL (no custom emotes).
    const void *userdata;  // Passed back to the callbacks, read only.
    float line_height;   // Height of one text line.
    float emoji_size;    // Inline emoji/emote side (about the line height).
    float jumbo_size;    // Side for emoji-only messages.
    bool resolve_shortcodes;  // Substitute `:name:` (off for the composer).
    bool allow_jumbo;
} RichStyle;

// max_width for text that never wraps (the composer line).
#define RICH_NO_WRAP 1.0e9f
// Messages with more emoji than this are drawn at the inline size.
#define RICH_JUMBO_MAX_EMOJI 27u
// Shortcode names, as in emoji_name_is_valid: [a-z0-9_+-]{1,32}.
#define RICH_MAX_SHORTCODE 32u

// Lays out `text` wrapped at `max_width` (use a huge value for one line).
// Every allocation comes from `arena`; the result points into `text`, the
// static emoji table and the arena, so it lives as long as all three.
ErrCode rich_text_layout(StrSlice text, float max_width, const RichStyle *style, Arena *arena,
                         RichLayout *out);

// X position of a caret at source byte offset `offset` (a grapheme
// boundary) in a laid-out single line. Needs the same style.
float rich_text_caret_x(const RichLayout *layout, StrSlice text, size_t offset, const RichStyle *style);

// --- Text selection (the feed) ---------------------------------------------

// Source byte offset (always a grapheme boundary) nearest to the point
// (x, y), relative to the layout origin. Above the first line gives 0,
// below the last gives text.len; left or right of a line snaps to its
// nearest run. Emoji and emotes are never split: their left half maps to
// the offset before them, the right half to the offset after.
size_t rich_text_offset_at(const RichLayout *layout, StrSlice text, float x, float y, const RichStyle *style);

// Horizontal span [*out_x0, *out_x1) that the source range
// [sel_start, sel_end) covers within one run (right-to-left runs are
// mirrored). False when the run holds none of it.
bool rich_text_run_span(const RichRun *run, StrSlice text, size_t sel_start, size_t sel_end,
                        const RichStyle *style, float *out_x0, float *out_x1);

// The text a reader sees in [start, end) of a message body: `:shortcode:`s
// that render as emoji become the emoji (custom emotes keep their `:name:`).
// A shortcode overlapping the range is copied whole, as it is highlighted
// whole. `style` must be the one the body was laid out with (its emote
// resolver decides which `:name:`s are consumed). Writes at most `cap` bytes (no terminator) when `out` is non-NULL;
// returns the bytes needed, so call once with NULL to size the buffer.
size_t rich_text_copy_plain(StrSlice text, size_t start, size_t end, const RichStyle *style, char *out,
                            size_t cap);

#endif
