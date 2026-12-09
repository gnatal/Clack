#include "core/unicode.h"

#include <string.h>

#define CP_ZWJ  0x200Du
#define CP_ZWNJ 0x200Cu
#define CP_VS15 0xFE0Eu  // Text presentation selector.
#define CP_VS16 0xFE0Fu  // Emoji presentation selector.
#define CP_KEYCAP 0x20E3u

typedef struct {
    uint32_t lo;
    uint32_t hi;
} CpRange;

#define RANGE_COUNT(table) (sizeof(table) / sizeof((table)[0]))

// Binary search over a sorted, non-overlapping range table.
static bool cp_in(const CpRange *table, size_t count, uint32_t cp) {
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        if (cp < table[mid].lo) {
            hi = mid;
        } else if (cp > table[mid].hi) {
            lo = mid + 1u;
        } else {
            return true;
        }
    }
    return false;
}

// ===========================================================================
// Tables (approximations of the Unicode 15 data files; see unicode.h)
// ===========================================================================

// General categories Mn, Mc and Me in the scripts we expect to meet.
static const CpRange MARKS[] = {
    {0x0300, 0x036F}, {0x0483, 0x0489}, {0x0591, 0x05BD}, {0x05BF, 0x05BF}, {0x05C1, 0x05C2},
    {0x05C4, 0x05C5}, {0x05C7, 0x05C7}, {0x0610, 0x061A}, {0x064B, 0x065F}, {0x0670, 0x0670},
    {0x06D6, 0x06DC}, {0x06DF, 0x06E4}, {0x06E7, 0x06E8}, {0x06EA, 0x06ED}, {0x0711, 0x0711},
    {0x0730, 0x074A}, {0x07A6, 0x07B0}, {0x07EB, 0x07F3}, {0x0816, 0x0819}, {0x081B, 0x0823},
    {0x0825, 0x0827}, {0x0829, 0x082D}, {0x0859, 0x085B}, {0x0898, 0x089F}, {0x08CA, 0x08E1},
    {0x08E3, 0x0903}, {0x093A, 0x093C}, {0x093E, 0x094F}, {0x0951, 0x0957}, {0x0962, 0x0963},
    {0x0981, 0x0983}, {0x09BC, 0x09BC}, {0x09BE, 0x09C4}, {0x09C7, 0x09C8}, {0x09CB, 0x09CD},
    {0x09D7, 0x09D7}, {0x09E2, 0x09E3}, {0x0A01, 0x0A03}, {0x0A3C, 0x0A51}, {0x0A70, 0x0A71},
    {0x0A75, 0x0A75}, {0x0A81, 0x0A83}, {0x0ABC, 0x0ABC}, {0x0ABE, 0x0ACD}, {0x0AE2, 0x0AE3},
    {0x0B01, 0x0B03}, {0x0B3C, 0x0B3C}, {0x0B3E, 0x0B57}, {0x0B62, 0x0B63}, {0x0B82, 0x0B82},
    {0x0BBE, 0x0BCD}, {0x0BD7, 0x0BD7}, {0x0C00, 0x0C04}, {0x0C3C, 0x0C3C}, {0x0C3E, 0x0C56},
    {0x0C62, 0x0C63}, {0x0C81, 0x0C83}, {0x0CBC, 0x0CBC}, {0x0CBE, 0x0CD6}, {0x0CE2, 0x0CE3},
    {0x0D00, 0x0D03}, {0x0D3B, 0x0D3C}, {0x0D3E, 0x0D4D}, {0x0D57, 0x0D57}, {0x0D62, 0x0D63},
    {0x0D81, 0x0D83}, {0x0DCA, 0x0DDF}, {0x0DF2, 0x0DF3}, {0x0E31, 0x0E31}, {0x0E34, 0x0E3A},
    {0x0E47, 0x0E4E}, {0x0EB1, 0x0EB1}, {0x0EB4, 0x0EBC}, {0x0EC8, 0x0ECE}, {0x0F18, 0x0F19},
    {0x0F35, 0x0F35}, {0x0F37, 0x0F37}, {0x0F39, 0x0F39}, {0x0F3E, 0x0F3F}, {0x0F71, 0x0F84},
    {0x0F86, 0x0F87}, {0x0F8D, 0x0FBC}, {0x0FC6, 0x0FC6}, {0x102B, 0x103E}, {0x1056, 0x1059},
    {0x105E, 0x1060}, {0x1062, 0x1064}, {0x1067, 0x106D}, {0x1071, 0x1074}, {0x1082, 0x108D},
    {0x108F, 0x108F}, {0x109A, 0x109D}, {0x135D, 0x135F}, {0x1712, 0x1715}, {0x1732, 0x1734},
    {0x1752, 0x1753}, {0x1772, 0x1773}, {0x17B4, 0x17D3}, {0x17DD, 0x17DD}, {0x180B, 0x180D},
    {0x180F, 0x180F}, {0x1885, 0x1886}, {0x18A9, 0x18A9}, {0x1920, 0x193B}, {0x1A17, 0x1A1B},
    {0x1A55, 0x1A7F}, {0x1AB0, 0x1AFF}, {0x1B00, 0x1B04}, {0x1B34, 0x1B44}, {0x1B6B, 0x1B73},
    {0x1B80, 0x1B82}, {0x1BA1, 0x1BAD}, {0x1BE6, 0x1BF3}, {0x1C24, 0x1C37}, {0x1CD0, 0x1CD2},
    {0x1CD4, 0x1CE8}, {0x1CED, 0x1CED}, {0x1CF4, 0x1CF4}, {0x1CF7, 0x1CF9}, {0x1DC0, 0x1DFF},
    {0x20D0, 0x20F0}, {0x2CEF, 0x2CF1}, {0x2D7F, 0x2D7F}, {0x2DE0, 0x2DFF}, {0x302A, 0x302F},
    {0x3099, 0x309A}, {0xA66F, 0xA672}, {0xA674, 0xA67D}, {0xA69E, 0xA69F}, {0xA6F0, 0xA6F1},
    {0xA802, 0xA802}, {0xA806, 0xA806}, {0xA80B, 0xA80B}, {0xA823, 0xA827}, {0xA82C, 0xA82C},
    {0xA880, 0xA881}, {0xA8B4, 0xA8C5}, {0xA8E0, 0xA8F1}, {0xA8FF, 0xA8FF}, {0xA926, 0xA92D},
    {0xA947, 0xA953}, {0xA980, 0xA983}, {0xA9B3, 0xA9C0}, {0xA9E5, 0xA9E5}, {0xAA29, 0xAA36},
    {0xAA43, 0xAA43}, {0xAA4C, 0xAA4D}, {0xAA7B, 0xAA7D}, {0xAAB0, 0xAAB0}, {0xAAB2, 0xAAB4},
    {0xAAB7, 0xAAB8}, {0xAABE, 0xAABF}, {0xAAC1, 0xAAC1}, {0xAAEB, 0xAAEF}, {0xAAF5, 0xAAF6},
    {0xABE3, 0xABEA}, {0xABEC, 0xABED}, {0xFB1E, 0xFB1E}, {0xFE20, 0xFE2F}, {0x101FD, 0x101FD},
    {0x102E0, 0x102E0}, {0x10376, 0x1037A}, {0x10A01, 0x10A0F}, {0x10A38, 0x10A3F},
    {0x11000, 0x11002}, {0x11038, 0x11046}, {0x1107F, 0x11082}, {0x110B0, 0x110BA},
    {0x11100, 0x11102}, {0x11127, 0x11134}, {0x1D165, 0x1D169}, {0x1D16D, 0x1D172},
    {0x1D17B, 0x1D182}, {0x1D185, 0x1D18B}, {0x1D1AA, 0x1D1AD}, {0x1D242, 0x1D244},
};

