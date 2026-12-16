#ifndef CLACK_MEDIA_SCREEN_ANNOTATE_H
#define CLACK_MEDIA_SCREEN_ANNOTATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Live screen-share drawing & annotation overlay (Part 19).
//
// Coordinates are normalized to [0..65535] across the shared screen viewport
// so annotations align identically across HiDPI and resized viewer windows.
// Strokes travel inside end-to-end encrypted GroupMediaCrypto datagrams
// (CALL_MEDIA_ANNOTATE) and fade out automatically after ANNOTATE_FADE_MS.

#define ANNOTATE_MAX_POINTS    32u
#define ANNOTATE_MAX_STROKES   48u
#define ANNOTATE_MAX_WIDTH_PX  16u
#define ANNOTATE_FADE_MS       5000
#define ANNOTATE_WIRE_HDR_BYTES 11u  // kind(1)+stroke_id(4)+color(4)+width(1)+count(1)
#define ANNOTATE_WIRE_MAX_BYTES (ANNOTATE_WIRE_HDR_BYTES + ANNOTATE_MAX_POINTS * 4u)

typedef enum {
    ANNOTATE_FREEHAND = 1,  // Polyline of 2..ANNOTATE_MAX_POINTS vertices.
    ANNOTATE_ARROW    = 2,  // Directed arrow from points[0] to points[1].
    ANNOTATE_CLEAR    = 3,  // Clears all active strokes from sender_id (0 points).
} AnnotateKind;

typedef struct {
    uint16_t x;  // Normalized 0..65535 (0 = left, 65535 = right).
    uint16_t y;  // Normalized 0..65535 (0 = top,  65535 = bottom).
} AnnotatePoint;

typedef struct {
    uint64_t sender_id;
    uint32_t stroke_id;
    AnnotateKind kind;
    uint32_t color_rgba;  // 0xRRGGBBAA
    uint8_t width_px;     // 1..ANNOTATE_MAX_WIDTH_PX
    uint8_t point_count;  // 0..ANNOTATE_MAX_POINTS
    AnnotatePoint points[ANNOTATE_MAX_POINTS];
    int64_t created_ms;
} AnnotateStroke;

typedef struct {
    AnnotateStroke strokes[ANNOTATE_MAX_STROKES];
    bool is_used[ANNOTATE_MAX_STROKES];
    uint32_t next_stroke_id;
} AnnotateCanvas;

void annotate_canvas_init(AnnotateCanvas *canvas);
void annotate_canvas_clear(AnnotateCanvas *canvas);

// Adds or updates a stroke on the canvas. ANNOTATE_CLEAR removes all strokes
// belonging to stroke->sender_id.
ErrCode annotate_canvas_apply(AnnotateCanvas *canvas, const AnnotateStroke *stroke, int64_t now_ms);

// Removes strokes older than ANNOTATE_FADE_MS. Returns count of remaining strokes.
uint32_t annotate_canvas_prune(AnnotateCanvas *canvas, int64_t now_ms);

// Returns opacity in [0.0f..1.0f] for rendering a fading stroke.
float annotate_stroke_alpha(const AnnotateStroke *stroke, int64_t now_ms);

// Validates and serializes one stroke into wire bytes (<= ANNOTATE_WIRE_MAX_BYTES).
ErrCode annotate_encode(const AnnotateStroke *stroke, uint8_t *out, size_t out_cap, size_t *out_len);

// Decodes and strictly validates one wire stroke; assigns sender_id and created_ms.
ErrCode annotate_decode(ByteSlice wire, uint64_t sender_id, int64_t now_ms, AnnotateStroke *out);

// Part 20: interactive mouse-drag drawing helpers for annotating directly on
// a decoded remote screen-share texture. Maps pixel coordinates within a
// viewport rect into normalized [0..65535] coordinates.
typedef struct {
    bool is_drawing;
    AnnotateStroke active;
} AnnotateDrag;

void annotate_drag_begin(AnnotateDrag *drag, AnnotateCanvas *canvas, uint64_t sender_id,
                         uint32_t color_rgba, uint8_t width_px, float norm_x, float norm_y, int64_t now_ms);
bool annotate_drag_move(AnnotateDrag *drag, AnnotateCanvas *canvas, float norm_x, float norm_y, int64_t now_ms);
bool annotate_drag_end(AnnotateDrag *drag, AnnotateCanvas *canvas, int64_t now_ms, AnnotateStroke *out_stroke);

#endif
