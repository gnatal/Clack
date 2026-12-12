#ifndef CLACK_DB_SEARCH_QUERY_H
#define CLACK_DB_SEARCH_QUERY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Structured search query parser (Part 18).
//
// Supports Slack-style modifiers combined with free text and quoted phrases:
//   from:@alice       filter by author name (leading '@' optional)
//   in:#dev           filter by channel name (leading '#' optional)
//   before:YYYY-MM-DD messages sent strictly before 00:00:00 UTC on date
//   after:YYYY-MM-DD  messages sent at or after 00:00:00 UTC on date
//   has:link          body contains http:// or https://
//   has:file          message carries an attachment
//   has:reaction      message has at least one active reaction
//   is:pinned         message is pinned in its channel
//   "exact phrase"    exact FTS5 phrase match
//
// All user text is quoted/escaped into `fts_expr` so no FTS5 operator
// injection (AND, OR, NOT, NEAR, col:) is possible.

#define SEARCH_QUERY_MAX_LEN      256u
#define SEARCH_QUERY_NAME_CAP     64u
#define SEARCH_QUERY_FTS_EXPR_CAP (4u * SEARCH_QUERY_MAX_LEN + 32u)

typedef enum {
    SEARCH_SORT_RELEVANCE = 0,
    SEARCH_SORT_RECENT    = 1,
} SearchSort;

typedef enum {
    SEARCH_TAB_MESSAGES = 0,
    SEARCH_TAB_FILES    = 1,
    SEARCH_TAB_CHANNELS = 2,
    SEARCH_TAB_PEOPLE   = 3,
} SearchTab;

typedef struct {
    bool has_from;
    char from_user[SEARCH_QUERY_NAME_CAP];
    bool has_in;
    char in_channel[SEARCH_QUERY_NAME_CAP];
    bool has_before;
    int64_t before_ms;
    bool has_after;
    int64_t after_ms;
    bool has_link;
    bool has_file;
    bool has_reaction;
    bool is_pinned;
    bool has_text;
    char fts_expr[SEARCH_QUERY_FTS_EXPR_CAP];
    SearchSort sort;
    int8_t file_kind_filter;  // -1 = any; 0..3 = AttachKind.
} SearchQuery;

// Parses `raw` into `*out` (zero-initialized first; `file_kind_filter` = -1).
// Returns ERR_INVALID_ARG when `raw` is empty, invalid UTF-8, > SEARCH_QUERY_MAX_LEN,
// or produces neither a text term nor a modifier.
ErrCode search_query_parse(StrSlice raw, SearchQuery *out);

// Converts a validated "YYYY-MM-DD" slice into UTC midnight epoch ms.
bool search_parse_date_utc_ms(StrSlice ymd, int64_t *out_ms);

#endif