// Extended_Pictographic.
static const CpRange PICTOGRAPHS[] = {
    {0x00A9, 0x00A9}, {0x00AE, 0x00AE}, {0x203C, 0x203C}, {0x2049, 0x2049}, {0x2122, 0x2122},
    {0x2139, 0x2139}, {0x2194, 0x2199}, {0x21A9, 0x21AA}, {0x231A, 0x231B}, {0x2328, 0x2328},
    {0x2388, 0x2388}, {0x23CF, 0x23CF}, {0x23E9, 0x23F3}, {0x23F8, 0x23FA}, {0x24C2, 0x24C2},
    {0x25AA, 0x25AB}, {0x25B6, 0x25B6}, {0x25C0, 0x25C0}, {0x25FB, 0x25FE}, {0x2600, 0x2605},
    {0x2607, 0x2612}, {0x2614, 0x2685}, {0x2690, 0x2705}, {0x2708, 0x2712}, {0x2714, 0x2714},
    {0x2716, 0x2716}, {0x271D, 0x271D}, {0x2721, 0x2721}, {0x2728, 0x2728}, {0x2733, 0x2734},
    {0x2744, 0x2744}, {0x2747, 0x2747}, {0x274C, 0x274C}, {0x274E, 0x274E}, {0x2753, 0x2755},
    {0x2757, 0x2757}, {0x2763, 0x2767}, {0x2795, 0x2797}, {0x27A1, 0x27A1}, {0x27B0, 0x27B0},
    {0x27BF, 0x27BF}, {0x2934, 0x2935}, {0x2B05, 0x2B07}, {0x2B1B, 0x2B1C}, {0x2B50, 0x2B50},
    {0x2B55, 0x2B55}, {0x3030, 0x3030}, {0x303D, 0x303D}, {0x3297, 0x3297}, {0x3299, 0x3299},
    {0x1F000, 0x1F0FF}, {0x1F10D, 0x1F10F}, {0x1F12F, 0x1F12F}, {0x1F16C, 0x1F171},
    {0x1F17E, 0x1F17F}, {0x1F18E, 0x1F18E}, {0x1F191, 0x1F19A}, {0x1F1AD, 0x1F1E5},
    {0x1F201, 0x1F20F}, {0x1F21A, 0x1F21A}, {0x1F22F, 0x1F22F}, {0x1F232, 0x1F23A},
    {0x1F23C, 0x1F23F}, {0x1F249, 0x1F3FA}, {0x1F400, 0x1F53D}, {0x1F546, 0x1F64F},
    {0x1F680, 0x1F6FF}, {0x1F774, 0x1F77F}, {0x1F7D5, 0x1F7FF}, {0x1F80C, 0x1F80F},
    {0x1F848, 0x1F84F}, {0x1F85A, 0x1F85F}, {0x1F888, 0x1F88F}, {0x1F8AE, 0x1F8FF},
    {0x1F90C, 0x1F93A}, {0x1F93C, 0x1F945}, {0x1F947, 0x1FAFF}, {0x1FC00, 0x1FFFD},
};

