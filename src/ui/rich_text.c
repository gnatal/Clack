#include "ui/rich_text.h"

#include <stdalign.h>
#include <string.h>

#include "core/emoji_data.h"
#include "core/unicode.h"

typedef enum {
    TOK_WORD,
    TOK_SPACE,
    TOK_NEWLINE,
    TOK_EMOJI,
    TOK_EMOTE,
} TokKind;

// A token, and after wrapping a "piece" (a token or a slice of a long word).
typedef struct {
    TokKind kind;
    uint8_t level;        // Resolved UAX #9 bidi embedding level.
    uint8_t base;         // Paragraph level (0 = LTR, 1 = RTL).
    bool is_plain_space;  // Only U+0020: safe to draw merged with words.
    bool joins_prev;      // Split from the previous token by bidi level (keep together when wrapping).
    StrSlice text;
    uint32_t emote_ref;
    uint32_t src_start;
    uint32_t src_len;
    uint32_t line;
    float w;
} Token;

typedef struct {
    Token *items;
    size_t count;
    size_t cap;
} TokVec;

typedef struct {
    float h;
    float w;
    uint8_t base;
} RtLine;

typedef struct {
    RtLine *items;
    size_t count;
    size_t cap;
} LineVec;

typedef struct {
    StrSlice text;
    float max_width;
    const RichStyle *style;
    Arena *arena;
    float space_w;
    float glyph_side;  // Emoji/emote side for this layout (inline or jumbo).
} RtCtx;

#define RT_TAB_SPACES 4.0f
#define RT_INITIAL_CAP 16u

// ===========================================================================
// Growable arrays in the arena (old blocks are simply abandoned)
// ===========================================================================

static void *rt_grow(Arena *arena, void *old, size_t count, size_t *cap, size_t elem, size_t align) {
    size_t new_cap = (*cap == 0) ? RT_INITIAL_CAP : *cap * 2u;
    if (new_cap < *cap) {
        return NULL;
    }
    void *fresh = arena_alloc_array(arena, new_cap, elem, align);
    if (fresh == NULL) {
        return NULL;
    }
    if (old != NULL && count > 0) {
        memcpy(fresh, old, count * elem);
    }
    *cap = new_cap;
    return fresh;
}

static Token *tok_push(TokVec *vec, Arena *arena) {
    if (vec->count == vec->cap) {
        Token *grown = rt_grow(arena, vec->items, vec->count, &vec->cap, sizeof(Token), alignof(Token));
        if (grown == NULL) {
            return NULL;
        }
        vec->items = grown;
    }
    Token *t = &vec->items[vec->count++];
    memset(t, 0, sizeof(*t));
    return t;
}

static RtLine *line_push(LineVec *vec, Arena *arena) {
    if (vec->count == vec->cap) {
        RtLine *grown = rt_grow(arena, vec->items, vec->count, &vec->cap, sizeof(RtLine), alignof(RtLine));
        if (grown == NULL) {
            return NULL;
        }
        vec->items = grown;
    }
    RtLine *line = &vec->items[vec->count++];
    memset(line, 0, sizeof(*line));
    return line;
}

// ===========================================================================
// Tokenizer
// ===========================================================================

static bool rt_is_name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '+' || c == '-';
}

// Length of a `:name:` starting at `pos` (which holds ':'), or 0.
static size_t rt_shortcode_len(StrSlice text, size_t pos) {
    size_t i = pos + 1;
    while (i < text.len && i - pos - 1 < RICH_MAX_SHORTCODE && rt_is_name_char(text.ptr[i])) {
        i++;
    }
    bool has_name = i > pos + 1;
    if (!has_name || i >= text.len || text.ptr[i] != ':') {
        return 0;
    }
    return i + 1 - pos;
}

// Appends `piece` to out when it fits; always counts it.
static size_t rt_copy_piece(StrSlice piece, char *out, size_t cap, size_t used) {
    if (out != NULL && piece.len <= cap && used <= cap - piece.len) {
        memcpy(out + used, piece.ptr, piece.len);
    }
    return used + piece.len;
}

// What the shortcode at `pos` displays as: an emoji (its UTF-8), a custom
// emote (its own `:name:` text), or nothing (returns 0: plain text).
static size_t rt_shortcode_display(StrSlice text, size_t pos, const RichStyle *style, StrSlice *out_piece) {
    size_t len = (style->resolve_shortcodes && text.ptr[pos] == ':') ? rt_shortcode_len(text, pos) : 0;
    if (len == 0) {
        return 0;
    }
    StrSlice name = str_make(text.ptr + pos + 1, len - 2);
    int32_t index = emoji_find(name);
    uint32_t ref = 0;
    if (index >= 0) {
        *out_piece = str_from_cstr(emoji_at((size_t)index)->utf8);
    } else if (style->resolve_emote != NULL && style->resolve_emote(style->userdata, name, &ref)) {
        *out_piece = str_make(text.ptr + pos, len);
    } else {
        return 0;
    }
    return len;
}

size_t rich_text_copy_plain(StrSlice text, size_t start, size_t end, const RichStyle *style, char *out,
                            size_t cap) {
    end = (end > text.len) ? text.len : end;
    size_t used = 0;
    size_t pos = 0;
    // Scan from the start of the body: which colons begin a shortcode
    // depends on everything before them, exactly as in the layout.
    while (pos < end) {
        StrSlice piece = {0};
        size_t len = rt_shortcode_display(text, pos, style, &piece);
        if (len == 0) {
            if (pos >= start) {
                used = rt_copy_piece(str_make(text.ptr + pos, 1), out, cap, used);
            }
            pos++;
            continue;
        }
        if (pos + len > start) {
            used = rt_copy_piece(piece, out, cap, used);
        }
        pos += len;
    }
    return used;
}

