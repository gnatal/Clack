#include "ui/model/text/snippet.h"

#include <stdio.h>
#include <string.h>

#include "core/attachment.h"
#include "core/unicode.h"

static const struct {
    const char *tag;
    const char *ext;
} SNIPPET_LANG_INFO[SNIPPET_LANG_COUNT] = {
    [SYNTAX_LANG_PLAIN] = {"plain", "txt"},
    [SYNTAX_LANG_C]     = {"c",     "c"},
    [SYNTAX_LANG_JS]    = {"js",    "js"},
    [SYNTAX_LANG_TS]    = {"ts",    "ts"},
    [SYNTAX_LANG_PY]    = {"py",    "py"},
    [SYNTAX_LANG_RS]    = {"rs",    "rs"},
    [SYNTAX_LANG_GO]    = {"go",    "go"},
    [SYNTAX_LANG_SH]    = {"sh",    "sh"},
    [SYNTAX_LANG_JSON]  = {"json",  "json"},
    [SYNTAX_LANG_SQL]   = {"sql",   "sql"},
    [SYNTAX_LANG_DIFF]  = {"diff",  "diff"},
    [SYNTAX_LANG_HTML]  = {"html",  "html"},
    [SYNTAX_LANG_CSS]   = {"css",   "css"},
};

const char *snippet_lang_tag(SyntaxLang lang) {
    uint32_t idx = (uint32_t)lang;
    return (idx < SNIPPET_LANG_COUNT) ? SNIPPET_LANG_INFO[idx].tag : "plain";
}

const char *snippet_lang_ext(SyntaxLang lang) {
    uint32_t idx = (uint32_t)lang;
    return (idx < SNIPPET_LANG_COUNT) ? SNIPPET_LANG_INFO[idx].ext : "txt";
}

uint32_t snippet_count_lines(StrSlice body) {
    if (body.ptr == NULL || body.len == 0) {
        return 0;
    }
    uint32_t lines = 1u;
    for (size_t i = 0; i < body.len; i++) {
        if (body.ptr[i] == '\n') {
            if (lines < UINT32_MAX) {
                lines++;
            }
        }
    }
    return lines;
}

