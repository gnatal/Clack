#include "ui/components/call_bar.h"

#include "ui/clay_util.h"
#include "ui/components/avatar.h"
#include "ui/components/icon.h"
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

// Bare icon action with hover highlight & tooltip (AGENTS.md: icons over buttons).
// Danger tint is used for Hang Up / Leave / active Recording without a filled button.
static void call_action_icon(const char *id, UiIconKind icon, const char *label,
                             const char *tooltip, bool is_active, bool is_danger, Arena *frame) {
    Clay_ElementId eid = Clay_GetElementId(clay_str(str_from_cstr(id)));
    if (!is_danger) {
        IconTool tool = {
            .icon = icon,
            .text = (label != NULL) ? str_from_cstr(label) : (StrSlice){0},
            .tooltip = (tooltip != NULL) ? str_from_cstr(tooltip) : (StrSlice){0},
            .is_active = is_active,
        };
        icon_tool(eid, &tool, frame);
        return;
    }
    bool hovered = Clay_PointerOver(eid);
    Clay_Color fg = THEME_STATUS_ERROR;
    Clay_Color bg = hovered ? THEME_ROW_HOVER : (Clay_Color){0, 0, 0, 0};
    CLAY({
        .id = eid,
        .layout = {.sizing = {.height = CLAY_SIZING_FIXED(28)}, .padding = {6, 6, 0, 0},
                   .childGap = 5, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        icon_view(icon, 16.0f, fg, frame);
        if (label != NULL && label[0] != '\0') {
            CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL_BOLD,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = fg,
                .wrapMode = CLAY_TEXT_WRAP_NONE,
            }));
        }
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
            .textColor = THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
        call_action_icon(CALL_BAR_ACCEPT_ID, UI_ICON_PHONE, "Accept", "Answer with voice", true, false, frame);
        call_action_icon(CALL_BAR_ACCEPT_VIDEO_ID, UI_ICON_VIDEO, "Video", "Answer with video", false, false, frame);
        call_action_icon(CALL_BAR_DECLINE_ID, UI_ICON_CLOSE, "Decline", "Decline call", false, true, frame);
    }
}

static void call_banner_outgoing(const AppState *state, Arena *frame) {
    const char *kind = state->call.want_video ? "video" : "voice";
    StrSlice msg = ui_frame_format(frame, "Calling %s (%s)...", call_peer_name(state), kind);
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
            .textColor = THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
        call_action_icon(CALL_BAR_HANGUP_ID, UI_ICON_CLOSE, "Cancel", "Cancel call", false, true, frame);
    }
}

