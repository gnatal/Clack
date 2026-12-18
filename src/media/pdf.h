#ifndef CLACK_MEDIA_PDF_H
#define CLACK_MEDIA_PDF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define PDF_MAX_FILE_BYTES (25u * 1024u * 1024u)
#define PDF_MAX_PAGES      2000u
#define PDF_MAX_RENDER_DIM 1024u
#define PDF_TITLE_CAP      128u

typedef struct {
    uint32_t page_count;
    uint16_t page_width_pt;
    uint16_t page_height_pt;
    char title[PDF_TITLE_CAP];
} PdfInfo;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint8_t *rgba;
} PdfPreview;

bool pdf_is_magic(ByteSlice data);

ErrCode pdf_probe(ByteSlice data, PdfInfo *out_info);

ErrCode pdf_render_preview(ByteSlice data, uint32_t page_index, uint32_t max_w, uint32_t max_h,
                           PdfPreview *out_preview);

void pdf_preview_free(PdfPreview *preview);

#endif
