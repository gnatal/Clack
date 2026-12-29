#include "ui/components/panels/call_bar.h"

#include "platform/plat_paths.h"
#include "ui/render/clay_util.h"
#include "ui/components/widgets/avatar.h"
#include "ui/components/widgets/icon.h"
#include "ui/theme/theme.h"
#include "ui/render/view.h"

#define CALL_TILE_HEIGHT 180.0f
#define CALL_TILE_WIDTH  280.0f
#define CALL_SCREEN_MIN_WIDTH 240.0f
#define CALL_SCREEN_MAX_WIDTH 640.0f
#define HUDDLE_MAX_TILES 6u
#define HUDDLE_CAPTION_LINES 3u

_Static_assert(UI_INK_MAX_POINTS == ANNOTATE_MAX_POINTS, "a drawn stroke must fit one ink stroke");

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

static UiInkStroke call_ink_from_stroke(const AnnotateStroke *stroke, int64_t now_ms) {
    uint32_t rgba = stroke->color_rgba;
    UiInkStroke ink = {.width = (float)stroke->width_px, .point_count = stroke->point_count};
    ink.color = (Clay_Color){(float)(rgba >> 24u), (float)((rgba >> 16u) & 0xFFu), (float)((rgba >> 8u) & 0xFFu),
                             (float)(rgba & 0xFFu) * annotate_stroke_alpha(stroke, now_ms)};
    for (uint32_t i = 0; i < ink.point_count; i++) {
        ink.points[i] = (SDL_FPoint){(float)stroke->points[i].x / 65535.0f, (float)stroke->points[i].y / 65535.0f};
    }
    return ink;
}

static const UiInkStroke *call_ink_strokes(const AnnotateCanvas *canvas, uint64_t artist_id, uint32_t *out_count,
                                           Arena *frame) {
    *out_count = 0;
    UiInkStroke *strokes = arena_alloc_array(frame, ANNOTATE_MAX_STROKES, sizeof(*strokes), _Alignof(UiInkStroke));
    if (strokes == NULL) {
        return NULL;
    }
    int64_t now_ms = (int64_t)SDL_GetTicks();
    for (uint32_t i = 0; i < ANNOTATE_MAX_STROKES; i++) {
        if (canvas->is_used[i] && canvas->strokes[i].sender_id == artist_id) {
            strokes[(*out_count)++] = call_ink_from_stroke(&canvas->strokes[i], now_ms);
        }
    }
    return strokes;
}

typedef struct {
    const char *id;
    uint32_t index;
    SDL_Texture *texture;
    float aspect;
    StrSlice label;
    uint64_t artist_id;
} CallScreenTile;