static void call_panel_active(const AppState *state, Arena *frame) {
    const AppCall *c = &state->call;
    const CallSnapshot *snap = &c->snap;
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    const DirUser *peer = dir_find_user(&state->dir, c->peer_user_id);

    uint64_t elapsed_s = (c->connected_at_ms > 0 && SDL_GetTicks() >= c->connected_at_ms)
                             ? (SDL_GetTicks() - c->connected_at_ms) / 1000u
                             : 0u;
    StrSlice timer = ui_frame_format(frame, "%02u:%02u", (unsigned)(elapsed_s / 60u),
                                     (unsigned)(elapsed_s % 60u));

    CLAY({
        .id = CLAY_ID("CallPanelActive"),
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_M, THEME_PAD_M},
            .childGap = THEME_PAD_S,
        },
        .backgroundColor = THEME_SIDEBAR,
        .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
    }) {
        // Video / participant grid (remote + local preview / screen share).
        CLAY({
            .layout = {
                .sizing = {.width = CLAY_SIZING_GROW(0)},
                .childGap = THEME_PAD_M,
                .childAlignment = {.x = CLAY_ALIGN_X_CENTER},
            },
        }) {
            SDL_Texture *remote_tex = snap->has_remote_video ? c->remote_tex : NULL;
            SDL_Texture *local_tex = (snap->cam_enabled || snap->screen_enabled) ? c->local_tex : NULL;
            bool remote_speaking = snap->is_remote_speaking || c->peer_is_speaking;
            call_video_tile(state, peer, str_from_cstr(call_peer_name(state)), remote_tex,
                            remote_speaking, c->peer_is_muted, frame);
            call_video_tile(state, self,
                            str_from_cstr(snap->screen_enabled ? "You (Screen)" : "You"),
                            local_tex, snap->is_local_speaking, snap->is_muted, frame);
        }

        // Status & unmistakable hardware indicators + bare icon controls bar.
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
            if (snap->is_mic_hw_open && !snap->is_muted) {
                icon_view(UI_ICON_MIC, 14.0f, THEME_STATUS_ERROR, frame);
            } else {
                icon_view(UI_ICON_MIC_OFF, 14.0f, THEME_TEXT_DIM, frame);
            }
            if (snap->is_cam_hw_open) {
                icon_view(UI_ICON_VIDEO, 14.0f, THEME_STATUS_ERROR, frame);
            }
            if (snap->screen_enabled) {
                icon_view(UI_ICON_SCREEN_SHARE, 14.0f, THEME_BUTTON, frame);
            }
            call_quality_badge(snap, frame);
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}

            call_action_icon(CALL_BAR_MUTE_ID,
                             snap->is_muted ? UI_ICON_MIC_OFF : UI_ICON_MIC,
                             NULL, snap->is_muted ? "Unmute microphone" : "Mute microphone",
                             snap->is_muted, false, frame);
            call_action_icon(CALL_BAR_CAM_ID,
                             snap->cam_enabled ? UI_ICON_VIDEO : UI_ICON_VIDEO_OFF,
                             NULL, snap->cam_enabled ? "Turn camera off" : "Turn camera on",
                             snap->cam_enabled, false, frame);
            call_action_icon(CALL_BAR_SCREEN_ID, UI_ICON_SCREEN_SHARE,
                             NULL, snap->screen_enabled ? "Stop sharing screen" : "Share screen",
                             snap->screen_enabled, false, frame);
            call_action_icon(CALL_BAR_BLUR_ID, UI_ICON_BLUR,
                             NULL, state->prefs.call_background_blur ? "Disable background blur" : "Enable background blur",
                             state->prefs.call_background_blur, false, frame);
            call_action_icon(CALL_BAR_RELAY_ID, UI_ICON_SHIELD,
                             NULL, c->relay_only_pref ? "Relay-only IP privacy: ON" : "Relay-only IP privacy: Auto",
                             c->relay_only_pref, false, frame);
            call_action_icon(CALL_BAR_DEVICES_ID, UI_ICON_SLIDERS,
                             NULL, "Audio & video devices", false, false, frame);
            call_action_icon(CALL_BAR_HANGUP_ID, UI_ICON_CLOSE,
                             "End", "Hang up call", false, true, frame);
        }
    }
}

