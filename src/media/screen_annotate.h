#ifndef CLACK_MEDIA_SCREEN_ANNOTATE_H
#define CLACK_MEDIA_SCREEN_ANNOTATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define ANNOTATE_MAX_POINTS    32u
#define ANNOTATE_MAX_STROKES   48u
#define ANNOTATE_MAX_WIDTH_PX  16u
#define ANNOTATE_FADE_MS       5000
#define ANNOTATE_WIRE_HDR_BYTES 11u
#define ANNOTATE_WIRE_MAX_BYTES (ANNOTATE_WIRE_HDR_BYTES + ANNOTATE_MAX_POINTS * 4u)

typedef enum {
    ANNOTATE_FREEHAND = 1,
    ANNOTATE_ARROW    = 2,
    ANNOTATE_CLEAR    = 3,
} AnnotateKind;

typedef struct {
    uint16_t x;
    uint16_t y;
} AnnotatePoint;

typedef struct {
    uint64_t sender_id;
    uint32_t stroke_id;
    AnnotateKind kind;
    uint32_t color_rgba;
    uint8_t width_px;
    uint8_t point_count;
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

ErrCode annotate_canvas_apply(AnnotateCanvas *canvas, const AnnotateStroke *stroke, int64_t now_ms);

uint32_t annotate_canvas_prune(AnnotateCanvas *canvas, int64_t now_ms);

float annotate_stroke_alpha(const AnnotateStroke *stroke, int64_t now_ms);

ErrCode annotate_encode(const AnnotateStroke *stroke, uint8_t *out, size_t out_cap, size_t *out_len);

ErrCode annotate_decode(ByteSlice wire, uint64_t sender_id, int64_t now_ms, AnnotateStroke *out);

typedef struct {
    bool is_drawing;
    AnnotateStroke active;
} AnnotateDrag;

void annotate_drag_begin(AnnotateDrag *drag, AnnotateCanvas *canvas, uint64_t sender_id,
                         uint32_t color_rgba, uint8_t width_px, float norm_x, float norm_y, int64_t now_ms);
bool annotate_drag_move(AnnotateDrag *drag, AnnotateCanvas *canvas, float norm_x, float norm_y, int64_t now_ms);
bool annotate_drag_end(AnnotateDrag *drag, AnnotateCanvas *canvas, int64_t now_ms, AnnotateStroke *out_stroke);

#endif
