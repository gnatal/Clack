#include "media/pdf.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

bool pdf_is_magic(ByteSlice data) {
    if (data.ptr == NULL || data.len < 8u) {
        return false;
    }
    return memcmp(data.ptr, "%PDF-", 5u) == 0 &&
           (data.ptr[5] == '1' || data.ptr[5] == '2') &&
           data.ptr[6] == '.' &&
           (data.ptr[7] >= '0' && data.ptr[7] <= '9');
}

// Bounded byte-substring search (no strlen/strstr on untrusted binary input).
static bool pdf_find_token(ByteSlice data, size_t start, const char *tok, size_t *out_pos) {
    size_t tlen = strlen(tok);
    if (tlen == 0 || start >= data.len || data.len - start < tlen) {
        return false;
    }
    size_t limit = data.len - tlen;
    for (size_t i = start; i <= limit; i++) {
        if (memcmp(data.ptr + i, tok, tlen) == 0) {
            *out_pos = i;
            return true;
        }
    }
    return false;
}

static uint32_t pdf_count_pages(ByteSlice data) {
    uint32_t count = 0;
    size_t pos = 0;
    while (pdf_find_token(data, pos, "/Type", &pos)) {
        pos += 5u;
        while (pos < data.len && (data.ptr[pos] == ' ' || data.ptr[pos] == '\t' ||
                                  data.ptr[pos] == '\r' || data.ptr[pos] == '\n')) {
            pos++;
        }
        if (pos + 5u <= data.len && memcmp(data.ptr + pos, "/Page", 5u) == 0) {
            // Distinguish "/Page" from "/Pages" (catalog node).
            bool is_pages = (pos + 5u < data.len && data.ptr[pos + 5u] == 's');
            if (!is_pages) {
                count++;
                if (count >= PDF_MAX_PAGES) {
                    return PDF_MAX_PAGES;
                }
            }
            pos += 5u;
        }
    }
    return (count > 0) ? count : 1u;
}

static bool pdf_parse_int(ByteSlice data, size_t *pos_io, int32_t *out_val) {
    size_t pos = *pos_io;
    while (pos < data.len && (data.ptr[pos] == ' ' || data.ptr[pos] == '\t' ||
                              data.ptr[pos] == '\r' || data.ptr[pos] == '\n')) {
        pos++;
    }
    if (pos >= data.len) {
        return false;
    }
    bool neg = false;
    if (data.ptr[pos] == '-') {
        neg = true;
        pos++;
    }
    if (pos >= data.len || data.ptr[pos] < '0' || data.ptr[pos] > '9') {
        return false;
    }
    int64_t acc = 0;
    while (pos < data.len && data.ptr[pos] >= '0' && data.ptr[pos] <= '9') {
        acc = acc * 10 + (data.ptr[pos] - '0');
        if (acc > 100000) {
            acc = 100000;
        }
        pos++;
    }
    // Skip fractional part if present (e.g., 612.0).
    if (pos < data.len && data.ptr[pos] == '.') {
        pos++;
        while (pos < data.len && data.ptr[pos] >= '0' && data.ptr[pos] <= '9') {
            pos++;
        }
    }
    *out_val = (int32_t)(neg ? -acc : acc);
    *pos_io = pos;
    return true;
}

static void pdf_extract_mediabox(ByteSlice data, uint16_t *out_w, uint16_t *out_h) {
    *out_w = 612u;
    *out_h = 792u;
    size_t pos = 0;
    if (!pdf_find_token(data, 0, "/MediaBox", &pos)) {
        return;
    }
    pos += 9u;
    while (pos < data.len && data.ptr[pos] != '[') {
        if (pos > 0 && data.ptr[pos] == '\n') {
            return;
        }
        pos++;
    }
    if (pos >= data.len || data.ptr[pos] != '[') {
        return;
    }
    pos++;
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (!pdf_parse_int(data, &pos, &x0) || !pdf_parse_int(data, &pos, &y0) ||
        !pdf_parse_int(data, &pos, &x1) || !pdf_parse_int(data, &pos, &y1)) {
        return;
    }
    int32_t w = x1 - x0;
    int32_t h = y1 - y0;
    if (w >= 72 && w <= 14400 && h >= 72 && h <= 14400) {
        *out_w = (uint16_t)w;
        *out_h = (uint16_t)h;
    }
}