// Emoji_Presentation: drawn as emoji without a variation selector.
static const CpRange EMOJI_PRESENTATION[] = {
    {0x231A, 0x231B}, {0x23E9, 0x23EC}, {0x23F0, 0x23F0}, {0x23F3, 0x23F3}, {0x25FD, 0x25FE},
    {0x2614, 0x2615}, {0x2648, 0x2653}, {0x267F, 0x267F}, {0x2693, 0x2693}, {0x26A1, 0x26A1},
    {0x26AA, 0x26AB}, {0x26BD, 0x26BE}, {0x26C4, 0x26C5}, {0x26CE, 0x26CE}, {0x26D4, 0x26D4},
    {0x26EA, 0x26EA}, {0x26F2, 0x26F3}, {0x26F5, 0x26F5}, {0x26FA, 0x26FA}, {0x26FD, 0x26FD},
    {0x2705, 0x2705}, {0x270A, 0x270B}, {0x2728, 0x2728}, {0x274C, 0x274C}, {0x274E, 0x274E},
    {0x2753, 0x2755}, {0x2757, 0x2757}, {0x2795, 0x2797}, {0x27B0, 0x27B0}, {0x27BF, 0x27BF},
    {0x2B1B, 0x2B1C}, {0x2B50, 0x2B50}, {0x2B55, 0x2B55}, {0x1F004, 0x1F004},
    {0x1F0CF, 0x1F0CF}, {0x1F18E, 0x1F18E}, {0x1F191, 0x1F19A}, {0x1F201, 0x1F201},
    {0x1F21A, 0x1F21A}, {0x1F22F, 0x1F22F}, {0x1F232, 0x1F236}, {0x1F238, 0x1F23A},
    {0x1F250, 0x1F251}, {0x1F300, 0x1F320}, {0x1F32D, 0x1F335}, {0x1F337, 0x1F37C},
    {0x1F37E, 0x1F393}, {0x1F3A0, 0x1F3CA}, {0x1F3CF, 0x1F3D3}, {0x1F3E0, 0x1F3F0},
    {0x1F3F4, 0x1F3F4}, {0x1F3F8, 0x1F43E}, {0x1F440, 0x1F440}, {0x1F442, 0x1F4FC},
    {0x1F4FF, 0x1F53D}, {0x1F54B, 0x1F54E}, {0x1F550, 0x1F567}, {0x1F57A, 0x1F57A},
    {0x1F595, 0x1F596}, {0x1F5A4, 0x1F5A4}, {0x1F5FB, 0x1F64F}, {0x1F680, 0x1F6C5},
    {0x1F6CC, 0x1F6CC}, {0x1F6D0, 0x1F6D2}, {0x1F6D5, 0x1F6D7}, {0x1F6DC, 0x1F6DF},
    {0x1F6EB, 0x1F6EC}, {0x1F6F4, 0x1F6FC}, {0x1F7E0, 0x1F7EB}, {0x1F7F0, 0x1F7F0},
    {0x1F90C, 0x1F93A}, {0x1F93C, 0x1F945}, {0x1F947, 0x1F9FF}, {0x1FA70, 0x1FAFF},
};

