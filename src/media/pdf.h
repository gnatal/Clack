#ifndef CLACK_MEDIA_PDF_H
#define CLACK_MEDIA_PDF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Part 18: Safe PDF document metadata & page preview decoder.
// Designed for isolated worker-thread execution on untrusted files:
//   * Strict file size cap (PDF_MAX_FILE_BYTES)
//   * Strict page count cap (PDF_MAX_PAGES)
//   * Strict output raster dimension cap (PDF_MAX_RENDER_DIM) with overflow checks
//   * Zero dynamic recursion; fuzzed by tests/fuzz/fuzz_pdf.c.

#define PDF_MAX_FILE_BYTES (25u * 1024u * 1024u)
#define PDF_MAX_PAGES      2000u
#define PDF_MAX_RENDER_DIM 1024u
#define PDF_TITLE_CAP      128u

typedef struct {
    uint32_t page_count;       // 1..PDF_MAX_PAGES.
    uint16_t page_width_pt;    // Default 612 (US Letter) if not declared.
    uint16_t page_height_pt;   // Default 792 (US Letter) if not declared.
    char title[PDF_TITLE_CAP]; // Validated UTF-8, NUL-terminated (may be empty).
} PdfInfo;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint8_t *rgba;  // Heap-allocated (width * height * 4 bytes); free with pdf_preview_free.
} PdfPreview;

// Fast magic check: starts with "%PDF-1." or "%PDF-2.".
bool pdf_is_magic(ByteSlice data);

// Parses PDF header, page count, MediaBox dimensions, and optional /Title.
// Rejects oversized, truncated, or non-PDF inputs with ERR_MALFORMED_PACKET / ERR_TOO_LARGE.
ErrCode pdf_probe(ByteSlice data, PdfInfo *out_info);

// Renders a bounded RGBA preview bitmap for `page_index` (0-based) into *out_preview,
// fitting within `max_w x max_h` (each clamped to PDF_MAX_RENDER_DIM).
ErrCode pdf_render_preview(ByteSlice data, uint32_t page_index, uint32_t max_w, uint32_t max_h,
                           PdfPreview *out_preview);

void pdf_preview_free(PdfPreview *preview);

#endif