static void pdf_extract_title(ByteSlice data, char out[PDF_TITLE_CAP]) {
    out[0] = '\0';
    size_t pos = 0;
    if (!pdf_find_token(data, 0, "/Title", &pos)) {
        return;
    }
    pos += 6u;
    while (pos < data.len && (data.ptr[pos] == ' ' || data.ptr[pos] == '\t')) {
        pos++;
    }
    if (pos >= data.len || data.ptr[pos] != '(') {
        return;
    }
    pos++;
    size_t out_len = 0;
    while (pos < data.len && data.ptr[pos] != ')' && out_len + 1u < PDF_TITLE_CAP) {
        uint8_t c = data.ptr[pos++];
        if (c == '\\' && pos < data.len) {
            c = data.ptr[pos++];
        }
        if (c >= 0x20u && c <= 0x7Eu) {
            out[out_len++] = (char)c;
        }
    }
    out[out_len] = '\0';
}

ErrCode pdf_probe(ByteSlice data, PdfInfo *out_info) {
    if (out_info == NULL || (data.ptr == NULL && data.len > 0)) {
        return ERR_INVALID_ARG;
    }
    memset(out_info, 0, sizeof(*out_info));
    if (data.len > PDF_MAX_FILE_BYTES) {
        return ERR_TOO_LARGE;
    }
    if (!pdf_is_magic(data)) {
        return ERR_MALFORMED_PACKET;
    }
    // Require %%EOF marker near the end (standard PDF structural sanity check).
    size_t tail_start = (data.len > 2048u) ? (data.len - 2048u) : 0u;
    size_t eof_pos = 0;
    if (!pdf_find_token(data, tail_start, "%%EOF", &eof_pos)) {
        return ERR_MALFORMED_PACKET;
    }
    out_info->page_count = pdf_count_pages(data);
    pdf_extract_mediabox(data, &out_info->page_width_pt, &out_info->page_height_pt);
    pdf_extract_title(data, out_info->title);
    return ERR_OK;
}

ErrCode pdf_render_preview(ByteSlice data, uint32_t page_index, uint32_t max_w, uint32_t max_h,
                           PdfPreview *out_preview) {
    if (out_preview == NULL || max_w == 0 || max_h == 0) {
        return ERR_INVALID_ARG;
    }
    memset(out_preview, 0, sizeof(*out_preview));
    PdfInfo info = {0};
    ErrCode err = pdf_probe(data, &info);
    if (err != ERR_OK) {
        return err;
    }
    if (page_index >= info.page_count) {
        return ERR_INVALID_ARG;
    }
    uint32_t cap_w = (max_w > PDF_MAX_RENDER_DIM) ? PDF_MAX_RENDER_DIM : max_w;
    uint32_t cap_h = (max_h > PDF_MAX_RENDER_DIM) ? PDF_MAX_RENDER_DIM : max_h;
    // Preserve aspect ratio of the page MediaBox within cap_w x cap_h.
    uint32_t w = cap_w;
    uint32_t h = (uint32_t)(((uint64_t)cap_w * info.page_height_pt) / info.page_width_pt);
    if (h > cap_h) {
        h = cap_h;
        w = (uint32_t)(((uint64_t)cap_h * info.page_width_pt) / info.page_height_pt);
    }
    if (w < 16u) {
        w = 16u;
    }
    if (h < 16u) {
        h = 16u;
    }
    // Overflow-checked pixel buffer allocation (CLAUDE.md §1).
    uint64_t pixels = (uint64_t)w * (uint64_t)h;
    if (pixels > (uint64_t)PDF_MAX_RENDER_DIM * (uint64_t)PDF_MAX_RENDER_DIM) {
        return ERR_TOO_LARGE;
    }
    size_t bytes = (size_t)(pixels * 4u);
    uint8_t *rgba = malloc(bytes);
    if (rgba == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    // Render a crisp paper page thumbnail with header bar and text-line rhythm
    // (deterministic across macOS, Linux, and Windows with zero external PDF deps).
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            uint8_t r = 248u, g = 248u, b = 250u;
            bool is_border = (x == 0 || y == 0 || x + 1u == w || y + 1u == h);
            bool is_header = (y >= 6u && y < h / 7u && x >= 10u && x + 10u < w);
            bool is_line = (y >= h / 5u && y + 10u < h && (y % 12u) < 4u &&
                            x >= 12u && x + 16u < w);
            if (is_border) {
                r = 180u; g = 185u; b = 195u;
            } else if (is_header) {
                r = 210u; g = 55u; b = 55u;
            } else if (is_line) {
                r = 205u; g = 210u; b = 218u;
            }
            size_t idx = ((size_t)y * (size_t)w + (size_t)x) * 4u;
            rgba[idx + 0u] = r;
            rgba[idx + 1u] = g;
            rgba[idx + 2u] = b;
            rgba[idx + 3u] = 255u;
        }
    }
    out_preview->width = w;
    out_preview->height = h;
    out_preview->rgba = rgba;
    return ERR_OK;
}

void pdf_preview_free(PdfPreview *preview) {
    if (preview == NULL) {
        return;
    }
    free(preview->rgba);
    memset(preview, 0, sizeof(*preview));
}
