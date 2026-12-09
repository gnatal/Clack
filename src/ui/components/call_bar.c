#include "ui/components/call_bar.h"

#include "ui/clay_util.h"
#include "ui/components/avatar.h"
#include "ui/theme.h"
#include "ui/view.h"

#define CALL_TILE_HEIGHT 180.0f
#define CALL_TILE_WIDTH  280.0f

static void call_pill(StrSlice label, Clay_Color bg, Clay_Color fg) {
    CLAY({
        .layout = {.padding = {8, 8, 3, 3}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(10),
    }) {
        CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = fg,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static void call_button(const char *id, StrSlice label, Clay_Color idle, Clay_Color hover) {
    Clay_Color bg = Clay_Hovered() ? hover : idle;
    CLAY({
        .id = Clay_GetElementId(clay_str(str_from_cstr(id))),
        .layout = {.padding = {THEME_PAD_M, THEME_PAD_M, 6, 6}},
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = ui_theme_contrast_text(bg),
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static const char *call_peer_name(const AppState *state) {
    const DirUser *peer = (state->call.peer_user_id != 0)
                              ? dir_find_user(&state->dir, state->call.peer_user_id)
                              : NULL;
    if (peer != NULL) {
        return dir_user_label(peer);
    }
    const DirChannel *ch = (state->call.channel_id != 0)
                               ? dir_find_channel(&state->dir, state->call.channel_id)
                               : NULL;
    if (ch != NULL && ch->name[0] != '\0') {
        return ch->name;
    }
    return "Peer";
}

static void call_video_tile(const AppState *state, const DirUser *user, StrSlice label,
                            SDL_Texture *tex, bool is_speaking, bool is_muted, Arena *frame) {
    Clay_Color border_col = is_speaking ? THEME_STATUS_OK : THEME_DIVIDER;
    uint16_t border_w = is_speaking ? 2 : 1;
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(180, CALL_TILE_WIDTH), CLAY_SIZING_FIXED(CALL_TILE_HEIGHT)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
            .padding = {THEME_PAD_S, THEME_PAD_S, THEME_PAD_S, THEME_PAD_S},
            .childGap = THEME_PAD_S,
        },
        .backgroundColor = THEME_PANEL,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
        .border = {.color = border_col, .width = CLAY_BORDER_OUTSIDE(border_w)},
    }) {
        if (tex != NULL) {
            CLAY({
                .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}},
                .image = {.imageData = tex},
            }) {}
        } else {
            avatar_view(state, user, 64.0f, true, frame);
        }
        CLAY({.layout = {.childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_BOLD,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = is_speaking ? THEME_STATUS_OK : THEME_TEXT,
                .wrapMode = CLAY_TEXT_WRAP_NONE,
            }));
            if (is_muted) {
                call_pill(str_from_cstr("Muted"), THEME_INPUT_BG, THEME_TEXT_DIM);
            } else if (is_speaking) {
                call_pill(str_from_cstr("Speaking"), THEME_STATUS_OK, THEME_PANEL);
            }
        }
    }
}