// Strong right-to-left scripts: Hebrew, Arabic, Syriac, Thaana, N'Ko,
// Samaritan, Mandaic and their presentation forms.
static const CpRange BIDI_RTL_RANGES[] = {
    {0x0590, 0x08FF}, {0xFB1D, 0xFDFF}, {0xFE70, 0xFEFF}, {0x10800, 0x10FFF}, {0x1E800, 0x1EFFF},
};

// Strong left-to-right letters (Latin, Greek, Cyrillic, Indic, CJK, ...).
static const CpRange BIDI_LTR_RANGES[] = {
    {0x0041, 0x005A}, {0x0061, 0x007A}, {0x00AA, 0x00AA}, {0x00B5, 0x00B5}, {0x00BA, 0x00BA},
    {0x00C0, 0x00D6}, {0x00D8, 0x00F6}, {0x00F8, 0x02B8}, {0x0370, 0x0373}, {0x0376, 0x03FF},
    {0x0400, 0x058F}, {0x0900, 0x1FFF}, {0x2C00, 0x2DFF}, {0x3040, 0x9FFF}, {0xA000, 0xD7FF},
    {0xF900, 0xFB1C}, {0xFF21, 0xFF3A}, {0xFF41, 0xFF5A}, {0xFF66, 0xFFDC}, {0x10000, 0x107FF},
    {0x11000, 0x1E7FF}, {0x20000, 0x3FFFF},
};

static const CpRange BIDI_NUMBERS[] = {
    {0x0030, 0x0039}, {0x0660, 0x0669}, {0x06F0, 0x06F9}, {0x07C0, 0x07C9}, {0xFF10, 0xFF19},
};

static const CpRange BREAK_ANYWHERE[] = {
    {0x2E80, 0x2FDF}, {0x3040, 0x30FF}, {0x31F0, 0x31FF}, {0x3400, 0x4DBF}, {0x4E00, 0x9FFF},
    {0xF900, 0xFAFF}, {0xFF66, 0xFF9F}, {0x20000, 0x3FFFF},
};

// ===========================================================================
// UTF-8
// ===========================================================================

size_t utf8_decode(const char *ptr, size_t len, size_t pos, uint32_t *out_cp) {
    if (ptr == NULL || pos >= len) {
        *out_cp = 0;
        return 0;
    }
    const unsigned char *s = (const unsigned char *)ptr;
    unsigned char lead = s[pos];
    size_t n = 1;
    uint32_t cp = lead;
    if (lead >= 0xF0u) {
        n = 4;
        cp = lead & 0x07u;
    } else if (lead >= 0xE0u) {
        n = 3;
        cp = lead & 0x0Fu;
    } else if (lead >= 0xC0u) {
        n = 2;
        cp = lead & 0x1Fu;
    }
    if (n > len - pos) {
        // Truncated (cannot happen for validated text): consume one byte.
        *out_cp = 0xFFFDu;
        return 1;
    }
    for (size_t i = 1; i < n; i++) {
        cp = (cp << 6) | (s[pos + i] & 0x3Fu);
    }
    *out_cp = cp;
    return n;
}

