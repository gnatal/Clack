#ifndef CLACK_CORE_UNICODE_H
#define CLACK_CORE_UNICODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

// Unicode helpers for text layout (Part 4): grapheme clusters, emoji
// detection, a simplified bidi classification and a display sanitizer.
//
// Every function expects VALID UTF-8 (all text is validated at the network
// and disk boundaries before it gets here). The character tables are
// deliberately compact approximations of the Unicode data files: they cover
// the scripts and emoji people actually send, and every function stays total
// (any input, including adversarial input, gives a bounded, safe answer).

// Combining marks kept per grapheme cluster by unicode_sanitize. "Zalgo" text
// stacks hundreds of marks on one letter, which is unreadable and makes
// layout and glyph rendering slow. Real scripts need at most a few (Hebrew
// points plus cantillation, Vietnamese tone marks, Indic vowel signs).
#define UNICODE_MAX_MARKS_PER_CLUSTER 4u
// Code points kept per cluster. Emoji ZWJ sequences can chain pictographs
// without limit; the longest standard ones use 10 code points.
#define UNICODE_MAX_CLUSTER_CODEPOINTS 16u

// Decodes the code point at `pos`. Returns its length in bytes (1..4), or 0
// at the end of the text. Never reads past `len`.
size_t utf8_decode(const char *ptr, size_t len, size_t pos, uint32_t *out_cp);
// Writes the UTF-8 encoding of `cp` (must be a valid scalar value) and
// returns its length (1..4).
size_t utf8_encode(uint32_t cp, char out[4]);

// --- Character properties -------------------------------------------------

// Explicit direction controls (LRE/RLE/PDF/LRO/RLO, isolates, LRM/RLM/ALM).
// They can make text render in an order that differs from what was typed
// ("Trojan Source"-style spoofing), so they are stripped before display.
bool unicode_is_bidi_control(uint32_t cp);
// Combining marks (nonspacing, enclosing and spacing marks).
bool unicode_is_mark(uint32_t cp);
// Code points that never start a grapheme cluster: marks, ZWJ/ZWNJ,
// variation selectors, emoji skin-tone modifiers and tag characters.
bool unicode_is_extend(uint32_t cp);
bool unicode_is_regional_indicator(uint32_t cp);
bool unicode_is_emoji_modifier(uint32_t cp);
// Pictographs that may form emoji (Unicode "Extended_Pictographic").
bool unicode_is_pictographic(uint32_t cp);
// Pictographs drawn as color emoji even without U+FE0F.
bool unicode_is_emoji_presentation(uint32_t cp);
// Scripts written without spaces between words (CJK ideographs, kana): a
// line may break between any two of their clusters.
bool unicode_is_break_anywhere(uint32_t cp);

// Simplified bidi classes, kept for quick classification.
typedef enum {
    BIDI_NEUTRAL,      // Spaces, punctuation, symbols, emoji.
    BIDI_LTR,          // Strong left-to-right (Latin, CJK, ...).
    BIDI_RTL,          // Strong right-to-left (Hebrew, Arabic, ...).
    BIDI_NUMBER,       // Digits (European and Arabic-Indic).
} BidiClass;

BidiClass unicode_bidi_class(uint32_t cp);
// The class of a word: its first strong character, else NUMBER if it has
// digits, else NEUTRAL.
BidiClass unicode_bidi_class_of(StrSlice text);

// Full UAX #9 character-level implicit bidi types (Part 11).
typedef enum {
    BIDI_T_L,    // Strong Left-to-Right
    BIDI_T_R,    // Strong Right-to-Left (Hebrew, NKo, Thaana...)
    BIDI_T_AL,   // Strong Arabic Letter (Arabic, Syriac)
    BIDI_T_EN,   // European Number (0-9)
    BIDI_T_ES,   // European Separator (+, -)
    BIDI_T_ET,   // European Terminator (#, $, %, €, £, ¥, °)
    BIDI_T_AN,   // Arabic-Indic Number (U+0660..0669, U+06F0..06F9)
    BIDI_T_CS,   // Common Separator (,, ., :, /)
    BIDI_T_NSM,  // Non-Spacing Mark
    BIDI_T_WS,   // Whitespace
    BIDI_T_S,    // Segment Separator (\t)
    BIDI_T_B,    // Paragraph Separator (\n, \r)
    BIDI_T_ON,   // Other Neutral (brackets, punctuation, emoji)
} BidiType;

BidiType unicode_bidi_type(uint32_t cp);
// UAX #9 L4 mirrored glyph for RTL runs (e.g. '(' <-> ')', '[' <-> ']'), or 0.
uint32_t unicode_bidi_mirror(uint32_t cp);
// UAX #9 BD16 paired bracket lookup (N0). Returns true for paired brackets.
bool unicode_bidi_bracket_pair(uint32_t cp, uint32_t *out_match, bool *out_is_open);

// --- Grapheme clusters ----------------------------------------------------

// Byte offset of the next / previous grapheme cluster boundary (a
// simplified UAX #29: CR LF, extends and spacing marks, emoji ZWJ sequences,
// regional-indicator pairs and Hangul syllables are never split).
size_t unicode_next_grapheme(const char *ptr, size_t len, size_t pos);
size_t unicode_prev_grapheme(const char *ptr, size_t len, size_t pos);

// True when one grapheme cluster should be drawn as a color emoji: a flag,
// a keycap, a pictograph with emoji presentation (by default, through
// U+FE0F or a skin-tone modifier), or an emoji ZWJ sequence.
bool unicode_cluster_is_emoji(StrSlice cluster);

// --- Sanitizing -----------------------------------------------------------

// Copies `in` to `out` for display: removes bidi controls, keeps at most
// UNICODE_MAX_MARKS_PER_CLUSTER marks and UNICODE_MAX_CLUSTER_CODEPOINTS
// code points per cluster, and turns U+2028/U+2029 into '\n'. The result is
// valid UTF-8 and never longer than the input. Returns the bytes written,
// truncated on a code point boundary if `cap` is too small.
size_t unicode_sanitize(StrSlice in, char *out, size_t cap);
// True if unicode_sanitize would change the text.
bool unicode_needs_sanitize(StrSlice in);

#endif