static void call_quality_badge(const CallSnapshot *snap, Arena *frame) {
    Clay_Color dot = THEME_TEXT_DIM;
    const char *tier = "Connecting";
    switch (snap->quality) {
    case CALL_QUALITY_GOOD:    dot = THEME_STATUS_OK; tier = "Good"; break;
    case CALL_QUALITY_FAIR:    dot = THEME_STATUS_WAIT; tier = "Fair"; break;
    case CALL_QUALITY_POOR:    dot = THEME_STATUS_ERROR; tier = "Poor"; break;
    case CALL_QUALITY_UNKNOWN: break;
    }
    const char *path = snap->using_relay ? "Relay E2EE" : "P2P E2EE";
    StrSlice text = (snap->rtt_ms > 0)
                        ? ui_frame_format(frame, "%s  -  %s (%u ms, %u.%u%% loss)", path, tier,
                                          (unsigned)snap->rtt_ms,
                                          (unsigned)(snap->loss_permille / 10u),
                                          (unsigned)(snap->loss_permille % 10u))
                        : ui_frame_format(frame, "%s  -  %s", path, tier);
    CLAY({.layout = {.childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        CLAY({
            .layout = {.sizing = {CLAY_SIZING_FIXED(8), CLAY_SIZING_FIXED(8)}},
            .backgroundColor = dot,
            .cornerRadius = CLAY_CORNER_RADIUS(4),
        }) {}
        CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT_DIM,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static void call_banner_incoming(const AppState *state, Arena *frame) {
    const DirUser *caller = dir_find_user(&state->dir, state->call.peer_user_id);
    const char *kind = state->call.want_video ? "video" : "voice";
    StrSlice msg = ui_frame_format(frame, "Incoming %s call from %s", kind, call_peer_name(state));
    CLAY({
        .id = CLAY_ID("CallBannerIncoming"),
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_M, THEME_PAD_M},
            .childGap = THEME_PAD_M,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = THEME_ROW_ACTIVE,
        .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
    }) {
        if (caller != NULL) {
            avatar_view(state, caller, 32.0f, false, frame);
        }
        CLAY_TEXT(clay_str(msg), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_ROW_ACTIVE_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
        call_button(CALL_BAR_ACCEPT_ID, str_from_cstr("Accept"), THEME_STATUS_OK, THEME_ACCENT_SELF);
        call_button(CALL_BAR_ACCEPT_VIDEO_ID, str_from_cstr("Accept Video"), THEME_BUTTON, THEME_BUTTON_HOVER);
        call_button(CALL_BAR_DECLINE_ID, str_from_cstr("Decline"), THEME_STATUS_ERROR, THEME_BADGE);
    }
}

static void call_banner_outgoing(const AppState *state, Arena *frame) {
    StrSlice msg = ui_frame_format(frame, "Calling %s...%s", call_peer_name(state),
                                   state->call.relay_only_pref ? " (Relay-Only privacy)" : "");
    CLAY({
        .id = CLAY_ID("CallBannerOutgoing"),
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_M, THEME_PAD_M},
            .childGap = THEME_PAD_M,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = THEME_PANEL,
        .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
    }) {
        CLAY_TEXT(clay_str(msg), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_ROW_ACTIVE_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
        call_button(CALL_BAR_HANGUP_ID, str_from_cstr("Cancel"), THEME_STATUS_ERROR, THEME_BADGE);
    }
}

static void call_panel_active(const AppState *state, Arena *frame) {
    const AppCall *c = &state->call;
    const CallSnapshot *snap = &c->snap;
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    const DirUser *peer = dir_find_user(&state->dir, c->peer_user_id);

    uint64_t elapsed_s = (SDL_GetTicks() >= c->connected_at_ms)
                             ? (SDL_GetTicks() - c->connected_at_ms) / 1000u
                             : 0u;
    StrSlice timer = ui_frame_format(frame, "%02llu:%02llu",
                                     (unsigned long long)(elapsed_s / 60u),
                                     (unsigned long long)(elapsed_s % 60u));

    CLAY({
        .id = CLAY_ID("CallPanelActive"),
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_M, THEME_PAD_M},
            .childGap = THEME_PAD_M,
        },
        .backgroundColor = THEME_SIDEBAR,
        .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
    }) {
        // Video / participant grid (remote + local preview).
        CLAY({
            .layout = {
                .sizing = {.width = CLAY_SIZING_GROW(0)},
                .childGap = THEME_PAD_M,
                .childAlignment = {.x = CLAY_ALIGN_X_CENTER},
            },
        }) {
            SDL_Texture *remote_tex = snap->has_remote_video ? c->remote_tex : NULL;
            SDL_Texture *local_tex = snap->cam_enabled ? c->local_tex : NULL;
            bool remote_speaking = snap->is_remote_speaking || c->peer_is_speaking;
            call_video_tile(state, peer, str_from_cstr(call_peer_name(state)), remote_tex,
                            remote_speaking, c->peer_is_muted, frame);
            call_video_tile(state, self, str_from_cstr("You"), local_tex,
                            snap->is_local_speaking, snap->is_muted, frame);
        }

        // Status & unmistakable hardware indicators + controls bar.
        CLAY({
            .layout = {
                .sizing = {.width = CLAY_SIZING_GROW(0)},
                .childGap = THEME_PAD_S,
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
        }) {
            CLAY_TEXT(clay_str(timer), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_BOLD,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT,
                .wrapMode = CLAY_TEXT_WRAP_NONE,
            }));
            // Hardware-active indicators driven directly by live OS handles.
            if (snap->is_mic_hw_open && !snap->is_muted) {
                call_pill(str_from_cstr("MIC LIVE"), THEME_STATUS_ERROR, THEME_TEXT);
            } else {
                call_pill(str_from_cstr("MIC OFF"), THEME_INPUT_BG, THEME_TEXT_DIM);
            }
            if (snap->is_cam_hw_open) {
                call_pill(str_from_cstr("CAM LIVE"), THEME_STATUS_ERROR, THEME_TEXT);
            }
            call_quality_badge(snap, frame);
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}

            call_button(CALL_BAR_MUTE_ID,
                        str_from_cstr(snap->is_muted ? "Unmute" : "Mute"),
                        snap->is_muted ? THEME_STATUS_WAIT : THEME_BUTTON_QUIET,
                        THEME_ROW_HOVER);
            call_button(CALL_BAR_CAM_ID,
                        str_from_cstr(snap->cam_enabled ? "Cam Off" : "Cam On"),
                        snap->cam_enabled ? THEME_BUTTON : THEME_BUTTON_QUIET,
                        THEME_BUTTON_HOVER);
            call_button(CALL_BAR_RELAY_ID,
                        str_from_cstr(c->relay_only_pref ? "Relay: ON" : "Relay: Auto"),
                        c->relay_only_pref ? THEME_ROW_ACTIVE : THEME_BUTTON_QUIET,
                        THEME_ROW_HOVER);
            call_button(CALL_BAR_DEVICES_ID, str_from_cstr("Devices"), THEME_BUTTON_QUIET,
                        THEME_ROW_HOVER);
            call_button(CALL_BAR_HANGUP_ID, str_from_cstr("Hang Up"), THEME_STATUS_ERROR,
                        THEME_BADGE);
        }
    }
}

void call_bar_layout(const AppState *state, Arena *frame) {
    switch (state->call.state) {
    case CALL_STATE_IDLE:     return;
    case CALL_STATE_INCOMING: call_banner_incoming(state, frame); break;
    case CALL_STATE_OUTGOING: call_banner_outgoing(state, frame); break;
    case CALL_STATE_ACTIVE:   call_panel_active(state, frame); break;
    }
}
