#ifndef CLACK_CORE_UNICODE_H
#define CLACK_CORE_UNICODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

#define UNICODE_MAX_MARKS_PER_CLUSTER 4u
#define UNICODE_MAX_CLUSTER_CODEPOINTS 16u

size_t utf8_decode(const char *ptr, size_t len, size_t pos, uint32_t *out_cp);
size_t utf8_encode(uint32_t cp, char out[4]);

bool unicode_is_bidi_control(uint32_t cp);
bool unicode_is_mark(uint32_t cp);
bool unicode_is_extend(uint32_t cp);
bool unicode_is_regional_indicator(uint32_t cp);
bool unicode_is_emoji_modifier(uint32_t cp);
bool unicode_is_pictographic(uint32_t cp);
bool unicode_is_emoji_presentation(uint32_t cp);
bool unicode_is_break_anywhere(uint32_t cp);

typedef enum {
    BIDI_NEUTRAL,
    BIDI_LTR,
    BIDI_RTL,
    BIDI_NUMBER,
} BidiClass;

BidiClass unicode_bidi_class(uint32_t cp);
BidiClass unicode_bidi_class_of(StrSlice text);

typedef enum {
    BIDI_T_L,
    BIDI_T_R,
    BIDI_T_AL,
    BIDI_T_EN,
    BIDI_T_ES,
    BIDI_T_ET,
    BIDI_T_AN,
    BIDI_T_CS,
    BIDI_T_NSM,
    BIDI_T_WS,
    BIDI_T_S,
    BIDI_T_B,
    BIDI_T_ON,
} BidiType;

BidiType unicode_bidi_type(uint32_t cp);
uint32_t unicode_bidi_mirror(uint32_t cp);
bool unicode_bidi_bracket_pair(uint32_t cp, uint32_t *out_match, bool *out_is_open);

size_t unicode_next_grapheme(const char *ptr, size_t len, size_t pos);
size_t unicode_prev_grapheme(const char *ptr, size_t len, size_t pos);

bool unicode_cluster_is_emoji(StrSlice cluster);

size_t unicode_sanitize(StrSlice in, char *out, size_t cap);
bool unicode_needs_sanitize(StrSlice in);

#endif
