#include <string.h>

#include "ui/app/app.h"
#include "ui/render/view.h"

#define CALL_DRAW_COLOR_RGBA 0xFF3B30FFu
#define CALL_DRAW_WIDTH_PX   4u

static int64_t call_draw_now_ms(void) {
    return (int64_t)SDL_GetTicks();
}

static void call_draw_erase_sender(AppCall *c, uint64_t sender_id) {
    AnnotateStroke clear = {.sender_id = sender_id, .kind = ANNOTATE_CLEAR, .width_px = 1u};
    (void)annotate_canvas_apply(&c->annotations, &clear, call_draw_now_ms());
}

bool app_call_can_draw(const AppState *state) {
    return state->call.state == CALL_STATE_ACTIVE && state->call.snap.has_remote_screen;
}

void app_call_toggle_draw(AppState *state) {
    app_call_draw_end(state);
    state->call.is_draw_tool_on = app_call_can_draw(state) && !state->call.is_draw_tool_on;
    state->needs_redraw = true;
}

bool app_call_has_drawings(const AppState *state) {
    for (uint32_t i = 0; i < ANNOTATE_MAX_STROKES; i++) {
        if (state->call.annotations.is_used[i]) {
            return true;
        }
    }
    return false;
}

void app_call_clear_drawings(AppState *state) {
    AppCall *c = &state->call;
    c->annotate_drag.is_drawing = false;
    annotate_canvas_clear(&c->annotations);
    if (app_call_can_draw(state)) {
        AnnotateStroke clear = {.kind = ANNOTATE_CLEAR, .width_px = 1u};
        clear.stroke_id = ++c->annotations.next_stroke_id;
        (void)call_engine_send_annotation(c->engine, &clear);
    }
    state->needs_redraw = true;
}

static void call_draw_start_stroke(AppState *state, float norm_x, float norm_y) {
    AppCall *c = &state->call;
    annotate_drag_begin(&c->annotate_drag, &c->annotations, state->self_user_id, CALL_DRAW_COLOR_RGBA,
                        CALL_DRAW_WIDTH_PX, norm_x, norm_y, call_draw_now_ms());
}

void app_call_draw_begin(AppState *state, float x, float y) {
    AppCall *c = &state->call;
    float norm_x = 0.0f;
    float norm_y = 0.0f;
    if (!c->is_draw_tool_on || !app_call_can_draw(state) || !ui_call_screen_point(x, y, &norm_x, &norm_y)) {
        return;
    }
    call_draw_start_stroke(state, norm_x, norm_y);
}

void app_call_draw_update(AppState *state, float x, float y) {
    AppCall *c = &state->call;
    float norm_x = 0.0f;
    float norm_y = 0.0f;
    if (!c->annotate_drag.is_drawing) {
        return;
    }
    if (!app_call_can_draw(state) || !ui_call_screen_point(x, y, &norm_x, &norm_y)) {
        app_call_draw_end(state);
        return;
    }
    if (!annotate_drag_move(&c->annotate_drag, &c->annotations, norm_x, norm_y, call_draw_now_ms())) {
        return;
    }
    (void)call_engine_send_annotation(c->engine, &c->annotate_drag.active);
    if (c->annotate_drag.active.point_count == ANNOTATE_MAX_POINTS) {
        call_draw_start_stroke(state, norm_x, norm_y);
    }
    state->needs_redraw = true;
}

void app_call_draw_end(AppState *state) {
    AppCall *c = &state->call;
    AnnotateStroke finished;
    if (annotate_drag_end(&c->annotate_drag, &c->annotations, call_draw_now_ms(), &finished)) {
        (void)call_engine_send_annotation(c->engine, &finished);
        state->needs_redraw = true;
    }
}

bool app_call_draw_is_active(const AppState *state) {
    return state->call.annotate_drag.is_drawing;
}

void app_call_receive_drawing(AppState *state, const AnnotateStroke *stroke) {
    AppCall *c = &state->call;
    if (c->state != CALL_STATE_ACTIVE || !c->snap.screen_enabled) {
        return;
    }
    AnnotateStroke owned = *stroke;
    owned.sender_id = c->peer_user_id;
    if (annotate_canvas_apply(&c->annotations, &owned, call_draw_now_ms()) == ERR_OK) {
        state->needs_redraw = true;
    }
}

void app_call_drawings_tick(AppState *state) {
    AppCall *c = &state->call;
    AnnotateStroke incoming[CALL_ANNOTATE_QUEUE];
    uint32_t count = call_engine_take_annotations(c->engine, incoming, CALL_ANNOTATE_QUEUE);
    for (uint32_t i = 0; i < count; i++) {
        app_call_receive_drawing(state, &incoming[i]);
    }
    if (!app_call_can_draw(state)) {
        c->annotate_drag.is_drawing = false;
        call_draw_erase_sender(c, state->self_user_id);
    }
    if (!c->snap.screen_enabled) {
        call_draw_erase_sender(c, c->peer_user_id);
    }
    (void)annotate_canvas_prune(&c->annotations, call_draw_now_ms());
}

void app_call_drawings_reset(AppState *state) {
    AppCall *c = &state->call;
    annotate_canvas_clear(&c->annotations);
    memset(&c->annotate_drag, 0, sizeof(c->annotate_drag));
    c->is_draw_tool_on = false;
}
