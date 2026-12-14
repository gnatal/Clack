#include "media/captions.h"

#include <string.h>

#include "core/unicode.h"

void captions_init(CaptionBuffer *buf) {
    if (buf == NULL) {
        return;
    }
    memset(buf, 0, sizeof(*buf));
}

void captions_clear(CaptionBuffer *buf) {
    if (buf == NULL) {
        return;
    }
    bool en = buf->enabled;
    memset(buf, 0, sizeof(*buf));
    buf->enabled = en;
}

static void copy_clean(StrSlice src, char *dst, size_t cap) {
    if (cap == 0) {
        return;
    }
    if (src.ptr == NULL || src.len == 0 || !utf8_is_valid(src.ptr, src.len)) {
        dst[0] = '\0';
        return;
    }
    size_t w = 0;
    for (size_t i = 0; i < src.len && w + 1u < cap; i++) {
        unsigned char c = (unsigned char)src.ptr[i];
        if (c >= 0x20u && c != 0x7Fu) {
            dst[w++] = (char)c;
        }
    }
    dst[w] = '\0';
    // Ensure we didn't split a multibyte UTF-8 sequence on truncation.
    while (w > 0 && !utf8_is_valid(dst, w)) {
        dst[--w] = '\0';
    }
}

ErrCode captions_push(CaptionBuffer *buf, StrSlice speaker, StrSlice text, int64_t now_ms) {
    if (buf == NULL || text.ptr == NULL || text.len == 0) {
        return ERR_INVALID_ARG;
    }
    if (!utf8_is_valid(text.ptr, text.len)) {
        return ERR_INVALID_UTF8;
    }
    if (buf->count >= CAPTIONS_MAX_LINES) {
        memmove(&buf->lines[0], &buf->lines[1], sizeof(CaptionLine) * (CAPTIONS_MAX_LINES - 1u));
        buf->count = CAPTIONS_MAX_LINES - 1u;
    }
    CaptionLine *dst = &buf->lines[buf->count++];
    memset(dst, 0, sizeof(*dst));
    copy_clean(speaker, dst->speaker, sizeof(dst->speaker));
    copy_clean(text, dst->text, sizeof(dst->text));
    dst->created_ms = now_ms;
    dst->is_used = true;
    return ERR_OK;
}

void captions_prune(CaptionBuffer *buf, int64_t now_ms) {
    if (buf == NULL || buf->count == 0) {
        return;
    }
    uint32_t write_idx = 0;
    for (uint32_t i = 0; i < buf->count; i++) {
        if (buf->lines[i].is_used && now_ms - buf->lines[i].created_ms < CAPTIONS_EXPIRE_MS) {
            if (write_idx != i) {
                buf->lines[write_idx] = buf->lines[i];
            }
            write_idx++;
        }
    }
    for (uint32_t i = write_idx; i < buf->count; i++) {
        memset(&buf->lines[i], 0, sizeof(buf->lines[i]));
    }
    buf->count = write_idx;
}
