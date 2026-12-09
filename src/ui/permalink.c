#include "ui/permalink.h"

#include <string.h>

static char permalink_ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static bool permalink_is_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool permalink_has_scheme(StrSlice text) {
    size_t scheme_len = sizeof(PERMALINK_SCHEME) - 1u;
    if (text.ptr == NULL || text.len < scheme_len) {
        return false;
    }
    for (size_t i = 0; i < scheme_len; i++) {
        if (permalink_ascii_lower(text.ptr[i]) != PERMALINK_SCHEME[i]) {
            return false;
        }
    }
    return true;
}

// Parses one decimal id from text[*pos] up to the next '/' or the end.
static bool permalink_take_id(StrSlice text, size_t *pos, uint64_t *out) {
    size_t start = *pos;
    uint64_t value = 0;
    size_t i = start;
    while (i < text.len && text.ptr[i] != '/') {
        char c = text.ptr[i];
        if (c < '0' || c > '9' || i - start >= PERMALINK_MAX_ID_DIGITS) {
            return false;
        }
        uint64_t digit = (uint64_t)(c - '0');
        if (value > ((uint64_t)INT64_MAX - digit) / 10u) {
            return false;  // Would not fit the hub's signed 64-bit ids.
        }
        value = value * 10u + digit;
        i++;
    }
    size_t digits = i - start;
    if (digits == 0 || value == 0 || text.ptr[start] == '0') {
        return false;  // Empty, zero, or a leading zero (one spelling per id).
    }
    *pos = i;
    *out = value;
    return true;
}

static bool permalink_take_fingerprint(StrSlice text, size_t *pos, char out[PERMALINK_FP_HEX_CHARS + 1]) {
    if (text.len - *pos < PERMALINK_FP_HEX_CHARS) {
        return false;
    }
    for (size_t i = 0; i < PERMALINK_FP_HEX_CHARS; i++) {
        char c = text.ptr[*pos + i];
        if (!permalink_is_hex(c)) {
            return false;
        }
        out[i] = permalink_ascii_lower(c);
    }
    out[PERMALINK_FP_HEX_CHARS] = '\0';
    *pos += PERMALINK_FP_HEX_CHARS;
    return true;
}

static bool permalink_take_slash(StrSlice text, size_t *pos) {
    if (*pos >= text.len || text.ptr[*pos] != '/') {
        return false;
    }
    (*pos)++;
    return true;
}

ErrCode permalink_parse(StrSlice uri, Permalink *out) {
    if (out == NULL || (uri.ptr == NULL && uri.len != 0)) {
        return ERR_INVALID_ARG;
    }
    if (uri.len > PERMALINK_MAX_URI_BYTES || !permalink_has_scheme(uri)) {
        return ERR_MALFORMED_PACKET;
    }
    Permalink link = {0};
    size_t pos = sizeof(PERMALINK_SCHEME) - 1u;
    bool ok = permalink_take_fingerprint(uri, &pos, link.hub_fp_hex) && permalink_take_slash(uri, &pos) &&
              permalink_take_id(uri, &pos, &link.channel_id) && permalink_take_slash(uri, &pos) &&
              permalink_take_id(uri, &pos, &link.message_id);
    // Nothing may follow the message id: no '/', '?', '#', or anything else.
    if (!ok || pos != uri.len) {
        return ERR_MALFORMED_PACKET;
    }
    *out = link;
    return ERR_OK;
}

bool permalink_normalize_fingerprint(StrSlice display, char out_hex[PERMALINK_FP_HEX_CHARS + 1]) {
    if (display.ptr == NULL || out_hex == NULL) {
        return false;
    }
    size_t n = 0;
    for (size_t i = 0; i < display.len; i++) {
        char c = display.ptr[i];
        if (c == ' ') {
            continue;
        }
        if (!permalink_is_hex(c) || n >= PERMALINK_FP_HEX_CHARS) {
            return false;
        }
        out_hex[n++] = permalink_ascii_lower(c);
    }
    out_hex[n] = '\0';
    return n == PERMALINK_FP_HEX_CHARS;
}

bool permalink_matches_hub(const Permalink *link, StrSlice display) {
    char hex[PERMALINK_FP_HEX_CHARS + 1];
    if (link == NULL || !permalink_normalize_fingerprint(display, hex)) {
        return false;
    }
    return memcmp(hex, link->hub_fp_hex, PERMALINK_FP_HEX_CHARS) == 0;
}

// Appends the decimal digits of a non-zero id (at most 19).
static size_t permalink_put_id(char *out, uint64_t id) {
    char digits[PERMALINK_MAX_ID_DIGITS];
    size_t n = 0;
    while (id != 0 && n < PERMALINK_MAX_ID_DIGITS) {
        digits[n++] = (char)('0' + (char)(id % 10u));
        id /= 10u;
    }
    for (size_t i = 0; i < n; i++) {
        out[i] = digits[n - 1u - i];
    }
    return n;
}

ErrCode permalink_format(StrSlice hub_fingerprint, uint64_t channel_id, uint64_t message_id, char *out,
                         size_t cap, size_t *out_len) {
    char hex[PERMALINK_FP_HEX_CHARS + 1];
    if (out == NULL || out_len == NULL || channel_id == 0 || message_id == 0 ||
        channel_id > (uint64_t)INT64_MAX || message_id > (uint64_t)INT64_MAX ||
        !permalink_normalize_fingerprint(hub_fingerprint, hex)) {
        return ERR_INVALID_ARG;
    }
    char buf[PERMALINK_MAX_URI_BYTES + 1];
    size_t len = sizeof(PERMALINK_SCHEME) - 1u;
    memcpy(buf, PERMALINK_SCHEME, len);
    memcpy(buf + len, hex, PERMALINK_FP_HEX_CHARS);
    len += PERMALINK_FP_HEX_CHARS;
    buf[len++] = '/';
    len += permalink_put_id(buf + len, channel_id);
    buf[len++] = '/';
    len += permalink_put_id(buf + len, message_id);
    if (len + 1u > cap) {
        return ERR_BUFFER_TOO_SMALL;
    }
    memcpy(out, buf, len);
    out[len] = '\0';
    *out_len = len;
    return ERR_OK;
}
