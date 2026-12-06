#include "ui/components/status_bar.h"

#include "ui/clay_util.h"
#include "ui/theme.h"
#include "ui/view.h"

static StrSlice status_bar_text(const AppState *state, Arena *frame) {
    switch (state->conn_status) {
    case CONN_STATUS_IDLE:
        return str_from_cstr("Offline");
    case CONN_STATUS_LISTENING:
        return ui_frame_format(frame, "Waiting for a peer on port %u", (unsigned)state->listening_port);
    case CONN_STATUS_CONNECTING:
        return ui_frame_format(frame, "Connecting to %s:%u...", state->config.remote_host,
                               (unsigned)state->config.port);
    case CONN_STATUS_SECURE: {
        StrSlice peer = app_peer_label(state);
        return ui_frame_format(frame, "%.*s  \xC2\xB7  encrypted", (int)peer.len, peer.ptr);
    }
    }
    return str_from_cstr("");
}

static void status_bar_small_text(StrSlice text) {
    if (text.len == 0) {
        return;
    }
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = THEME_TEXT_DIM,
    }));
}

void status_bar_layout(const AppState *state, Arena *frame) {
    bool is_secure = state->conn_status == CONN_STATUS_SECURE;
    CLAY({
        .id = CLAY_ID("StatusBar"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_M, THEME_PAD_M},
            .childGap = 10,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = THEME_PANEL,
        .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
    }) {
        CLAY({
            .layout = {.sizing = {CLAY_SIZING_FIXED(10), CLAY_SIZING_FIXED(10)}},
            .backgroundColor = is_secure ? THEME_STATUS_OK : THEME_STATUS_WAIT,
            .cornerRadius = CLAY_CORNER_RADIUS(5),
        }) {}
        StrSlice status = status_bar_text(state, frame);
        CLAY_TEXT(clay_str(status), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT,
        }));
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
        if (is_secure && state->safety_code[0] != '\0') {
            status_bar_small_text(ui_frame_format(frame, "Safety code %s", state->safety_code));
        }
        status_bar_small_text(ui_frame_format(frame, "You: %s", state->config.local_name));
    }
}
