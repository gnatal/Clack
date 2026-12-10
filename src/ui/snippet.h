#ifndef CLACK_UI_SNIPPET_H
#define CLACK_UI_SNIPPET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/syntax_hl.h"

// Pure, SDL-free snippet metadata & quote/forward formatters (Part 14B).

#define SNIPPET_MAX_TITLE_BYTES    96u
#define SNIPPET_MAX_BODY_BYTES     131072u
#define SNIPPET_COLLAPSED_LINES    8u
#define SNIPPET_EXPANDED_MAX_LINES 200u
#define SNIPPET_LANG_COUNT         13u

typedef struct {
    SyntaxLang lang;
    uint32_t line_count;
    char title[SNIPPET_MAX_TITLE_BYTES + 1];
} SnippetMeta;

const char *snippet_lang_tag(SyntaxLang lang);
const char *snippet_lang_ext(SyntaxLang lang);
uint32_t snippet_count_lines(StrSlice body);

// Encodes "[clack-snippet:v1:<tag>:<lines>] <title>" into `out`.
ErrCode snippet_format_caption(SyntaxLang lang, uint32_t lines, StrSlice title,
                               char *out, size_t cap, size_t *out_len);
// Parses the caption prefix above. Returns false if `body` is not a snippet.
bool snippet_parse_caption(StrSlice body, SnippetMeta *out);

// Produces a safe attachment filename like "my_snippet.py" or "snippet.txt".
void snippet_make_filename(StrSlice title, SyntaxLang lang, char *out, size_t cap);

// Formats a Markdown quote block ("> <author> wrote:\n> line1\n> line2\n").
size_t prod_format_quote(StrSlice author, StrSlice body, char *out, size_t cap);

// Formats an attributed forwarded message body.
size_t prod_format_forward(StrSlice source_label, StrSlice author, StrSlice body,
                           StrSlice att_name, char *out, size_t cap);

#endif