size_t utf8_encode(uint32_t cp, char out[4]) {
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    out[0] = (char)(0xF0u | (cp >> 18));
    out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4;
}

// ===========================================================================
// Properties
// ===========================================================================

bool unicode_is_bidi_control(uint32_t cp) {
    return cp == 0x061Cu || cp == 0x200Eu || cp == 0x200Fu || (cp >= 0x202Au && cp <= 0x202Eu) ||
           (cp >= 0x2066u && cp <= 0x2069u);
}

bool unicode_is_mark(uint32_t cp) {
    return cp >= 0x0300u && cp_in(MARKS, RANGE_COUNT(MARKS), cp);
}

bool unicode_is_emoji_modifier(uint32_t cp) {
    return cp >= 0x1F3FBu && cp <= 0x1F3FFu;
}

static bool unicode_is_variation_selector(uint32_t cp) {
    return (cp >= 0xFE00u && cp <= 0xFE0Fu) || (cp >= 0xE0100u && cp <= 0xE01EFu);
}

static bool unicode_is_tag(uint32_t cp) {
    return cp >= 0xE0020u && cp <= 0xE007Fu;
}

bool unicode_is_extend(uint32_t cp) {
    return cp == CP_ZWJ || cp == CP_ZWNJ || unicode_is_variation_selector(cp) ||
           unicode_is_emoji_modifier(cp) || unicode_is_tag(cp) || unicode_is_mark(cp);
}

bool unicode_is_regional_indicator(uint32_t cp) {
    return cp >= 0x1F1E6u && cp <= 0x1F1FFu;
}

bool unicode_is_pictographic(uint32_t cp) {
    return cp >= 0x00A9u && cp_in(PICTOGRAPHS, RANGE_COUNT(PICTOGRAPHS), cp);
}

bool unicode_is_emoji_presentation(uint32_t cp) {
    return cp >= 0x231Au && cp_in(EMOJI_PRESENTATION, RANGE_COUNT(EMOJI_PRESENTATION), cp);
}

bool unicode_is_break_anywhere(uint32_t cp) {
    return cp >= 0x2E80u && cp_in(BREAK_ANYWHERE, RANGE_COUNT(BREAK_ANYWHERE), cp);
}

BidiClass unicode_bidi_class(uint32_t cp) {
    if (cp_in(BIDI_NUMBERS, RANGE_COUNT(BIDI_NUMBERS), cp)) {
        return BIDI_NUMBER;
    }
    if (cp >= 0x0590u && cp_in(BIDI_RTL_RANGES, RANGE_COUNT(BIDI_RTL_RANGES), cp)) {
        return BIDI_RTL;
    }
    if (cp_in(BIDI_LTR_RANGES, RANGE_COUNT(BIDI_LTR_RANGES), cp) && !unicode_is_mark(cp)) {
        return BIDI_LTR;
    }
    return BIDI_NEUTRAL;
}

BidiClass unicode_bidi_class_of(StrSlice text) {
    bool has_number = false;
    size_t pos = 0;
    while (pos < text.len) {
        uint32_t cp = 0;
        size_t n = utf8_decode(text.ptr, text.len, pos, &cp);
        pos += n;
        BidiClass cls = unicode_bidi_class(cp);
        if (cls == BIDI_LTR || cls == BIDI_RTL) {
            return cls;
        }
        has_number |= (cls == BIDI_NUMBER);
    }
    return has_number ? BIDI_NUMBER : BIDI_NEUTRAL;
}

static bool unicode_is_arabic_letter(uint32_t cp) {
    return (cp >= 0x0600u && cp <= 0x06FFu && !(cp >= 0x0660u && cp <= 0x0669u) &&
            !(cp >= 0x06F0u && cp <= 0x06F9u) && !unicode_is_mark(cp)) ||
           (cp >= 0x0750u && cp <= 0x077Fu) || (cp >= 0x08A0u && cp <= 0x08FFu) ||
           (cp >= 0xFB50u && cp <= 0xFDFFu) || (cp >= 0xFE70u && cp <= 0xFEFFu);
}