static void call_screen_tile(const AppState *state, const CallScreenTile *tile, Arena *frame) {
    UiCustom *picture = arena_alloc(frame, sizeof(*picture), _Alignof(UiCustom));
    if (picture == NULL) {
        return;
    }
    *picture = (UiCustom){.kind = UI_CUSTOM_SHARED_SCREEN};
    picture->data.shared_screen.texture = tile->texture;
    picture->data.shared_screen.strokes = call_ink_strokes(&state->call.annotations, tile->artist_id,
                                                           &picture->data.shared_screen.stroke_count, frame);
    CLAY({
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(CALL_SCREEN_MIN_WIDTH, CALL_SCREEN_MAX_WIDTH)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 4,
        },
    }) {
        CLAY({
            .id = Clay_GetElementIdWithIndex(clay_str(str_from_cstr(tile->id)), tile->index),
            .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}},
            .aspectRatio = {tile->aspect},
            .custom = {.customData = picture},
        }) {}
        CLAY_TEXT(clay_str(tile->label), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static float call_aspect(uint32_t width, uint32_t height) {
    return (width > 0 && height > 0) ? (float)width / (float)height : 16.0f / 9.0f;
}

static void call_remote_tile(const AppState *state, Arena *frame) {
    const AppCall *c = &state->call;
    if (c->snap.has_remote_screen && c->remote_tex != NULL) {
        CallScreenTile tile = {
            .id = CALL_BAR_SHARED_SCREEN_ID,
            .texture = c->remote_tex,
            .aspect = call_aspect(c->remote_tex_w, c->remote_tex_h),
            .label = ui_frame_format(frame, "%s's screen", call_peer_name(state)),
            .artist_id = state->self_user_id,
        };
        call_screen_tile(state, &tile, frame);
        return;
    }
    call_video_tile(state, dir_find_user(&state->dir, c->peer_user_id), str_from_cstr(call_peer_name(state)),
                    c->snap.has_remote_video ? c->remote_tex : NULL,
                    c->snap.is_remote_speaking || c->peer_is_speaking, c->peer_is_muted, frame);
}

static void call_local_tile(const AppState *state, Arena *frame) {
    const AppCall *c = &state->call;
    if (c->snap.screen_enabled && c->local_tex != NULL) {
        CallScreenTile tile = {
            .id = CALL_BAR_OWN_SCREEN_ID,
            .texture = c->local_tex,
            .aspect = call_aspect(c->local_tex_w, c->local_tex_h),
            .label = str_from_cstr("You (Screen)"),
            .artist_id = c->peer_user_id,
        };
        call_screen_tile(state, &tile, frame);
        return;
    }
    call_video_tile(state, dir_find_user(&state->dir, state->self_user_id), str_from_cstr("You"),
                    c->snap.cam_enabled ? c->local_tex : NULL, c->snap.is_local_speaking, c->snap.is_muted, frame);
}

static void call_drawing_tools(const AppState *state, Arena *frame) {
    bool is_on = state->call.is_draw_tool_on;
    if (app_call_can_draw(state)) {
        call_action_icon(CALL_BAR_DRAW_ID, UI_ICON_PENCIL, NULL,
                         is_on ? "Stop drawing" : "Draw on the shared screen", is_on, false, frame);
    }
    if (app_call_has_drawings(state)) {
        call_action_icon(CALL_BAR_CLEAR_DRAWINGS_ID, UI_ICON_CLOSE, "Clear",
                         "Clear the drawings on the shared screen", false, false, frame);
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
        CLAY({
            .layout = {
                .sizing = {.width = CLAY_SIZING_GROW(0)},
                .childGap = THEME_PAD_M,
                .childAlignment = {.x = CLAY_ALIGN_X_CENTER},
            },
        }) {
            call_remote_tile(state, frame);
            call_local_tile(state, frame);
        }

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

            bool is_screen_on = snap->screen_enabled || snap->is_screen_starting;
            call_drawing_tools(state, frame);
            call_action_icon(CALL_BAR_MUTE_ID,
                             snap->is_muted ? UI_ICON_MIC_OFF : UI_ICON_MIC,
                             NULL, snap->is_muted ? "Unmute microphone" : "Mute microphone",
                             snap->is_muted, false, frame);
            call_action_icon(CALL_BAR_CAM_ID,
                             snap->cam_enabled ? UI_ICON_VIDEO : UI_ICON_VIDEO_OFF,
                             NULL, snap->cam_enabled ? "Turn camera off" : "Turn camera on",
                             snap->cam_enabled, false, frame);
            call_action_icon(CALL_BAR_SCREEN_ID, UI_ICON_SCREEN_SHARE,
                             NULL, is_screen_on ? "Stop sharing screen" : "Share screen",
                             is_screen_on, false, frame);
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

static bool huddle_member_is_sharing(const AppState *state, const ProtoHuddleMember *member) {
    const AppHuddleVideo *video = app_huddle_video(state, member->user_id);
    return video != NULL && video->has_video && video->is_screen && video->texture != NULL;
}

static void huddle_member_tile(const AppState *state, const ProtoHuddleMember *member, uint32_t index, Arena *frame) {
    const AppHuddle *h = &state->huddle;
    bool is_self = member->user_id == state->self_user_id;
    const DirUser *user = dir_find_user(&state->dir, member->user_id);
    const char *name = (user != NULL) ? dir_user_label(user) : "Member";
    const AppHuddleVideo *video = app_huddle_video(state, member->user_id);
    if (huddle_member_is_sharing(state, member)) {
        CallScreenTile tile = {
            .id = HUDDLE_BAR_SHARED_SCREEN_ID,
            .index = index,
            .texture = video->texture,
            .aspect = call_aspect(video->width, video->height),
            .label = is_self ? str_from_cstr("You (Screen)") : ui_frame_format(frame, "%s's screen", name),
        };
        call_screen_tile(state, &tile, frame);
        return;
    }
    bool is_speaking = is_self ? h->snap.is_local_speaking : h->active_speaker_id == member->user_id;
    uint8_t flags = is_self ? h->self_flags : member->state_flags;
    call_video_tile(state, user, str_from_cstr(is_self ? "You" : name),
                    (video != NULL && video->has_video) ? video->texture : NULL, is_speaking,
                    (flags & PROTO_HUDDLE_MUTED) != 0, frame);
}

static void huddle_member_tiles(const AppState *state, const AppHuddleRoom *room, Arena *frame) {
    uint8_t count = (room != NULL) ? room->count : 0u;
    uint8_t shown = 0;
    for (uint32_t pass = 0; pass < 2u; pass++) {
        bool wants_screens = pass == 0;
        for (uint8_t i = 0; i < count && shown < HUDDLE_MAX_TILES; i++) {
            if (huddle_member_is_sharing(state, &room->members[i]) == wants_screens) {
                huddle_member_tile(state, &room->members[i], i, frame);
                shown++;
            }
        }
    }
    if (count > shown) {
        call_pill(ui_frame_format(frame, "+%u more", (unsigned)(count - shown)), THEME_INPUT_BG, THEME_TEXT);
    }
}

static void huddle_media_status(const AppHuddle *h) {
    if (h->is_media_running) {
        return;
    }
    call_pill(str_from_cstr(h->has_media_failed ? "No sound: could not reach the media relay" : "Connecting sound..."),
              h->has_media_failed ? THEME_STATUS_ERROR : THEME_INPUT_BG,
              h->has_media_failed ? THEME_TEXT_ON_ACCENT : THEME_TEXT_DIM);
}

static const char *huddle_captions_hint(AppCaptionStatus status) {
    switch (status) {
    case APP_CAPTIONS_IDLE:       return "Live captions start when the sound connects.";
    case APP_CAPTIONS_LISTENING:  return "Live captions (on this device): listening...";
    case APP_CAPTIONS_NO_PROGRAM:
        if (plat_current_os() == PLAT_OS_WINDOWS) {
            return "Live captions are not available on Windows yet.";
        }
        return "Live captions need whisper-cli. Install whisper.cpp, then turn captions off and on.";
    case APP_CAPTIONS_NO_MODEL:   return "Live captions need a speech model (a ggml .bin file).";
    case APP_CAPTIONS_FAILED:     return "whisper-cli could not read the speech. Try another speech model.";
    }
    return "";
}

static void huddle_caption_text(StrSlice text, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_WORDS,
    }));
}