ErrCode snippet_format_caption(SyntaxLang lang, uint32_t lines, StrSlice title,
                               char *out, size_t cap, size_t *out_len) {
    if (out == NULL || cap == 0 || out_len == NULL || (title.ptr == NULL && title.len > 0)) {
        return ERR_INVALID_ARG;
    }
    if (title.len > SNIPPET_MAX_TITLE_BYTES) {
        title.len = SNIPPET_MAX_TITLE_BYTES;
    }
    char clean_title[SNIPPET_MAX_TITLE_BYTES + 1];
    size_t tlen = 0;
    for (size_t i = 0; i < title.len && tlen + 1u < sizeof(clean_title); i++) {
        unsigned char c = (unsigned char)title.ptr[i];
        clean_title[tlen++] = (c < 0x20u || c == 0x7Fu) ? ' ' : (char)c;
    }
    clean_title[tlen] = '\0';
    if (tlen == 0) {
        snprintf(clean_title, sizeof(clean_title), "Untitled snippet");
    }
    uint32_t line_val = (lines == 0) ? 1u : lines;
    int n = snprintf(out, cap, "[clack-snippet:v1:%s:%u] %s",
                     snippet_lang_tag(lang), (unsigned)line_val, clean_title);
    if (n <= 0 || (size_t)n >= cap) {
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = (size_t)n;
    return ERR_OK;
}

bool snippet_parse_caption(StrSlice body, SnippetMeta *out) {
    static const char PREFIX[] = "[clack-snippet:v1:";
    size_t prefix_len = sizeof(PREFIX) - 1u;
    if (out == NULL || body.ptr == NULL || body.len <= prefix_len + 4u ||
        memcmp(body.ptr, PREFIX, prefix_len) != 0) {
        return false;
    }
    size_t pos = prefix_len;
    size_t tag_start = pos;
    while (pos < body.len && body.ptr[pos] != ':' && body.ptr[pos] != ']') {
        pos++;
    }
    if (pos == tag_start || pos >= body.len || body.ptr[pos] != ':') {
        return false;
    }
    StrSlice tag = str_make(body.ptr + tag_start, pos - tag_start);
    pos++;
    uint32_t lines = 0;
    size_t num_start = pos;
    while (pos < body.len && body.ptr[pos] >= '0' && body.ptr[pos] <= '9') {
        uint32_t d = (uint32_t)(body.ptr[pos] - '0');
        if (lines > (UINT32_MAX - d) / 10u) {
            return false;
        }
        lines = lines * 10u + d;
        pos++;
    }
    if (pos == num_start || pos >= body.len || body.ptr[pos] != ']') {
        return false;
    }
    pos++;
    if (pos < body.len && body.ptr[pos] == ' ') {
        pos++;
    }
    size_t title_len = body.len - pos;
    if (title_len > SNIPPET_MAX_TITLE_BYTES) {
        title_len = SNIPPET_MAX_TITLE_BYTES;
    }
    if (title_len > 0 && !utf8_is_valid(body.ptr + pos, title_len)) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->lang = syntax_hl_lang_from_tag(tag);
    out->line_count = (lines == 0) ? 1u : lines;
    if (title_len > 0) {
        memcpy(out->title, body.ptr + pos, title_len);
    } else {
        snprintf(out->title, sizeof(out->title), "Untitled snippet");
    }
    return true;
}

void snippet_make_filename(StrSlice title, SyntaxLang lang, char *out, size_t cap) {
    if (out == NULL || cap < 16u) {
        return;
    }
    const char *ext = snippet_lang_ext(lang);
    size_t ext_len = strlen(ext);
    size_t max_base = cap - 1u - 1u - ext_len;
    if (max_base > ATTACH_MAX_NAME_BYTES - 1u - ext_len) {
        max_base = ATTACH_MAX_NAME_BYTES - 1u - ext_len;
    }
    char base[ATTACH_MAX_NAME_BYTES + 1];
    size_t w = 0;
    for (size_t i = 0; i < title.len && w < max_base; i++) {
        unsigned char c = (unsigned char)title.ptr[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_') {
            base[w++] = (char)c;
        } else if (c == ' ' || c == '.') {
            base[w++] = '_';
        }
    }
    base[w] = '\0';
    if (w == 0) {
        snprintf(base, sizeof(base), "snippet");
    }
    snprintf(out, cap, "%s.%s", base, ext);
}

static size_t prod_append(char *out, size_t cap, size_t pos, const char *s, size_t len) {
    if (pos >= cap) {
        return pos;
    }
    size_t avail = cap - 1u - pos;
    size_t take = (len < avail) ? len : avail;
    if (take > 0) {
        memcpy(out + pos, s, take);
    }
    pos += take;
    out[pos] = '\0';
    return pos;
}

size_t prod_format_quote(StrSlice author, StrSlice body, char *out, size_t cap) {
    if (out == NULL || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    size_t pos = 0;
    if (author.len > 0) {
        pos = prod_append(out, cap, pos, "> *", 3u);
        pos = prod_append(out, cap, pos, author.ptr, author.len);
        pos = prod_append(out, cap, pos, "*:\n", 3u);
    }
    if (body.len == 0) {
        pos = prod_append(out, cap, pos, "> [attachment]\n", 15u);
        return pos;
    }
    size_t line_start = 0;
    while (line_start <= body.len) {
        const char *nl = (line_start < body.len)
                             ? memchr(body.ptr + line_start, '\n', body.len - line_start)
                             : NULL;
        size_t line_end = (nl != NULL) ? (size_t)(nl - body.ptr) : body.len;
        pos = prod_append(out, cap, pos, "> ", 2u);
        pos = prod_append(out, cap, pos, body.ptr + line_start, line_end - line_start);
        pos = prod_append(out, cap, pos, "\n", 1u);
        if (nl == NULL || line_end + 1u >= body.len) {
            break;
        }
        line_start = line_end + 1u;
    }
    return pos;
}

size_t prod_format_forward(StrSlice source_label, StrSlice author, StrSlice body,
                           StrSlice att_name, char *out, size_t cap) {
    if (out == NULL || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    size_t pos = 0;
    pos = prod_append(out, cap, pos, "> *Forwarded from ", 18u);
    pos = prod_append(out, cap, pos, author.len > 0 ? author.ptr : "unknown",
                      author.len > 0 ? author.len : 7u);
    if (source_label.len > 0) {
        pos = prod_append(out, cap, pos, " in ", 4u);
        pos = prod_append(out, cap, pos, source_label.ptr, source_label.len);
    }
    pos = prod_append(out, cap, pos, "*\n", 2u);
    if (body.len > 0) {
        pos = prod_append(out, cap, pos, body.ptr, body.len);
    }
    if (att_name.len > 0) {
        if (body.len > 0) {
            pos = prod_append(out, cap, pos, "\n", 1u);
        }
        pos = prod_append(out, cap, pos, "[Attachment: ", 13u);
        pos = prod_append(out, cap, pos, att_name.ptr, att_name.len);
        pos = prod_append(out, cap, pos, "]", 1u);
    }
    return pos;
}
