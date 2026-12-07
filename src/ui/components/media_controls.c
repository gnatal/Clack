#include "ui/components/media_controls.h"

#include <math.h>

#include "ui/clay_util.h"
#include "ui/components/icon.h"
#include "ui/theme.h"
#include "ui/view.h"

#define MEDIA_TRACK_H 4.0f
#define MEDIA_KNOB    12.0f

static bool media_controls_is_current(const AppState *state, const Attachment *att) {
    return state->playback.is_active && attachment_sha_equal(state->playback.sha256, att->sha256);
}

bool media_controls_is_running(const AppState *state, const Attachment *att) {
    const AppPlayback *pb = &state->playback;
    return media_controls_is_current(state, att) && pb->player != NULL && !pb->status.is_paused &&
           pb->status.state == MEDIA_PLAYER_PLAYING;
}

static StrSlice media_controls_clock(Arena *frame, uint32_t position_ms, uint32_t duration_ms) {
    uint32_t p = position_ms / 1000u;
    uint32_t d = duration_ms / 1000u;
    return ui_frame_format(frame, "%u:%02u / %u:%02u", p / 60u, p % 60u, d / 60u, d % 60u);
}

// The track, the played part, and a knob at the current position. The knob
// floats so the bar's size never depends on it; it lets clicks through to
// the bar, which owns the hit id.
static void media_controls_track(Clay_ElementId id, float fraction, bool is_active) {
    CLAY({
        .id = id,
        .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(24)},
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
    }) {
        bool is_hovered = Clay_Hovered();
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(MEDIA_TRACK_H)}},
              .backgroundColor = THEME_DIVIDER, .cornerRadius = CLAY_CORNER_RADIUS(MEDIA_TRACK_H / 2.0f)}) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_PERCENT(fraction), CLAY_SIZING_GROW(0)}},
                  .backgroundColor = THEME_ACCENT_PEER,
                  .cornerRadius = CLAY_CORNER_RADIUS(MEDIA_TRACK_H / 2.0f)}) {
                if (is_active || is_hovered) {
                    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(MEDIA_KNOB), CLAY_SIZING_FIXED(MEDIA_KNOB)}},
                          .backgroundColor = THEME_TEXT,
                          .cornerRadius = CLAY_CORNER_RADIUS(MEDIA_KNOB / 2.0f),
                          .floating = {.attachTo = CLAY_ATTACH_TO_PARENT,
                                       .attachPoints = {.element = CLAY_ATTACH_POINT_CENTER_CENTER,
                                                        .parent = CLAY_ATTACH_POINT_RIGHT_CENTER},
                                       .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH}}) {}
                }
            }
        }
    }
}

void media_controls_layout(const AppState *state, const Attachment *att, const MediaControlsIds *ids,
                           StrSlice status, float button_diameter, Arena *frame) {
    const AppPlayback *pb = &state->playback;
    bool is_current = media_controls_is_current(state, att);
    bool is_running = media_controls_is_running(state, att);
    uint32_t duration = (is_current && pb->status.duration_ms > 0) ? pb->status.duration_ms : att->duration_ms;
    uint32_t position = is_current ? pb->status.position_ms : 0u;
    if (is_current && pb->status.state == MEDIA_PLAYER_ENDED) {
        position = duration;  // The bar stays full once it has played through.
    }
    float fraction = (duration > 0) ? fminf(1.0f, (float)position / (float)duration) : 0.0f;
    icon_button(ids->play, is_running ? UI_ICON_PAUSE : UI_ICON_PLAY, button_diameter, true, frame);
    media_controls_track(ids->scrub, fraction, is_current);
    StrSlice text = (status.len > 0) ? status : media_controls_clock(frame, position, duration);
    if (is_current && pb->is_loading) {
        text = str_from_cstr("Loading...");
    }
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = THEME_TEXT_DIM,
        .wrapMode = CLAY_TEXT_WRAP_NONE,
    }));
}

void media_controls_play_disc(float diameter, bool is_hovered, Arena *frame) {
    Clay_Color scrim = THEME_MEDIA_SCRIM;
    if (is_hovered) {
        scrim.a = 190.0f;
    }
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(diameter), CLAY_SIZING_FIXED(diameter)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = scrim,
        .cornerRadius = CLAY_CORNER_RADIUS(diameter / 2.0f),
    }) {
        icon_view(UI_ICON_PLAY, diameter * 0.46f, THEME_TEXT, frame);
    }
}
