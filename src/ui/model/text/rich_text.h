#ifndef CLACK_UI_RICH_TEXT_H
#define CLACK_UI_RICH_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/arena.h"
#include "core/err.h"
#include "core/str.h"

typedef enum {
    RICH_RUN_TEXT,
    RICH_RUN_EMOJI,
    RICH_RUN_EMOTE,
    RICH_RUN_SPACE,
    RICH_RUN_LINK,
    RICH_RUN_CODE_TOKEN,
} RichRunKind;

typedef enum {
    RICH_STYLE_NONE        = 0u,
    RICH_STYLE_BOLD        = 1u << 0,
    RICH_STYLE_ITALIC      = 1u << 1,
    RICH_STYLE_STRIKE      = 1u << 2,
    RICH_STYLE_INLINE_CODE = 1u << 3,
    RICH_STYLE_CODE_BLOCK  = 1u << 4,
    RICH_STYLE_QUOTE       = 1u << 5,
    RICH_STYLE_LIST_ITEM   = 1u << 6,
    RICH_STYLE_LINK        = 1u << 7,
    RICH_STYLE_MENTION     = 1u << 8,
    RICH_STYLE_CHANNEL_LINK = 1u << 9,
} RichStyleFlags;

typedef struct {
    RichRunKind kind;
    StrSlice text;
    StrSlice link_url;
    uint32_t style_flags;
    uint8_t syntax_kind;
    uint32_t emote_ref;
    uint32_t src_start;
    uint32_t src_len;
    float x;
    float y;
    float w;
    float line_h;
    float glyph_h;
    bool is_rtl;
} RichRun;

typedef struct {
    float x;
    float y;
    float w;
    float h;
    float copy_x;
    float copy_y;
    float copy_w;
    float copy_h;
    uint32_t code_start;
    uint32_t code_len;
    StrSlice lang_label;
    bool is_quote;
} RichBlock;

typedef struct {
    RichRun *runs;
    size_t count;
    RichBlock *blocks;
    size_t block_count;
    float width;
    float height;
    uint32_t line_count;
    bool is_jumbo;
} RichLayout;

typedef float (*RichMeasureFn)(const void *userdata, StrSlice text);
typedef bool (*RichEmoteFn)(const void *userdata, StrSlice name, uint32_t *out_ref);

typedef struct {
    RichMeasureFn measure;
    RichEmoteFn resolve_emote;
    const void *userdata;
    float line_height;
    float emoji_size;
    float jumbo_size;
    bool resolve_shortcodes;
    bool allow_jumbo;
    bool parse_markdown;
} RichStyle;

#define RICH_NO_WRAP 1.0e9f
#define RICH_CODE_HEADER_H 32.0f
#define RICH_CODE_PAD_X 12.0f
#define RICH_JUMBO_MAX_EMOJI 27u
#define RICH_MAX_SHORTCODE 32u

ErrCode rich_text_layout(StrSlice text, float max_width, const RichStyle *style, Arena *arena,
                         RichLayout *out);

float rich_text_caret_x(const RichLayout *layout, StrSlice text, size_t offset, const RichStyle *style);

void rich_text_caret_pos(const RichLayout *layout, StrSlice text, size_t offset, const RichStyle *style,
                         float *out_x, float *out_y);

const RichRun *rich_text_link_at(const RichLayout *layout, float x, float y);
const RichBlock *rich_text_code_copy_at(const RichLayout *layout, float x, float y);
bool rich_text_first_url(StrSlice text, StrSlice *out_url);
bool rich_url_is_safe_scheme(StrSlice url);
bool rich_url_is_idn_or_punycode(StrSlice url);

size_t rich_text_offset_at(const RichLayout *layout, StrSlice text, float x, float y, const RichStyle *style);

bool rich_text_run_span(const RichRun *run, StrSlice text, size_t sel_start, size_t sel_end,
                        const RichStyle *style, float *out_x0, float *out_x1);

size_t rich_text_copy_plain(StrSlice text, size_t start, size_t end, const RichStyle *style, char *out,
                            size_t cap);

#endif
