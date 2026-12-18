#ifndef CLACK_DB_SEARCH_QUERY_H
#define CLACK_DB_SEARCH_QUERY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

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
    int8_t file_kind_filter;
} SearchQuery;

ErrCode search_query_parse(StrSlice raw, SearchQuery *out);

bool search_parse_date_utc_ms(StrSlice ymd, int64_t *out_ms);

#endif