static void huddle_captions_panel(const AppHuddle *h, Arena *frame) {
    bool is_model_problem = h->caption_status == APP_CAPTIONS_NO_MODEL || h->caption_status == APP_CAPTIONS_FAILED;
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
        uint32_t count = h->captions.count;
        uint32_t first = (count > HUDDLE_CAPTION_LINES) ? count - HUDDLE_CAPTION_LINES : 0u;
        for (uint32_t i = first; i < count; i++) {
            const CaptionLine *line = &h->captions.lines[i];
            huddle_caption_text(ui_frame_format(frame, "%s: %s", line->speaker, line->text), THEME_TEXT);
        }
        if (count == 0 || is_model_problem) {
            huddle_caption_text(str_from_cstr(huddle_captions_hint(h->caption_status)), THEME_TEXT_DIM);
        }
        if (is_model_problem) {
            call_action_icon(HUDDLE_BAR_CAPTIONS_MODEL_ID, UI_ICON_PLUS, "Choose speech model", NULL, false, false,
                             frame);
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

        CLAY({
            .layout = {
                .sizing = {.width = CLAY_SIZING_GROW(0)},
                .childGap = THEME_PAD_S,
                .childAlignment = {.x = CLAY_ALIGN_X_CENTER},
            },
        }) {
            huddle_member_tiles(state, room, frame);
        }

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
            }
        }

        if (h->captions.enabled) {
            huddle_captions_panel(h, frame);
        }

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
            huddle_media_status(h);
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
            bool muted = (h->self_flags & PROTO_HUDDLE_MUTED) != 0;
            bool video = (h->self_flags & PROTO_HUDDLE_VIDEO) != 0;
            bool screen = (h->self_flags & PROTO_HUDDLE_SCREEN) != 0 || h->snap.is_screen_starting;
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
        if (state->call.state == CALL_STATE_INCOMING) {
            call_banner_incoming(state, frame);
        }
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