static void huddle_panel_active(const AppState *state, Arena *frame) {
    const AppHuddle *h = &state->huddle;
    const AppHuddleRoom *room = app_huddle_find_channel(state, h->channel_id);
    const DirChannel *ch = dir_find_channel(&state->dir, h->channel_id);
    const char *ch_name = (ch != NULL && ch->name[0] != '\0') ? ch->name : "channel";

    CLAY({
        .id = CLAY_ID("HuddlePanelActive"),
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_M, THEME_PAD_M},
            .childGap = THEME_PAD_S,
        },
        .backgroundColor = THEME_SIDEBAR,
        .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
    }) {
        // Mandatory recording banner whenever any participant is recording.
        if (h->any_recording) {
            CLAY({
                .layout = {
                    .sizing = {.width = CLAY_SIZING_GROW(0)},
                    .padding = {THEME_PAD_M, THEME_PAD_M, 5, 5},
                    .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                    .childGap = THEME_PAD_S,
                },
                .backgroundColor = THEME_STATUS_ERROR,
                .cornerRadius = CLAY_CORNER_RADIUS(6),
            }) {
                icon_view(UI_ICON_RECORD, 14.0f, THEME_TEXT_ON_ACCENT, frame);
                CLAY_TEXT(CLAY_STRING("RECORDING IN PROGRESS - A participant is recording this huddle"),
                          CLAY_TEXT_CONFIG({
                              .fontId = FONT_ID_BOLD,
                              .fontSize = FONT_SIZE_SMALL,
                              .textColor = THEME_TEXT_ON_ACCENT,
                              .wrapMode = CLAY_TEXT_WRAP_NONE,
                          }));
            }
        }

        // Participant tiles grid.
        CLAY({
            .layout = {
                .sizing = {.width = CLAY_SIZING_GROW(0)},
                .childGap = THEME_PAD_S,
                .childAlignment = {.x = CLAY_ALIGN_X_CENTER},
            },
        }) {
            uint8_t count = (room != NULL) ? room->count : 0u;
            uint8_t shown = (count > 6u) ? 6u : count;
            for (uint8_t i = 0; i < shown; i++) {
                const ProtoHuddleMember *m = &room->members[i];
                const DirUser *u = dir_find_user(&state->dir, m->user_id);
                const char *uname = (u != NULL) ? dir_user_label(u) : "Member";
                bool speaking = (m->state_flags & PROTO_HUDDLE_SPEAKING) != 0 ||
                                (h->active_speaker_id != 0 && h->active_speaker_id == m->user_id);
                bool muted = (m->state_flags & PROTO_HUDDLE_MUTED) != 0;
                call_video_tile(state, u, str_from_cstr(uname), NULL, speaking, muted, frame);
            }
            if (count > shown) {
                call_pill(ui_frame_format(frame, "+%u more", (unsigned)(count - shown)),
                          THEME_INPUT_BG, THEME_TEXT);
            }
        }

        // Screen share indicator + live annotation clear icon.
        if (h->sharing_user_id != 0) {
            CLAY({
                .layout = {
                    .sizing = {.width = CLAY_SIZING_GROW(0)},
                    .padding = {THEME_PAD_M, THEME_PAD_M, 4, 4},
                    .childGap = THEME_PAD_S,
                    .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                },
                .backgroundColor = THEME_PANEL,
                .cornerRadius = CLAY_CORNER_RADIUS(6),
            }) {
                call_pill(str_from_cstr("SCREEN SHARE LIVE"), THEME_BUTTON, THEME_TEXT_ON_ACCENT);
                CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
                call_action_icon(HUDDLE_BAR_CLEAR_ANN_ID, UI_ICON_CLOSE, "Clear annotations",
                                 "Clear live screen annotations", false, false, frame);
            }
        }

        // On-device live captions rolling bar (opt-in, zero cloud).
        if (h->captions.enabled) {
            CLAY({
                .layout = {
                    .sizing = {.width = CLAY_SIZING_GROW(0)},
                    .layoutDirection = CLAY_TOP_TO_BOTTOM,
                    .padding = {THEME_PAD_M, THEME_PAD_M, 5, 5},
                    .childGap = 2,
                },
                .backgroundColor = THEME_PANEL,
                .cornerRadius = CLAY_CORNER_RADIUS(6),
            }) {
                if (h->captions.count == 0) {
                    CLAY_TEXT(CLAY_STRING("Live Captions (on-device): listening..."),
                              CLAY_TEXT_CONFIG({
                                  .fontId = FONT_ID_SMALL,
                                  .fontSize = FONT_SIZE_SMALL,
                                  .textColor = THEME_TEXT_DIM,
                                  .wrapMode = CLAY_TEXT_WRAP_NONE,
                              }));
                } else {
                    const CaptionLine *last = &h->captions.lines[h->captions.count - 1u];
                    StrSlice line = (last->speaker[0] != '\0')
                                        ? ui_frame_format(frame, "%s: %s", last->speaker, last->text)
                                        : str_from_cstr(last->text);
                    CLAY_TEXT(clay_str(line), CLAY_TEXT_CONFIG({
                        .fontId = FONT_ID_SMALL,
                        .fontSize = FONT_SIZE_SMALL,
                        .textColor = THEME_TEXT,
                        .wrapMode = CLAY_TEXT_WRAP_WORDS,
                    }));
                }
            }
        }

        // Huddle status + bare icon controls bar.
        CLAY({
            .layout = {
                .sizing = {.width = CLAY_SIZING_GROW(0)},
                .childGap = THEME_PAD_S,
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
        }) {
            CLAY_TEXT(clay_str(ui_frame_format(frame, "Huddle #%s (E2EE SFU)", ch_name)),
                      CLAY_TEXT_CONFIG({
                          .fontId = FONT_ID_BOLD,
                          .fontSize = FONT_SIZE_SMALL,
                          .textColor = THEME_STATUS_OK,
                          .wrapMode = CLAY_TEXT_WRAP_NONE,
                      }));
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
            bool muted = (h->self_flags & PROTO_HUDDLE_MUTED) != 0;
            bool video = (h->self_flags & PROTO_HUDDLE_VIDEO) != 0;
            bool screen = (h->self_flags & PROTO_HUDDLE_SCREEN) != 0;
            bool rec = (h->self_flags & PROTO_HUDDLE_RECORDING) != 0;
            call_action_icon(HUDDLE_BAR_MUTE_ID,
                             muted ? UI_ICON_MIC_OFF : UI_ICON_MIC,
                             NULL, muted ? "Unmute microphone" : "Mute microphone",
                             muted, false, frame);
            call_action_icon(HUDDLE_BAR_VIDEO_ID,
                             video ? UI_ICON_VIDEO : UI_ICON_VIDEO_OFF,
                             NULL, video ? "Turn camera off" : "Turn camera on",
                             video, false, frame);
            call_action_icon(HUDDLE_BAR_SCREEN_ID, UI_ICON_SCREEN_SHARE,
                             NULL, screen ? "Stop sharing screen" : "Share screen",
                             screen, false, frame);
            call_action_icon(HUDDLE_BAR_BLUR_ID, UI_ICON_BLUR,
                             NULL, state->prefs.call_background_blur ? "Disable background blur" : "Enable background blur",
                             state->prefs.call_background_blur, false, frame);
            call_action_icon(HUDDLE_BAR_CAPTIONS_ID, UI_ICON_CAPTIONS,
                             NULL, h->captions.enabled ? "Turn off live captions" : "Turn on live captions (on-device)",
                             h->captions.enabled, false, frame);
            call_action_icon(HUDDLE_BAR_RECORD_ID, UI_ICON_RECORD,
                             NULL, rec ? "Stop recording" : "Record huddle locally",
                             rec, rec, frame);
            if (h->thread_id != 0) {
                call_action_icon(HUDDLE_BAR_THREAD_ID, UI_ICON_THREAD,
                                 NULL, "Open huddle thread", false, false, frame);
            }
            call_action_icon(HUDDLE_BAR_LEAVE_ID, UI_ICON_CLOSE,
                             "Leave", "Leave huddle", false, true, frame);
        }
    }
}

void call_bar_layout(const AppState *state, Arena *frame) {
    if (state->huddle.is_joined) {
        huddle_panel_active(state, frame);
        return;
    }
    switch (state->call.state) {
    case CALL_STATE_IDLE:     return;
    case CALL_STATE_INCOMING: call_banner_incoming(state, frame); break;
    case CALL_STATE_OUTGOING: call_banner_outgoing(state, frame); break;
    case CALL_STATE_ACTIVE:   call_panel_active(state, frame); break;
    }
}