BidiType unicode_bidi_type(uint32_t cp) {
    if (cp == '\n' || cp == '\r' || cp == 0x2029u) {
        return BIDI_T_B;
    }
    if (cp == '\t') {
        return BIDI_T_S;
    }
    if (cp == ' ' || cp == 0x00A0u || (cp >= 0x2000u && cp <= 0x200Au) || cp == 0x3000u) {
        return BIDI_T_WS;
    }
    if (unicode_is_mark(cp)) {
        return BIDI_T_NSM;
    }
    if (cp >= '0' && cp <= '9') {
        return BIDI_T_EN;
    }
    if ((cp >= 0x0660u && cp <= 0x0669u) || (cp >= 0x06F0u && cp <= 0x06F9u)) {
        return BIDI_T_AN;
    }
    if (cp == '+' || cp == '-') {
        return BIDI_T_ES;
    }
    if (cp == '#' || cp == '$' || cp == '%' || cp == 0x00A3u || cp == 0x00A4u || cp == 0x00A5u ||
        cp == 0x00B0u || cp == 0x00B1u || cp == 0x20ACu) {
        return BIDI_T_ET;
    }
    if (cp == ',' || cp == '.' || cp == ':' || cp == '/') {
        return BIDI_T_CS;
    }
    if (unicode_is_arabic_letter(cp)) {
        return BIDI_T_AL;
    }
    switch (unicode_bidi_class(cp)) {
    case BIDI_LTR:     return BIDI_T_L;
    case BIDI_RTL:     return BIDI_T_R;
    case BIDI_NUMBER:  return BIDI_T_EN;
    case BIDI_NEUTRAL: return BIDI_T_ON;
    }
    return BIDI_T_ON;
}

uint32_t unicode_bidi_mirror(uint32_t cp) {
    switch (cp) {
    case '(':      return ')';
    case ')':      return '(';
    case '[':      return ']';
    case ']':      return '[';
    case '{':      return '}';
    case '}':      return '{';
    case '<':      return '>';
    case '>':      return '<';
    case 0x00ABu:  return 0x00BBu;  // « »
    case 0x00BBu:  return 0x00ABu;
    case 0x2039u:  return 0x203Au;  // ‹ ›
    case 0x203Au:  return 0x2039u;
    case 0xFF08u:  return 0xFF09u;  // （ ）
    case 0xFF09u:  return 0xFF08u;
    case 0x300Cu:  return 0x300Du;  // 「 」
    case 0x300Du:  return 0x300Cu;
    case 0x300Eu:  return 0x300Fu;  // 『 』
    case 0x300Fu:  return 0x300Eu;
    case 0x3010u:  return 0x3011u;  // 【 】
    case 0x3011u:  return 0x3010u;
    default:       return 0u;
    }
}

bool unicode_bidi_bracket_pair(uint32_t cp, uint32_t *out_match, bool *out_is_open) {
    uint32_t match = 0u;
    bool is_open = false;
    switch (cp) {
    case '(':      match = ')'; is_open = true; break;
    case ')':      match = '('; is_open = false; break;
    case '[':      match = ']'; is_open = true; break;
    case ']':      match = '['; is_open = false; break;
    case '{':      match = '}'; is_open = true; break;
    case '}':      match = '{'; is_open = false; break;
    case 0xFF08u:  match = 0xFF09u; is_open = true; break;
    case 0xFF09u:  match = 0xFF08u; is_open = false; break;
    case 0x300Cu:  match = 0x300Du; is_open = true; break;
    case 0x300Du:  match = 0x300Cu; is_open = false; break;
    case 0x300Eu:  match = 0x300Fu; is_open = true; break;
    case 0x300Fu:  match = 0x300Eu; is_open = false; break;
    case 0x3010u:  match = 0x3011u; is_open = true; break;
    case 0x3011u:  match = 0x3010u; is_open = false; break;
    default:       return false;
    }
    if (out_match != NULL) {
        *out_match = match;
    }
    if (out_is_open != NULL) {
        *out_is_open = is_open;
    }
    return true;
}

// ===========================================================================
// Grapheme clusters
// ===========================================================================

typedef enum {
    HANGUL_NONE,
    HANGUL_L,
    HANGUL_V,
    HANGUL_T,
    HANGUL_LV,
    HANGUL_LVT,
} HangulType;

