#include "db/search_query.h"

#include <ctype.h>
#include <string.h>

static bool sq_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool sq_eq_ci(StrSlice a, const char *lit) {
    size_t n = strlen(lit);
    if (a.len != n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (tolower((unsigned char)a.ptr[i]) != tolower((unsigned char)lit[i])) {
            return false;
        }
    }
    return true;
}

static bool sq_starts_with_ci(StrSlice s, const char *prefix, StrSlice *out_rest) {
    size_t n = strlen(prefix);
    if (s.len < n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (tolower((unsigned char)s.ptr[i]) != tolower((unsigned char)prefix[i])) {
            return false;
        }
    }
    *out_rest = str_make(s.ptr + n, s.len - n);
    return true;
}

static bool sq_parse_digits(const char *p, size_t n, int *out) {
    int v = 0;
    for (size_t i = 0; i < n; i++) {
        if (p[i] < '0' || p[i] > '9') {
            return false;
        }
        v = v * 10 + (p[i] - '0');
    }
    *out = v;
    return true;
}

static bool sq_is_leap(int y) {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

// Howard Hinnant's civil-from-days inverse: days since 1970-01-01.
static int64_t sq_days_from_civil(int y, int m, int d) {
    y -= (m <= 2) ? 1 : 0;
    int era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097LL + (int64_t)doe - 719468LL;
}

bool search_parse_date_utc_ms(StrSlice ymd, int64_t *out_ms) {
    if (ymd.ptr == NULL || ymd.len != 10u || out_ms == NULL ||
        ymd.ptr[4] != '-' || ymd.ptr[7] != '-') {
        return false;
    }
    int y = 0, m = 0, d = 0;
    if (!sq_parse_digits(ymd.ptr, 4u, &y) || !sq_parse_digits(ymd.ptr + 5u, 2u, &m) ||
        !sq_parse_digits(ymd.ptr + 8u, 2u, &d)) {
        return false;
    }
    if (y < 1970 || y > 2999 || m < 1 || m > 12) {
        return false;
    }
    static const int k_days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int max_d = k_days[m - 1] + ((m == 2 && sq_is_leap(y)) ? 1 : 0);
    if (d < 1 || d > max_d) {
        return false;
    }
    int64_t days = sq_days_from_civil(y, m, d);
    *out_ms = days * 86400000LL;
    return true;
}

static bool sq_append_fts_token(char *out, size_t cap, size_t *at, StrSlice text, bool prefix_star) {
    // Worst case: every char is '"' (doubled) + surrounding quotes + optional '*' + space + NUL.
    if (*at + 2u * text.len + 5u >= cap) {
        return false;
    }
    if (*at > 0) {
        out[(*at)++] = ' ';
    }
    out[(*at)++] = '"';
    for (size_t i = 0; i < text.len; i++) {
        if (text.ptr[i] == '"') {
            out[(*at)++] = '"';
        }
        out[(*at)++] = text.ptr[i];
    }
    out[(*at)++] = '"';
    if (prefix_star) {
        out[(*at)++] = '*';
    }
    out[*at] = '\0';
    return true;
}

static bool sq_copy_name(char dst[SEARCH_QUERY_NAME_CAP], StrSlice val, char strip_prefix) {
    if (val.len > 0 && val.ptr[0] == strip_prefix) {
        val.ptr++;
        val.len--;
    }
    if (val.len == 0 || val.len >= SEARCH_QUERY_NAME_CAP) {
        return false;
    }
    memcpy(dst, val.ptr, val.len);
    dst[val.len] = '\0';
    return true;
}

static bool sq_try_modifier(StrSlice tok, SearchQuery *out) {
    StrSlice val = {0};
    if (sq_starts_with_ci(tok, "from:", &val)) {
        if (sq_copy_name(out->from_user, val, '@')) {
            out->has_from = true;
            return true;
        }
        return false;
    }
    if (sq_starts_with_ci(tok, "in:", &val)) {
        if (sq_copy_name(out->in_channel, val, '#')) {
            out->has_in = true;
            return true;
        }
        return false;
    }
    if (sq_starts_with_ci(tok, "before:", &val)) {
        int64_t ms = 0;
        if (search_parse_date_utc_ms(val, &ms)) {
            out->has_before = true;
            out->before_ms = ms;
            return true;
        }
        return false;
    }
    if (sq_starts_with_ci(tok, "after:", &val)) {
        int64_t ms = 0;
        if (search_parse_date_utc_ms(val, &ms)) {
            out->has_after = true;
            out->after_ms = ms;
            return true;
        }
        return false;
    }
    if (sq_starts_with_ci(tok, "has:", &val)) {
        if (sq_eq_ci(val, "link")) {
            out->has_link = true;
            return true;
        }
        if (sq_eq_ci(val, "file") || sq_eq_ci(val, "attachment")) {
            out->has_file = true;
            return true;
        }
        if (sq_eq_ci(val, "reaction")) {
            out->has_reaction = true;
            return true;
        }
        return false;
    }
    if (sq_starts_with_ci(tok, "is:", &val)) {
        if (sq_eq_ci(val, "pinned") || sq_eq_ci(val, "pin")) {
            out->is_pinned = true;
            return true;
        }
        return false;
    }
    return false;
}

ErrCode search_query_parse(StrSlice raw, SearchQuery *out) {
    if (out == NULL || raw.ptr == NULL || raw.len == 0 || raw.len > SEARCH_QUERY_MAX_LEN ||
        !utf8_is_valid(raw.ptr, raw.len)) {
        return ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    out->file_kind_filter = -1;

    size_t fts_at = 0;
    size_t i = 0;
    while (i < raw.len) {
        while (i < raw.len && sq_is_space(raw.ptr[i])) {
            i++;
        }
        if (i >= raw.len) {
            break;
        }
        if (raw.ptr[i] == '"') {
            i++;
            size_t start = i;
            while (i < raw.len && raw.ptr[i] != '"') {
                i++;
            }
            StrSlice phrase = str_make(raw.ptr + start, i - start);
            if (i < raw.len && raw.ptr[i] == '"') {
                i++;
            }
            if (phrase.len > 0) {
                if (!sq_append_fts_token(out->fts_expr, sizeof(out->fts_expr), &fts_at, phrase, false)) {
                    return ERR_INVALID_ARG;
                }
                out->has_text = true;
            }
            continue;
        }
        size_t start = i;
        while (i < raw.len && !sq_is_space(raw.ptr[i])) {
            i++;
        }
        StrSlice tok = str_make(raw.ptr + start, i - start);
        if (sq_try_modifier(tok, out)) {
            continue;
        }
        // Check if this is the last unquoted token for prefix matching.
        size_t look = i;
        while (look < raw.len && sq_is_space(raw.ptr[look])) {
            look++;
        }
        bool is_last = (look >= raw.len);
        if (!sq_append_fts_token(out->fts_expr, sizeof(out->fts_expr), &fts_at, tok, is_last)) {
            return ERR_INVALID_ARG;
        }
        out->has_text = true;
    }

    bool has_any_filter = out->has_from || out->has_in || out->has_before || out->has_after ||
                          out->has_link || out->has_file || out->has_reaction || out->is_pinned;
    if (!out->has_text && !has_any_filter) {
        return ERR_INVALID_ARG;
    }
    return ERR_OK;
}