// Resolves `:name:` at pos into an emoji or emote token. Returns the bytes
// consumed, or 0 when it is not a known shortcode (then ':' is plain text).
static size_t rt_try_shortcode(const RtCtx *ctx, size_t pos, Token *out) {
    size_t len = rt_shortcode_len(ctx->text, pos);
    if (len == 0) {
        return 0;
    }
    StrSlice name = str_make(ctx->text.ptr + pos + 1, len - 2);
    int32_t index = emoji_find(name);
    if (index >= 0) {
        out->kind = TOK_EMOJI;
        out->text = str_from_cstr(emoji_at((size_t)index)->utf8);
        return len;
    }
    uint32_t ref = 0;
    const RichStyle *style = ctx->style;
    if (style->resolve_emote != NULL && style->resolve_emote(style->userdata, name, &ref)) {
        out->kind = TOK_EMOTE;
        out->text = name;
        out->emote_ref = ref;
        return len;
    }
    return 0;
}

typedef struct {
    TokVec *tokens;
    size_t word_start;
    bool has_word;
} RtTokenizer;

static ErrCode rt_flush_word(const RtCtx *ctx, RtTokenizer *tz, size_t end) {
    if (!tz->has_word) {
        return ERR_OK;
    }
    tz->has_word = false;
    Token *t = tok_push(tz->tokens, ctx->arena);
    if (t == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    t->kind = TOK_WORD;
    t->text = str_make(ctx->text.ptr + tz->word_start, end - tz->word_start);
    t->src_start = (uint32_t)tz->word_start;
    t->src_len = (uint32_t)(end - tz->word_start);
    return ERR_OK;
}

static ErrCode rt_push_simple(const RtCtx *ctx, TokVec *tokens, TokKind kind, size_t start, size_t end) {
    // Runs of whitespace become one token.
    Token *last = (tokens->count > 0) ? &tokens->items[tokens->count - 1] : NULL;
    bool is_plain = (end - start == 1) && ctx->text.ptr[start] == ' ';
    if (kind == TOK_SPACE && last != NULL && last->kind == TOK_SPACE && last->src_start + last->src_len == start) {
        last->src_len = (uint32_t)(end - last->src_start);
        last->text.len = last->src_len;
        last->is_plain_space = last->is_plain_space && is_plain;
        return ERR_OK;
    }
    Token *t = tok_push(tokens, ctx->arena);
    if (t == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    t->kind = kind;
    t->text = str_make(ctx->text.ptr + start, end - start);
    t->src_start = (uint32_t)start;
    t->src_len = (uint32_t)(end - start);
    t->is_plain_space = (kind == TOK_SPACE) && is_plain;
    return ERR_OK;
}

// Handles one cluster [pos, next). Returns the position to continue from.
static ErrCode rt_tokenize_cluster(const RtCtx *ctx, RtTokenizer *tz, size_t pos, size_t *next) {
    uint32_t cp = 0;
    utf8_decode(ctx->text.ptr, ctx->text.len, pos, &cp);
    StrSlice cluster = str_make(ctx->text.ptr + pos, *next - pos);
    ErrCode err = ERR_OK;
    if (cp == '\n' || cp == '\r') {
        err = rt_flush_word(ctx, tz, pos);
        return (err == ERR_OK) ? rt_push_simple(ctx, tz->tokens, TOK_NEWLINE, pos, *next) : err;
    }
    if (cp == ' ' || cp == '\t') {
        err = rt_flush_word(ctx, tz, pos);
        return (err == ERR_OK) ? rt_push_simple(ctx, tz->tokens, TOK_SPACE, pos, *next) : err;
    }
    Token emote = {0};
    size_t code_len = (cp == ':' && ctx->style->resolve_shortcodes) ? rt_try_shortcode(ctx, pos, &emote) : 0;
    if (code_len > 0 || unicode_cluster_is_emoji(cluster) || unicode_is_break_anywhere(cp)) {
        err = rt_flush_word(ctx, tz, pos);
        Token *t = (err == ERR_OK) ? tok_push(tz->tokens, ctx->arena) : NULL;
        if (t == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        if (code_len > 0) {
            *next = pos + code_len;
            *t = emote;
        } else {
            t->kind = unicode_is_break_anywhere(cp) ? TOK_WORD : TOK_EMOJI;
            t->text = cluster;
        }
        t->src_start = (uint32_t)pos;
        t->src_len = (uint32_t)(*next - pos);
        return ERR_OK;
    }
    if (!tz->has_word) {
        tz->has_word = true;
        tz->word_start = pos;
    }
    return ERR_OK;
}

static ErrCode rt_tokenize(const RtCtx *ctx, TokVec *tokens) {
    RtTokenizer tz = {.tokens = tokens};
    size_t pos = 0;
    while (pos < ctx->text.len) {
        size_t next = unicode_next_grapheme(ctx->text.ptr, ctx->text.len, pos);
        ErrCode err = rt_tokenize_cluster(ctx, &tz, pos, &next);
        if (err != ERR_OK) {
            return err;
        }
        pos = next;
    }
    return rt_flush_word(ctx, &tz, ctx->text.len);
}

// ===========================================================================
// Full UAX #9 character-level implicit bidi (Part 11)
// ===========================================================================

#define RT_BIDI_MAX_ITEMS     4096u
#define RT_BIDI_BRACKET_STACK 63u
#define RT_BIDI_MAX_PAIRS     256u

typedef struct {
    BidiType orig;
    BidiType type;
    uint32_t cp;
    uint32_t src_start;
    uint32_t src_len;
    size_t tok_idx;
    uint8_t level;
} BidiItem;

typedef struct {
    size_t open_idx;
    size_t close_idx;
} BidiPair;

static bool rt_token_has_rtl(const Token *t) {
    if (t->kind != TOK_WORD) {
        return false;
    }
    size_t pos = 0;
    while (pos < t->text.len) {
        uint32_t cp = 0;
        size_t n = utf8_decode(t->text.ptr, t->text.len, pos, &cp);
        if (n == 0) {
            break;
        }
        BidiType bt = unicode_bidi_type(cp);
        if (bt == BIDI_T_R || bt == BIDI_T_AL) {
            return true;
        }
        pos += n;
    }
    return false;
}

static bool rt_bidi_is_neutral(BidiType t) {
    return t == BIDI_T_ON || t == BIDI_T_WS || t == BIDI_T_S || t == BIDI_T_B;
}

// Direction an item pulls surrounding neutrals/brackets towards (N0/N1).
static BidiType rt_bidi_strong_for_neutral(BidiType t) {
    if (t == BIDI_T_L) {
        return BIDI_T_L;
    }
    if (t == BIDI_T_R || t == BIDI_T_EN || t == BIDI_T_AN) {
        return BIDI_T_R;
    }
    return BIDI_T_ON;
}

// UAX #9 N0 (BD16): resolve matching paired brackets in items[0..count).
static void rt_bidi_resolve_brackets(BidiItem *items, size_t count, BidiType e) {
    size_t stack_idx[RT_BIDI_BRACKET_STACK];
    uint32_t stack_match[RT_BIDI_BRACKET_STACK];
    size_t sp = 0;
    BidiPair pairs[RT_BIDI_MAX_PAIRS];
    size_t pair_count = 0;

    for (size_t i = 0; i < count; i++) {
        if (items[i].type != BIDI_T_ON) {
            continue;
        }
        uint32_t match = 0;
        bool is_open = false;
        if (!unicode_bidi_bracket_pair(items[i].cp, &match, &is_open)) {
            continue;
        }
        if (is_open) {
            if (sp >= RT_BIDI_BRACKET_STACK) {
                break;  // BD16 overflow rule: stop processing brackets.
            }
            stack_idx[sp] = i;
            stack_match[sp] = match;
            sp++;
        } else {
            for (size_t k = sp; k > 0; k--) {
                if (stack_match[k - 1] == items[i].cp) {
                    if (pair_count < RT_BIDI_MAX_PAIRS) {
                        pairs[pair_count++] = (BidiPair){stack_idx[k - 1], i};
                    }
                    sp = k - 1;
                    break;
                }
            }
        }
    }

    // Sort pairs by opening bracket index (BD16).
    for (size_t i = 1; i < pair_count; i++) {
        BidiPair cur = pairs[i];
        size_t j = i;
        while (j > 0 && pairs[j - 1].open_idx > cur.open_idx) {
            pairs[j] = pairs[j - 1];
            j--;
        }
        pairs[j] = cur;
    }

    BidiType opp = (e == BIDI_T_L) ? BIDI_T_R : BIDI_T_L;
    for (size_t p = 0; p < pair_count; p++) {
        size_t lo = pairs[p].open_idx;
        size_t hi = pairs[p].close_idx;
        bool has_e = false;
        bool has_opp = false;
        for (size_t k = lo + 1; k < hi; k++) {
            BidiType s = rt_bidi_strong_for_neutral(items[k].type);
            if (s == e) {
                has_e = true;
                break;
            }
            if (s == opp) {
                has_opp = true;
            }
        }
        BidiType chosen = BIDI_T_ON;
        if (has_e) {
            chosen = e;
        } else if (has_opp) {
            BidiType context = e;
            for (size_t k = lo; k > 0; k--) {
                BidiType s = rt_bidi_strong_for_neutral(items[k - 1].type);
                if (s == BIDI_T_L || s == BIDI_T_R) {
                    context = s;
                    break;
                }
            }
            chosen = (context == opp) ? opp : e;
        }
        if (chosen != BIDI_T_ON) {
            items[lo].type = chosen;
            items[hi].type = chosen;
            // N0: NSMs immediately following a resolved bracket take its type.
            for (size_t k = lo + 1; k < count && items[k].orig == BIDI_T_NSM; k++) {
                items[k].type = chosen;
            }
            for (size_t k = hi + 1; k < count && items[k].orig == BIDI_T_NSM; k++) {
                items[k].type = chosen;
            }
        }
    }
}

// Runs UAX #9 P2/P3, W1-W7, N0-N2, I1-I2 over `items[0..count)`.
static uint8_t rt_bidi_run_uax9(BidiItem *items, size_t count) {
    // P2/P3: paragraph embedding level from first strong character.
    uint8_t base = 0;
    for (size_t i = 0; i < count; i++) {
        if (items[i].type == BIDI_T_L) {
            base = 0;
            break;
        }
        if (items[i].type == BIDI_T_R || items[i].type == BIDI_T_AL) {
            base = 1;
            break;
        }
    }
    BidiType e = base ? BIDI_T_R : BIDI_T_L;

    // W1: NSM takes preceding type (or sos).
    BidiType prev = e;
    for (size_t i = 0; i < count; i++) {
        if (items[i].type == BIDI_T_NSM) {
            items[i].type = prev;
        } else {
            prev = items[i].type;
        }
    }

    // W2: EN -> AN when previous strong type is AL.
    BidiType last_strong = e;
    for (size_t i = 0; i < count; i++) {
        BidiType t = items[i].type;
        if (t == BIDI_T_L || t == BIDI_T_R || t == BIDI_T_AL) {
            last_strong = t;
        } else if (t == BIDI_T_EN && last_strong == BIDI_T_AL) {
            items[i].type = BIDI_T_AN;
        }
    }

    // W3: AL -> R.
    for (size_t i = 0; i < count; i++) {
        if (items[i].type == BIDI_T_AL) {
            items[i].type = BIDI_T_R;
        }
    }

    // W4: single ES between EN, or single CS between EN or AN.
    for (size_t i = 1; i + 1 < count; i++) {
        BidiType t = items[i].type;
        BidiType before = items[i - 1].type;
        BidiType after = items[i + 1].type;
        if (t == BIDI_T_ES && before == BIDI_T_EN && after == BIDI_T_EN) {
            items[i].type = BIDI_T_EN;
        } else if (t == BIDI_T_CS && ((before == BIDI_T_EN && after == BIDI_T_EN) ||
                                      (before == BIDI_T_AN && after == BIDI_T_AN))) {
            items[i].type = before;
        }
    }

    // W5: ET sequences adjacent to EN become EN.
    for (size_t i = 0; i < count; ) {
        if (items[i].type != BIDI_T_ET) {
            i++;
            continue;
        }
        size_t j = i;
        while (j < count && items[j].type == BIDI_T_ET) {
            j++;
        }
        bool adj_en = (i > 0 && items[i - 1].type == BIDI_T_EN) ||
                      (j < count && items[j].type == BIDI_T_EN);
        if (adj_en) {
            for (size_t k = i; k < j; k++) {
                items[k].type = BIDI_T_EN;
            }
        }
        i = j;
    }

    // W6: remaining ES, ET, CS become ON.
    for (size_t i = 0; i < count; i++) {
        if (items[i].type == BIDI_T_ES || items[i].type == BIDI_T_ET || items[i].type == BIDI_T_CS) {
            items[i].type = BIDI_T_ON;
        }
    }

    // W7: EN -> L when previous strong type is L.
    last_strong = e;
    for (size_t i = 0; i < count; i++) {
        BidiType t = items[i].type;
        if (t == BIDI_T_L || t == BIDI_T_R) {
            last_strong = t;
        } else if (t == BIDI_T_EN && last_strong == BIDI_T_L) {
            items[i].type = BIDI_T_L;
        }
    }

    // N0: paired brackets (BD16).
    rt_bidi_resolve_brackets(items, count, e);

    // N1/N2: resolve neutral runs.
    for (size_t i = 0; i < count; ) {
        if (!rt_bidi_is_neutral(items[i].type)) {
            i++;
            continue;
        }
        size_t j = i;
        while (j < count && rt_bidi_is_neutral(items[j].type)) {
            j++;
        }
        BidiType before = (i > 0) ? rt_bidi_strong_for_neutral(items[i - 1].type) : e;
        BidiType after = (j < count) ? rt_bidi_strong_for_neutral(items[j].type) : e;
        BidiType chosen = (before == after && (before == BIDI_T_L || before == BIDI_T_R)) ? before : e;
        for (size_t k = i; k < j; k++) {
            items[k].type = chosen;
        }
        i = j;
    }

    // I1/I2: compute final embedding levels.
    for (size_t i = 0; i < count; i++) {
        BidiType t = items[i].type;
        if (base == 0) {
            if (t == BIDI_T_R) {
                items[i].level = 1u;
            } else if (t == BIDI_T_AN || t == BIDI_T_EN) {
                items[i].level = 2u;
            } else {
                items[i].level = 0u;
            }
        } else {
            items[i].level = (t == BIDI_T_R) ? 1u : 2u;
        }
    }
    return base;
}

// UAX #9 L4: mirror paired brackets in an odd-level (RTL) run into an arena
// display string, leaving `src_start`/`src_len` unchanged for copy/selection.
static StrSlice rt_bidi_mirror_rtl(const RtCtx *ctx, StrSlice text) {
    bool needs_mirror = false;
    size_t pos = 0;
    while (pos < text.len) {
        uint32_t cp = 0;
        size_t n = utf8_decode(text.ptr, text.len, pos, &cp);
        if (n == 0) {
            break;
        }
        if (unicode_bidi_mirror(cp) != 0u) {
            needs_mirror = true;
            break;
        }
        pos += n;
    }
    if (!needs_mirror) {
        return text;
    }
    // Every mirrored glyph in unicode_bidi_mirror has the same UTF-8 length as
    // its partner, so `text.len` bytes always suffice.
    char *buf = arena_alloc(ctx->arena, text.len + 1u, 1);
    if (buf == NULL) {
        return text;
    }
    size_t out_len = 0;
    pos = 0;
    while (pos < text.len) {
        uint32_t cp = 0;
        size_t n = utf8_decode(text.ptr, text.len, pos, &cp);
        if (n == 0) {
            break;
        }
        uint32_t m = unicode_bidi_mirror(cp);
        if (m != 0u) {
            char tmp[4];
            size_t mn = utf8_encode(m, tmp);
            if (out_len + mn <= text.len) {
                memcpy(buf + out_len, tmp, mn);
                out_len += mn;
            }
        } else if (out_len + n <= text.len) {
            memcpy(buf + out_len, text.ptr + pos, n);
            out_len += n;
        }
        pos += n;
    }
    buf[out_len] = '\0';
    return str_make(buf, out_len);
}

static ErrCode rt_resolve_paragraph_uax9(const RtCtx *ctx, const Token *tokens, size_t first,
                                         size_t end, TokVec *out) {
    bool has_rtl = false;
    for (size_t i = first; i < end; i++) {
        if (rt_token_has_rtl(&tokens[i])) {
            has_rtl = true;
            break;
        }
    }
    if (!has_rtl) {
        for (size_t i = first; i < end; i++) {
            Token *dst = tok_push(out, ctx->arena);
            if (dst == NULL) {
                return ERR_OUT_OF_MEMORY;
            }
            *dst = tokens[i];
            dst->base = 0;
            dst->level = 0;
        }
        return ERR_OK;
    }

    // Count items for this paragraph (grapheme clusters in words + 1 per non-word).
    size_t item_count = 0;
    for (size_t i = first; i < end && item_count < RT_BIDI_MAX_ITEMS; i++) {
        if (tokens[i].kind != TOK_WORD) {
            item_count++;
            continue;
        }
        size_t pos = 0;
        while (pos < tokens[i].text.len && item_count < RT_BIDI_MAX_ITEMS) {
            size_t next = unicode_next_grapheme(tokens[i].text.ptr, tokens[i].text.len, pos);
            pos = (next > pos) ? next : (pos + 1u);
            item_count++;
        }
    }
    BidiItem *items = arena_alloc_array(ctx->arena, (item_count > 0) ? item_count : 1u,
                                        sizeof(BidiItem), alignof(BidiItem));
    if (items == NULL) {
        return ERR_OUT_OF_MEMORY;
    }

    size_t idx = 0;
    for (size_t i = first; i < end && idx < item_count; i++) {
        const Token *t = &tokens[i];
        if (t->kind != TOK_WORD) {
            BidiType bt = BIDI_T_ON;
            if (t->kind == TOK_SPACE) {
                bt = (t->text.len > 0 && t->text.ptr[0] == '\t') ? BIDI_T_S : BIDI_T_WS;
            }
            items[idx++] = (BidiItem){
                .orig = bt,
                .type = bt,
                .cp = 0,
                .src_start = t->src_start,
                .src_len = t->src_len,
                .tok_idx = i,
            };
            continue;
        }
        size_t pos = 0;
        while (pos < t->text.len && idx < item_count) {
            size_t next = unicode_next_grapheme(t->text.ptr, t->text.len, pos);
            if (next <= pos) {
                break;
            }
            uint32_t cp = 0;
            utf8_decode(t->text.ptr, t->text.len, pos, &cp);
            BidiType bt = unicode_bidi_type(cp);
            items[idx++] = (BidiItem){
                .orig = bt,
                .type = bt,
                .cp = cp,
                .src_start = t->src_start + (uint32_t)pos,
                .src_len = (uint32_t)(next - pos),
                .tok_idx = i,
            };
            pos = next;
        }
    }

    uint8_t base = rt_bidi_run_uax9(items, idx);

    // Emit tokens, splitting TOK_WORD whenever the resolved bidi level changes.
    size_t k = 0;
    for (size_t i = first; i < end; i++) {
        const Token *orig = &tokens[i];
        if (k >= idx || items[k].tok_idx != i) {
            Token *dst = tok_push(out, ctx->arena);
            if (dst == NULL) {
                return ERR_OUT_OF_MEMORY;
            }
            *dst = *orig;
            dst->base = base;
            dst->level = base;
            continue;
        }
        if (orig->kind != TOK_WORD) {
            Token *dst = tok_push(out, ctx->arena);
            if (dst == NULL) {
                return ERR_OUT_OF_MEMORY;
            }
            *dst = *orig;
            dst->base = base;
            dst->level = items[k].level;
            k++;
            continue;
        }
        bool is_first_piece = true;
        while (k < idx && items[k].tok_idx == i) {
            uint8_t lvl = items[k].level;
            uint32_t run_start = items[k].src_start;
            uint32_t run_end = run_start + items[k].src_len;
            k++;
            while (k < idx && items[k].tok_idx == i && items[k].level == lvl) {
                run_end = items[k].src_start + items[k].src_len;
                k++;
            }
            Token *dst = tok_push(out, ctx->arena);
            if (dst == NULL) {
                return ERR_OUT_OF_MEMORY;
            }
            *dst = *orig;
            dst->base = base;
            dst->level = lvl;
            dst->joins_prev = !is_first_piece;
            dst->src_start = run_start;
            dst->src_len = run_end - run_start;
            StrSlice raw = str_make(ctx->text.ptr + run_start, run_end - run_start);
            dst->text = (lvl & 1u) ? rt_bidi_mirror_rtl(ctx, raw) : raw;
            is_first_piece = false;
        }
    }
    return ERR_OK;
}

static ErrCode rt_resolve_bidi(const RtCtx *ctx, const TokVec *in, TokVec *out) {
    size_t first = 0;
    for (size_t i = 0; i <= in->count; i++) {
        bool is_break = (i == in->count) || in->items[i].kind == TOK_NEWLINE;
        if (!is_break) {
            continue;
        }
        ErrCode err = rt_resolve_paragraph_uax9(ctx, in->items, first, i, out);
        if (err != ERR_OK) {
            return err;
        }
        if (i < in->count) {
            Token *nl = tok_push(out, ctx->arena);
            if (nl == NULL) {
                return ERR_OUT_OF_MEMORY;
            }
            *nl = in->items[i];
        }
        first = i + 1;
    }
    return ERR_OK;
}

// ===========================================================================
// Measuring and jumbo detection
// ===========================================================================

static float rt_space_width(const RtCtx *ctx, StrSlice text) {
    float w = 0.0f;
    for (size_t i = 0; i < text.len; i++) {
        w += (text.ptr[i] == '\t') ? ctx->space_w * RT_TAB_SPACES : ctx->space_w;
    }
    return w;
}

static void rt_measure_tokens(const RtCtx *ctx, TokVec *tokens) {
    const RichStyle *style = ctx->style;
    for (size_t i = 0; i < tokens->count; i++) {
        Token *t = &tokens->items[i];
        switch (t->kind) {
        case TOK_WORD:    t->w = style->measure(style->userdata, t->text); break;
        case TOK_SPACE:   t->w = rt_space_width(ctx, t->text); break;
        case TOK_NEWLINE: t->w = 0.0f; break;
        case TOK_EMOJI:
        case TOK_EMOTE:   t->w = ctx->glyph_side * 1.125f; break;  // A little air between glyphs.
        }
    }
}

static bool rt_is_jumbo(const RichStyle *style, const TokVec *tokens) {
    if (!style->allow_jumbo) {
        return false;
    }
    size_t glyphs = 0;
    for (size_t i = 0; i < tokens->count; i++) {
        TokKind kind = tokens->items[i].kind;
        if (kind == TOK_WORD) {
            return false;
        }
        if (kind == TOK_EMOJI || kind == TOK_EMOTE) {
            glyphs++;
        }
    }
    return glyphs > 0 && glyphs <= RICH_JUMBO_MAX_EMOJI;
}

// ===========================================================================
// Wrapping
// ===========================================================================

typedef struct {
    TokVec pieces;
    LineVec lines;
    float x;            // Width used on the current line.
    bool is_soft_wrap;  // The current line began with a wrap, not a newline.
} RtWrap;

static ErrCode rt_new_line(const RtCtx *ctx, RtWrap *wrap, uint8_t base, bool is_soft) {
    RtLine *line = line_push(&wrap->lines, ctx->arena);
    if (line == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    line->h = ctx->style->line_height;
    line->base = base;
    wrap->x = 0.0f;
    wrap->is_soft_wrap = is_soft;
    return ERR_OK;
}

static ErrCode rt_place(const RtCtx *ctx, RtWrap *wrap, const Token *piece) {
    Token *t = tok_push(&wrap->pieces, ctx->arena);
    if (t == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    *t = *piece;
    t->line = (uint32_t)(wrap->lines.count - 1);
    wrap->x += piece->w;
    if (piece->kind == TOK_EMOJI || piece->kind == TOK_EMOTE) {
        RtLine *line = &wrap->lines.items[t->line];
        line->h = (ctx->glyph_side > line->h) ? ctx->glyph_side : line->h;
    }
    return ERR_OK;
}

// Longest prefix of `word` (in whole grapheme clusters, at least one) that
// fits in `avail`. Binary search over the cluster boundaries.
static size_t rt_fit_prefix(const RtCtx *ctx, StrSlice word, float avail) {
    size_t n = 0;
    for (size_t p = 0; p < word.len; p = unicode_next_grapheme(word.ptr, word.len, p)) {
        n++;
    }
    size_t *bounds = arena_alloc_array(ctx->arena, n + 1, sizeof(size_t), alignof(size_t));
    if (bounds == NULL) {
        return unicode_next_grapheme(word.ptr, word.len, 0);
    }
    size_t k = 0;
    for (size_t p = 0; p < word.len; p = unicode_next_grapheme(word.ptr, word.len, p)) {
        bounds[k++] = unicode_next_grapheme(word.ptr, word.len, p);
    }
    size_t lo = 0;  // bounds[lo] always fits (one cluster is forced).
    size_t hi = n - 1;
    while (lo < hi) {
        size_t mid = lo + (hi - lo + 1) / 2;
        float w = ctx->style->measure(ctx->style->userdata, str_make(word.ptr, bounds[mid]));
        if (w <= avail) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    return bounds[lo];
}

// A word wider than a whole line: emit slices that each fill a line.
static ErrCode rt_place_split(const RtCtx *ctx, RtWrap *wrap, const Token *word) {
    Token rest = *word;
    while (rest.text.len > 0) {
        if (wrap->x > 0.0f && rest.w > ctx->max_width - wrap->x) {
            ErrCode err = rt_new_line(ctx, wrap, word->base, true);
            if (err != ERR_OK) {
                return err;
            }
        }
        if (rest.w <= ctx->max_width - wrap->x) {
            return rt_place(ctx, wrap, &rest);
        }
        size_t cut = rt_fit_prefix(ctx, rest.text, ctx->max_width - wrap->x);
        Token head = rest;
        head.text.len = cut;
        head.src_len = (uint32_t)cut;
        head.w = ctx->style->measure(ctx->style->userdata, head.text);
        ErrCode err = rt_place(ctx, wrap, &head);
        if (err != ERR_OK) {
            return err;
        }
        rest.text = str_make(rest.text.ptr + cut, rest.text.len - cut);
        rest.src_start += (uint32_t)cut;
        rest.src_len -= (uint32_t)cut;
        rest.w = ctx->style->measure(ctx->style->userdata, rest.text);
    }
    return ERR_OK;
}

static ErrCode rt_wrap_token(const RtCtx *ctx, RtWrap *wrap, const Token *t) {
    switch (t->kind) {
    case TOK_NEWLINE:
        return rt_new_line(ctx, wrap, t->base, false);
    case TOK_SPACE:
        // Spaces may hang past the edge; they are dropped after a soft wrap.
        if (wrap->is_soft_wrap && wrap->x == 0.0f) {
            return ERR_OK;
        }
        return rt_place(ctx, wrap, t);
    case TOK_WORD:
    case TOK_EMOJI:
    case TOK_EMOTE:
        break;
    }
    if (wrap->x > 0.0f && wrap->x + t->w > ctx->max_width) {
        ErrCode err = rt_new_line(ctx, wrap, t->base, true);
        if (err != ERR_OK) {
            return err;
        }
    }
    if (t->kind == TOK_WORD && t->w > ctx->max_width) {
        return rt_place_split(ctx, wrap, t);
    }
    return rt_place(ctx, wrap, t);
}

static ErrCode rt_wrap(const RtCtx *ctx, const TokVec *tokens, RtWrap *wrap) {
    // The first line takes the first paragraph's direction.
    uint8_t base = (tokens->count > 0) ? tokens->items[0].base : 0u;
    ErrCode err = rt_new_line(ctx, wrap, base, false);
    for (size_t i = 0; i < tokens->count && err == ERR_OK; i++) {
        const Token *t = &tokens->items[i];
        if (t->kind == TOK_NEWLINE) {
            // The new line belongs to the paragraph after the newline.
            uint8_t next_base = (i + 1 < tokens->count) ? tokens->items[i + 1].base : 0u;
            err = rt_new_line(ctx, wrap, next_base, false);
            continue;
        }
        // Keep bidi-split pieces of one word together on a line when they fit.
        if (t->kind == TOK_WORD && !t->joins_prev && wrap->x > 0.0f) {
            float group_w = t->w;
            for (size_t j = i + 1; j < tokens->count && tokens->items[j].joins_prev; j++) {
                group_w += tokens->items[j].w;
            }
            if (group_w <= ctx->max_width && wrap->x + group_w > ctx->max_width) {
                err = rt_new_line(ctx, wrap, t->base, true);
                if (err != ERR_OK) {
                    break;
                }
            }
        }
        err = rt_wrap_token(ctx, wrap, t);
    }
    return err;
}

// ===========================================================================
// Visual order and runs
// ===========================================================================

static void rt_reverse(size_t *order, size_t first, size_t end) {
    while (first + 1 < end) {
        size_t tmp = order[first];
        order[first] = order[end - 1];
        order[end - 1] = tmp;
        first++;
        end--;
    }
}

// L1 + L2 for pieces [first, end) of one line: fills order[] with indices.
static void rt_reorder_line(Token *pieces, size_t first, size_t end, size_t *order) {
    size_t n = end - first;
    for (size_t i = end; i > first && pieces[i - 1].kind == TOK_SPACE; i--) {
        pieces[i - 1].level = pieces[i - 1].base;  // L1: trailing spaces.
    }
    uint8_t max_level = 0;
    uint8_t min_odd = UINT8_MAX;
    for (size_t i = 0; i < n; i++) {
        order[i] = first + i;
        uint8_t lvl = pieces[first + i].level;
        max_level = (lvl > max_level) ? lvl : max_level;
        if ((lvl & 1u) && lvl < min_odd) {
            min_odd = lvl;
        }
    }
    for (uint8_t lvl = max_level; lvl >= min_odd && lvl > 0; lvl--) {
        size_t i = 0;
        while (i < n) {
            if (pieces[order[i]].level < lvl) {
                i++;
                continue;
            }
            size_t run_end = i;
            while (run_end < n && pieces[order[run_end]].level >= lvl) {
                run_end++;
            }
            rt_reverse(order, i, run_end);
            i = run_end;
        }
    }
}

static RichRunKind rt_run_kind(TokKind kind) {
    switch (kind) {
    case TOK_EMOJI:   return RICH_RUN_EMOJI;
    case TOK_EMOTE:   return RICH_RUN_EMOTE;
    case TOK_SPACE:   return RICH_RUN_SPACE;
    case TOK_WORD:
    case TOK_NEWLINE: return RICH_RUN_TEXT;
    }
    return RICH_RUN_TEXT;
}

// Left-to-right words and plain spaces adjacent in the source draw as one
// string: fewer draw calls and shaped-text cache entries.
static bool rt_can_merge(const RichRun *run, const Token *piece) {
    bool is_textlike = piece->kind == TOK_WORD || (piece->kind == TOK_SPACE && piece->is_plain_space);
    bool run_is_textlike = run->kind == RICH_RUN_TEXT || run->kind == RICH_RUN_SPACE;
    if (run_is_textlike && memchr(run->text.ptr, '\t', run->text.len) != NULL) {
        return false;  // Tabs are not drawable glyphs: keep them out of text runs.
    }
    return is_textlike && run_is_textlike && !run->is_rtl && (piece->level & 1u) == 0 &&
           run->src_start + run->src_len == piece->src_start && run->text.ptr + run->text.len == piece->text.ptr;
}

static void rt_append_run(RichLayout *out, const Token *piece, float x, float y, float line_h, float glyph_side) {
    if (out->count > 0) {
        RichRun *last = &out->runs[out->count - 1];
        if (last->y == y && rt_can_merge(last, piece)) {
            last->text.len += piece->text.len;
            last->src_len += piece->src_len;
            last->w += piece->w;
            last->kind = (piece->kind == TOK_WORD) ? RICH_RUN_TEXT : last->kind;
            return;
        }
    }
    RichRun *run = &out->runs[out->count++];
    bool is_glyph = piece->kind == TOK_EMOJI || piece->kind == TOK_EMOTE;
    bool is_plain_space = piece->kind == TOK_SPACE && piece->is_plain_space;
    *run = (RichRun){
        .kind = rt_run_kind(piece->kind),
        .text = piece->text,
        .emote_ref = piece->emote_ref,
        .src_start = piece->src_start,
        .src_len = piece->src_len,
        .x = x,
        .y = y,
        .w = piece->w,
        .line_h = line_h,
        .glyph_h = is_glyph ? glyph_side : 0.0f,
        .is_rtl = (piece->level & 1u) != 0,
    };
    if (is_plain_space && !run->is_rtl) {
        run->kind = RICH_RUN_SPACE;  // May still become TEXT when a word merges in.
    }
}

static ErrCode rt_emit_runs(const RtCtx *ctx, RtWrap *wrap, RichLayout *out) {
    size_t n = wrap->pieces.count;
    out->runs = arena_alloc_array(ctx->arena, (n > 0) ? n : 1u, sizeof(RichRun), alignof(RichRun));
    size_t *order = arena_alloc_array(ctx->arena, (n > 0) ? n : 1u, sizeof(size_t), alignof(size_t));
    if (out->runs == NULL || order == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    Token *pieces = wrap->pieces.items;
    float y = 0.0f;
    size_t first = 0;
    bool is_bounded = ctx->max_width < RICH_NO_WRAP;
    for (size_t li = 0; li < wrap->lines.count; li++) {
        RtLine *line = &wrap->lines.items[li];
        size_t end = first;
        while (end < n && pieces[end].line == li) {
            line->w += pieces[end].w;
            end++;
        }
        rt_reorder_line(pieces, first, end, order);
        float x = (line->base && is_bounded && line->w < ctx->max_width) ? ctx->max_width - line->w : 0.0f;
        for (size_t k = 0; k < end - first; k++) {
            const Token *piece = &pieces[order[k]];
            rt_append_run(out, piece, x, y, line->h, ctx->glyph_side);
            x += piece->w;
        }
        out->width = (line->w > out->width) ? line->w : out->width;
        if (line->base && is_bounded) {
            out->width = ctx->max_width;  // Right-aligned lines span the box.
        }
        y += line->h;
        first = end;
    }
    out->height = y;
    out->line_count = (uint32_t)wrap->lines.count;
    return ERR_OK;
}

// ===========================================================================
// Public API
// ===========================================================================

ErrCode rich_text_layout(StrSlice text, float max_width, const RichStyle *style, Arena *arena,
                         RichLayout *out) {
    if (style == NULL || style->measure == NULL || arena == NULL || out == NULL || text.len > UINT32_MAX ||
        (text.ptr == NULL && text.len > 0) || !(max_width > 0.0f)) {
        return ERR_INVALID_ARG;
    }
    *out = (RichLayout){0};
    RtCtx ctx = {.text = text, .max_width = max_width, .style = style, .arena = arena};
    ctx.space_w = style->measure(style->userdata, str_from_cstr(" "));
    TokVec tokens = {0};
    ErrCode err = rt_tokenize(&ctx, &tokens);
    if (err != ERR_OK) {
        return err;
    }
    out->is_jumbo = rt_is_jumbo(style, &tokens);
    ctx.glyph_side = out->is_jumbo ? style->jumbo_size : style->emoji_size;
    TokVec resolved = {0};
    err = rt_resolve_bidi(&ctx, &tokens, &resolved);
    if (err != ERR_OK) {
        return err;
    }
    rt_measure_tokens(&ctx, &resolved);
    RtWrap wrap = {0};
    err = rt_wrap(&ctx, &resolved, &wrap);
    if (err != ERR_OK) {
        return err;
    }
    return rt_emit_runs(&ctx, &wrap, out);
}

static float rt_caret_in_run(const RichRun *run, StrSlice text, size_t offset, const RichStyle *style) {
    size_t into = offset - run->src_start;
    float prefix = 0.0f;
    if (into >= run->src_len) {
        prefix = run->w;
    } else if (into > 0 && (run->kind == RICH_RUN_TEXT || run->kind == RICH_RUN_SPACE)) {
        prefix = style->measure(style->userdata, str_make(text.ptr + run->src_start, into));
    }
    return run->is_rtl ? run->x + run->w - prefix : run->x + prefix;
}

float rich_text_caret_x(const RichLayout *layout, StrSlice text, size_t offset, const RichStyle *style) {
    if (layout == NULL || style == NULL || style->measure == NULL || layout->count == 0) {
        return 0.0f;
    }
    const RichRun *at_end = NULL;
    for (size_t i = 0; i < layout->count; i++) {
        const RichRun *run = &layout->runs[i];
        size_t start = run->src_start;
        size_t end = start + run->src_len;
        if (offset >= start && offset < end) {
            return rt_caret_in_run(run, text, offset, style);
        }
        if (offset == end) {
            at_end = run;  // Caret right after this run's last character.
        }
    }
    if (at_end != NULL) {
        return rt_caret_in_run(at_end, text, offset, style);
    }
    return layout->width;
}

// ===========================================================================
// Selection
// ===========================================================================

// Visual x of the boundary `into` bytes into a run.
static float rt_boundary_x(const RichRun *run, StrSlice text, size_t into, const RichStyle *style) {
    float prefix = 0.0f;
    if (into >= run->src_len) {
        prefix = run->w;
    } else if (into > 0 && run->kind == RICH_RUN_TEXT) {
        prefix = style->measure(style->userdata, str_make(text.ptr + run->src_start, into));
    } else if (into > 0) {
        prefix = run->w;  // Emoji, emotes and spaces are one unit.
    }
    return run->is_rtl ? run->x + run->w - prefix : run->x + prefix;
}

// Nearest grapheme boundary inside a text run. A run is at most one line,
// so a linear scan (one measurement per cluster) is cheap enough for
// pointer events.
static size_t rt_offset_in_text_run(const RichRun *run, StrSlice text, float x, const RichStyle *style) {
    StrSlice src = str_make(text.ptr + run->src_start, run->src_len);
    size_t best = 0;
    float best_dist = -1.0f;
    size_t into = 0;
    for (;;) {
        float bx = rt_boundary_x(run, text, into, style);
        float dist = (bx > x) ? bx - x : x - bx;
        if (best_dist < 0.0f || dist < best_dist) {
            best = into;
            best_dist = dist;
        }
        if (into >= src.len) {
            break;
        }
        into = unicode_next_grapheme(src.ptr, src.len, into);
    }
    return run->src_start + best;
}

static size_t rt_offset_in_run(const RichRun *run, StrSlice text, float x, const RichStyle *style) {
    if (run->kind == RICH_RUN_TEXT && run->src_len > 0) {
        return rt_offset_in_text_run(run, text, x, style);
    }
    bool is_left_half = x < run->x + run->w / 2.0f;
    bool is_before = (is_left_half != run->is_rtl);
    return run->src_start + (is_before ? 0u : run->src_len);
}

size_t rich_text_offset_at(const RichLayout *layout, StrSlice text, float x, float y, const RichStyle *style) {
    if (layout == NULL || style == NULL || style->measure == NULL || layout->count == 0) {
        return 0;
    }
    if (y < layout->runs[0].y) {
        return 0;
    }
    const RichRun *best = NULL;
    float best_dist = 0.0f;
    for (size_t i = 0; i < layout->count; i++) {
        const RichRun *run = &layout->runs[i];
        if (y < run->y || y >= run->y + run->line_h) {
            continue;  // Another line.
        }
        float dist = (x < run->x) ? run->x - x : ((x > run->x + run->w) ? x - (run->x + run->w) : 0.0f);
        if (best == NULL || dist < best_dist) {
            best = run;
            best_dist = dist;
        }
    }
    if (best == NULL) {
        return text.len;  // Below the last line.
    }
    float clamped = (x < best->x) ? best->x : ((x > best->x + best->w) ? best->x + best->w : x);
    size_t offset = rt_offset_in_run(best, text, clamped, style);
    return (offset > text.len) ? text.len : offset;
}

bool rich_text_run_span(const RichRun *run, StrSlice text, size_t sel_start, size_t sel_end,
                        const RichStyle *style, float *out_x0, float *out_x1) {
    size_t start = run->src_start;
    size_t end = start + run->src_len;
    size_t a = (sel_start > start) ? sel_start : start;
    size_t b = (sel_end < end) ? sel_end : end;
    if (a >= b || style == NULL || style->measure == NULL) {
        return false;
    }
    float xa = rt_boundary_x(run, text, a - start, style);
    float xb = rt_boundary_x(run, text, b - start, style);
    if (run->kind != RICH_RUN_TEXT) {
        xa = run->x;  // Units are selected whole.
        xb = run->x + run->w;
    }
    *out_x0 = (xa < xb) ? xa : xb;
    *out_x1 = (xa < xb) ? xb : xa;
    return true;
}