static HangulType hangul_type(uint32_t cp) {
    if ((cp >= 0x1100u && cp <= 0x115Fu) || (cp >= 0xA960u && cp <= 0xA97Cu)) {
        return HANGUL_L;
    }
    if ((cp >= 0x1160u && cp <= 0x11A7u) || (cp >= 0xD7B0u && cp <= 0xD7C6u)) {
        return HANGUL_V;
    }
    if ((cp >= 0x11A8u && cp <= 0x11FFu) || (cp >= 0xD7CBu && cp <= 0xD7FBu)) {
        return HANGUL_T;
    }
    if (cp >= 0xAC00u && cp <= 0xD7A3u) {
        return ((cp - 0xAC00u) % 28u == 0u) ? HANGUL_LV : HANGUL_LVT;
    }
    return HANGUL_NONE;
}

// GB6-GB8: Hangul syllable sequences.
static bool hangul_joins(HangulType prev, HangulType next) {
    switch (prev) {
    case HANGUL_L:
        return next == HANGUL_L || next == HANGUL_V || next == HANGUL_LV || next == HANGUL_LVT;
    case HANGUL_LV:
    case HANGUL_V:
        return next == HANGUL_V || next == HANGUL_T;
    case HANGUL_LVT:
    case HANGUL_T:
        return next == HANGUL_T;
    case HANGUL_NONE:
        return false;
    }
    return false;
}

static bool unicode_is_control(uint32_t cp) {
    return cp < 0x20u || (cp >= 0x7Fu && cp < 0xA0u);
}

typedef enum {
    PICT_NONE,
    PICT_SEQ,       // Pictograph followed by Extend*.
    PICT_AFTER_ZWJ, // ... then a ZWJ: the next pictograph joins (GB11).
} PictState;

typedef struct {
    HangulType hangul;
    PictState pict;
    uint32_t ri_count;  // Regional indicators so far (only at the start).
} GraphemeState;

static GraphemeState grapheme_start(uint32_t cp) {
    GraphemeState st = {0};
    st.hangul = hangul_type(cp);
    st.pict = unicode_is_pictographic(cp) ? PICT_SEQ : PICT_NONE;
    st.ri_count = unicode_is_regional_indicator(cp) ? 1u : 0u;
    return st;
}

// Whether `cp` continues the current cluster (updating the state).
static bool grapheme_joins(GraphemeState *st, uint32_t cp) {
    if (unicode_is_control(cp)) {
        return false;
    }
    if (cp == CP_ZWJ) {
        st->pict = (st->pict == PICT_SEQ) ? PICT_AFTER_ZWJ : PICT_NONE;
        st->hangul = HANGUL_NONE;
        st->ri_count = 0;
        return true;
    }
    if (unicode_is_extend(cp)) {
        if (st->pict == PICT_AFTER_ZWJ) {
            st->pict = PICT_NONE;
        }
        st->hangul = HANGUL_NONE;
        st->ri_count = 0;
        return true;
    }
    if (st->pict == PICT_AFTER_ZWJ && unicode_is_pictographic(cp)) {
        st->pict = PICT_SEQ;
        return true;
    }
    if (unicode_is_regional_indicator(cp) && st->ri_count == 1u) {
        st->ri_count = 2u;  // A pair is complete; a third one starts anew.
        return true;
    }
    HangulType next = hangul_type(cp);
    if (hangul_joins(st->hangul, next)) {
        st->hangul = next;
        return true;
    }
    return false;
}

size_t unicode_next_grapheme(const char *ptr, size_t len, size_t pos) {
    uint32_t cp = 0;
    size_t n = utf8_decode(ptr, len, pos, &cp);
    if (n == 0) {
        return (pos > len) ? len : pos;
    }
    size_t end = pos + n;
    if (cp == '\r' && end < len && ptr[end] == '\n') {
        return end + 1u;
    }
    if (unicode_is_control(cp)) {
        return end;
    }
    GraphemeState st = grapheme_start(cp);
    for (;;) {
        uint32_t next = 0;
        size_t m = utf8_decode(ptr, len, end, &next);
        if (m == 0 || !grapheme_joins(&st, next)) {
            break;
        }
        end += m;
    }
    return end;
}

