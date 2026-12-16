#include "media/screen_annotate.h"

#include <string.h>

static void ann_put_u16(uint8_t *out, uint16_t v) {
    out[0] = (uint8_t)(v >> 8u);
    out[1] = (uint8_t)(v & 0xFFu);
}

static void ann_put_u32(uint8_t *out, uint32_t v) {
    out[0] = (uint8_t)(v >> 24u);
    out[1] = (uint8_t)(v >> 16u);
    out[2] = (uint8_t)(v >> 8u);
    out[3] = (uint8_t)(v & 0xFFu);
}

static uint16_t ann_get_u16(const uint8_t *in) {
    return (uint16_t)(((uint16_t)in[0] << 8u) | (uint16_t)in[1]);
}

static uint32_t ann_get_u32(const uint8_t *in) {
    return ((uint32_t)in[0] << 24u) | ((uint32_t)in[1] << 16u) |
           ((uint32_t)in[2] << 8u) | (uint32_t)in[3];
}

static bool annotate_stroke_is_valid(const AnnotateStroke *s) {
    if (s == NULL || s->width_px == 0 || s->width_px > ANNOTATE_MAX_WIDTH_PX ||
        s->point_count > ANNOTATE_MAX_POINTS) {
        return false;
    }
    switch (s->kind) {
    case ANNOTATE_FREEHAND:
        return s->point_count >= 2u;
    case ANNOTATE_ARROW:
        return s->point_count == 2u;
    case ANNOTATE_CLEAR:
        return s->point_count == 0u;
    }
    return false;
}

void annotate_canvas_init(AnnotateCanvas *canvas) {
    if (canvas == NULL) {
        return;
    }
    memset(canvas, 0, sizeof(*canvas));
    canvas->next_stroke_id = 1u;
}

void annotate_canvas_clear(AnnotateCanvas *canvas) {
    if (canvas == NULL) {
        return;
    }
    uint32_t next_id = canvas->next_stroke_id;
    memset(canvas, 0, sizeof(*canvas));
    canvas->next_stroke_id = (next_id == 0) ? 1u : next_id;
}

ErrCode annotate_canvas_apply(AnnotateCanvas *canvas, const AnnotateStroke *stroke, int64_t now_ms) {
    if (canvas == NULL || !annotate_stroke_is_valid(stroke)) {
        return ERR_INVALID_ARG;
    }
    if (stroke->kind == ANNOTATE_CLEAR) {
        for (uint32_t i = 0; i < ANNOTATE_MAX_STROKES; i++) {
            if (canvas->is_used[i] && canvas->strokes[i].sender_id == stroke->sender_id) {
                canvas->is_used[i] = false;
            }
        }
        return ERR_OK;
    }

    // Replace existing stroke with same (sender_id, stroke_id) if present,
    // otherwise reuse a free slot or evict the oldest stroke.
    uint32_t slot = ANNOTATE_MAX_STROKES;
    uint32_t oldest_slot = 0;
    int64_t oldest_ms = INT64_MAX;
    for (uint32_t i = 0; i < ANNOTATE_MAX_STROKES; i++) {
        if (canvas->is_used[i] &&
            canvas->strokes[i].sender_id == stroke->sender_id &&
            canvas->strokes[i].stroke_id == stroke->stroke_id) {
            slot = i;
            break;
        }
        if (!canvas->is_used[i] && slot == ANNOTATE_MAX_STROKES) {
            slot = i;
        }
        if (canvas->is_used[i] && canvas->strokes[i].created_ms < oldest_ms) {
            oldest_ms = canvas->strokes[i].created_ms;
            oldest_slot = i;
        }
    }
    if (slot == ANNOTATE_MAX_STROKES) {
        slot = oldest_slot;
    }
    canvas->is_used[slot] = true;
    canvas->strokes[slot] = *stroke;
    canvas->strokes[slot].created_ms = now_ms;
    return ERR_OK;
}

uint32_t annotate_canvas_prune(AnnotateCanvas *canvas, int64_t now_ms) {
    if (canvas == NULL) {
        return 0;
    }
    uint32_t remaining = 0;
    for (uint32_t i = 0; i < ANNOTATE_MAX_STROKES; i++) {
        if (!canvas->is_used[i]) {
            continue;
        }
        if (now_ms - canvas->strokes[i].created_ms >= ANNOTATE_FADE_MS) {
            canvas->is_used[i] = false;
        } else {
            remaining++;
        }
    }
    return remaining;
}

float annotate_stroke_alpha(const AnnotateStroke *stroke, int64_t now_ms) {
    if (stroke == NULL) {
        return 0.0f;
    }
    int64_t age = now_ms - stroke->created_ms;
    if (age <= 0) {
        return 1.0f;
    }
    if (age >= ANNOTATE_FADE_MS) {
        return 0.0f;
    }
    // Full opacity for the first 60%, linear fade over the last 40%.
    int64_t fade_start = (ANNOTATE_FADE_MS * 3) / 5;
    if (age <= fade_start) {
        return 1.0f;
    }
    return 1.0f - (float)(age - fade_start) / (float)(ANNOTATE_FADE_MS - fade_start);
}