size_t unicode_prev_grapheme(const char *ptr, size_t len, size_t pos) {
    if (pos > len) {
        pos = len;
    }
    // Boundaries depend on what came before (regional-indicator parity), so
    // walk forward from the start. Only used for editing (<= 8 KiB).
    size_t prev = 0;
    size_t at = 0;
    while (at < pos) {
        prev = at;
        size_t next = unicode_next_grapheme(ptr, len, at);
        if (next <= at) {
            break;
        }
        at = next;
    }
    return prev;
}

typedef struct {
    uint32_t first;
    uint32_t second;
    uint32_t count;
    bool has_vs15;
    bool has_vs16;
    bool has_keycap;
    bool has_modifier;
    bool has_zwj;
} ClusterScan;

static ClusterScan cluster_scan(StrSlice cluster) {
    ClusterScan scan = {0};
    size_t pos = 0;
    while (pos < cluster.len) {
        uint32_t cp = 0;
        pos += utf8_decode(cluster.ptr, cluster.len, pos, &cp);
        if (scan.count == 0) {
            scan.first = cp;
        } else if (scan.count == 1) {
            scan.second = cp;
        }
        scan.count++;
        scan.has_vs15 |= (cp == CP_VS15);
        scan.has_vs16 |= (cp == CP_VS16);
        scan.has_keycap |= (cp == CP_KEYCAP);
        scan.has_modifier |= unicode_is_emoji_modifier(cp);
        scan.has_zwj |= (cp == CP_ZWJ);
    }
    return scan;
}

bool unicode_cluster_is_emoji(StrSlice cluster) {
    if (cluster.ptr == NULL || cluster.len == 0) {
        return false;
    }
    ClusterScan s = cluster_scan(cluster);
    if (unicode_is_regional_indicator(s.first)) {
        return s.count >= 2 && unicode_is_regional_indicator(s.second);  // A flag.
    }
    bool is_keycap_base = (s.first >= '0' && s.first <= '9') || s.first == '#' || s.first == '*';
    if (is_keycap_base) {
        return s.has_keycap;
    }
    if (!unicode_is_pictographic(s.first) || s.has_vs15) {
        return false;
    }
    return s.has_vs16 || s.has_modifier || s.has_zwj || unicode_is_emoji_presentation(s.first);
}

// ===========================================================================
// Sanitizing
// ===========================================================================

// Shared by unicode_sanitize (out != NULL) and unicode_needs_sanitize.
static size_t unicode_filter(StrSlice in, char *out, size_t cap, bool *out_changed) {
    size_t written = 0;
    size_t pos = 0;
    bool changed = false;
    while (pos < in.len) {
        size_t end = unicode_next_grapheme(in.ptr, in.len, pos);
        uint32_t kept = 0;
        uint32_t marks = 0;
        while (pos < end) {
            uint32_t cp = 0;
            size_t n = utf8_decode(in.ptr, end, pos, &cp);
            const char *src = &in.ptr[pos];
            pos += n;
            bool is_separator = (cp == 0x2028u || cp == 0x2029u);
            bool is_mark = unicode_is_mark(cp);
            bool is_dropped = unicode_is_bidi_control(cp) || kept >= UNICODE_MAX_CLUSTER_CODEPOINTS ||
                              (is_mark && marks >= UNICODE_MAX_MARKS_PER_CLUSTER);
            if (is_dropped || is_separator) {
                changed = true;
            }
            if (is_dropped) {
                continue;
            }
            if (is_separator) {
                src = "\n";
                n = 1;
            }
            if (out != NULL) {
                if (n > cap - written) {
                    *out_changed = true;
                    return written;
                }
                memcpy(&out[written], src, n);
            }
            written += n;
            kept++;
            marks += is_mark ? 1u : 0u;
        }
    }
    *out_changed = changed;
    return written;
}

size_t unicode_sanitize(StrSlice in, char *out, size_t cap) {
    if (in.ptr == NULL || out == NULL) {
        return 0;
    }
    bool changed = false;
    return unicode_filter(in, out, cap, &changed);
}

bool unicode_needs_sanitize(StrSlice in) {
    if (in.ptr == NULL) {
        return false;
    }
    bool changed = false;
    unicode_filter(in, NULL, 0, &changed);
    return changed;
}