ErrCode annotate_encode(const AnnotateStroke *stroke, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (out == NULL || out_len == NULL || !annotate_stroke_is_valid(stroke)) {
        return ERR_INVALID_ARG;
    }
    size_t needed = ANNOTATE_WIRE_HDR_BYTES + (size_t)stroke->point_count * 4u;
    if (out_cap < needed) {
        return ERR_BUFFER_TOO_SMALL;
    }
    out[0] = (uint8_t)stroke->kind;
    ann_put_u32(&out[1], stroke->stroke_id);
    ann_put_u32(&out[5], stroke->color_rgba);
    out[9] = stroke->width_px;
    out[10] = stroke->point_count;
    for (uint8_t i = 0; i < stroke->point_count; i++) {
        size_t off = ANNOTATE_WIRE_HDR_BYTES + (size_t)i * 4u;
        ann_put_u16(&out[off], stroke->points[i].x);
        ann_put_u16(&out[off + 2u], stroke->points[i].y);
    }
    *out_len = needed;
    return ERR_OK;
}

ErrCode annotate_decode(ByteSlice wire, uint64_t sender_id, int64_t now_ms, AnnotateStroke *out) {
    if (out == NULL || wire.ptr == NULL) {
        return ERR_INVALID_ARG;
    }
    if (wire.len < ANNOTATE_WIRE_HDR_BYTES || wire.len > ANNOTATE_WIRE_MAX_BYTES) {
        return ERR_MALFORMED_PACKET;
    }
    uint8_t kind = wire.ptr[0];
    if (kind != (uint8_t)ANNOTATE_FREEHAND &&
        kind != (uint8_t)ANNOTATE_ARROW &&
        kind != (uint8_t)ANNOTATE_CLEAR) {
        return ERR_MALFORMED_PACKET;
    }
    uint8_t width_px = wire.ptr[9];
    uint8_t count = wire.ptr[10];
    if (count > ANNOTATE_MAX_POINTS) {
        return ERR_MALFORMED_PACKET;
    }
    size_t expected = ANNOTATE_WIRE_HDR_BYTES + (size_t)count * 4u;
    if (wire.len != expected) {
        return ERR_MALFORMED_PACKET;
    }

    AnnotateStroke s = {0};
    s.sender_id = sender_id;
    s.kind = (AnnotateKind)kind;
    s.stroke_id = ann_get_u32(&wire.ptr[1]);
    s.color_rgba = ann_get_u32(&wire.ptr[5]);
    s.width_px = width_px;
    s.point_count = count;
    s.created_ms = now_ms;
    for (uint8_t i = 0; i < count; i++) {
        size_t off = ANNOTATE_WIRE_HDR_BYTES + (size_t)i * 4u;
        s.points[i].x = ann_get_u16(&wire.ptr[off]);
        s.points[i].y = ann_get_u16(&wire.ptr[off + 2u]);
    }
    if (!annotate_stroke_is_valid(&s)) {
        return ERR_MALFORMED_PACKET;
    }
    *out = s;
    return ERR_OK;
}

static uint16_t ann_clamp_norm(float v) {
    if (v <= 0.0f) {
        return 0u;
    }
    if (v >= 1.0f) {
        return 65535u;
    }
    return (uint16_t)(v * 65535.0f + 0.5f);
}

void annotate_drag_begin(AnnotateDrag *drag, AnnotateCanvas *canvas, uint64_t sender_id,
                         uint32_t color_rgba, uint8_t width_px, float norm_x, float norm_y, int64_t now_ms) {
    if (drag == NULL || canvas == NULL) {
        return;
    }
    memset(drag, 0, sizeof(*drag));
    drag->is_drawing = true;
    drag->active.sender_id = sender_id;
    drag->active.stroke_id = ++canvas->next_stroke_id;
    drag->active.kind = ANNOTATE_FREEHAND;
    drag->active.color_rgba = (color_rgba != 0u) ? color_rgba : 0xFF5533FFu;
    drag->active.width_px = (width_px >= 1u && width_px <= ANNOTATE_MAX_WIDTH_PX) ? width_px : 3u;
    drag->active.point_count = 1u;
    drag->active.points[0].x = ann_clamp_norm(norm_x);
    drag->active.points[0].y = ann_clamp_norm(norm_y);
    drag->active.created_ms = now_ms;
}

bool annotate_drag_move(AnnotateDrag *drag, AnnotateCanvas *canvas, float norm_x, float norm_y, int64_t now_ms) {
    if (drag == NULL || canvas == NULL || !drag->is_drawing || drag->active.point_count == 0) {
        return false;
    }
    uint16_t nx = ann_clamp_norm(norm_x);
    uint16_t ny = ann_clamp_norm(norm_y);
    AnnotatePoint prev = drag->active.points[drag->active.point_count - 1u];
    int32_t dx = (int32_t)nx - (int32_t)prev.x;
    int32_t dy = (int32_t)ny - (int32_t)prev.y;
    if (dx * dx + dy * dy < 160000) {  // ~0.6% movement threshold to avoid point flooding.
        return false;
    }
    if (drag->active.point_count < ANNOTATE_MAX_POINTS) {
        drag->active.points[drag->active.point_count++] = (AnnotatePoint){.x = nx, .y = ny};
    } else {
        drag->active.points[ANNOTATE_MAX_POINTS - 1u] = (AnnotatePoint){.x = nx, .y = ny};
    }
    drag->active.created_ms = now_ms;
    if (drag->active.point_count >= 2u) {
        (void)annotate_canvas_apply(canvas, &drag->active, now_ms);
    }
    return true;
}

bool annotate_drag_end(AnnotateDrag *drag, AnnotateCanvas *canvas, int64_t now_ms, AnnotateStroke *out_stroke) {
    if (drag == NULL || canvas == NULL || !drag->is_drawing) {
        return false;
    }
    drag->is_drawing = false;
    if (drag->active.point_count < 2u) {
        return false;
    }
    drag->active.created_ms = now_ms;
    (void)annotate_canvas_apply(canvas, &drag->active, now_ms);
    if (out_stroke != NULL) {
        *out_stroke = drag->active;
    }
    return true;
}
