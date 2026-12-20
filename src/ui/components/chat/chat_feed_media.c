#include "ui/components/chat/chat_feed_internal.h"

#include <math.h>

#include "ui/components/widgets/icon.h"
#include "ui/components/widgets/media_controls.h"
#include "ui/render/view.h"

#define ATT_MAX_W      ((float)APP_MEDIA_BOX_MAX_POINTS)
#define ATT_MAX_H      300.0f
#define ATT_DEFAULT_W  320.0f
#define ATT_DEFAULT_H  180.0f
#define ATT_MIN_SIDE   32.0f
#define ATT_CARD_W     380.0f
#define ATT_MIN_AVAIL  160.0f
#define ATT_BAR_H      34.0f
#define ATT_TITLE_H    20.0f
#define ATT_GAP        4.0f

typedef struct {
    bool has_box;
    bool has_title;
    float box_w;
    float box_h;
    float card_w;
} AttGeometry;

static AttGeometry chat_feed_att_geometry(const Attachment *att, float feed_width) {
    AttGeometry g = {0};
    float avail = fmaxf(feed_width - 4.0f * FEED_PAD, ATT_MIN_AVAIL);
    g.card_w = fminf(ATT_CARD_W, avail);
    g.has_box = att->kind == ATTACH_KIND_IMAGE || att->kind == ATTACH_KIND_VIDEO;
    g.has_title = att->kind == ATTACH_KIND_AUDIO;
    if (g.has_box) {
        bool has_hint = att->width > 0 && att->height > 0;
        float w = has_hint ? (float)att->width : ATT_DEFAULT_W;
        float h = has_hint ? (float)att->height : ATT_DEFAULT_H;
        float scale = fminf(1.0f, fminf(fminf(ATT_MAX_W, avail) / w, ATT_MAX_H / h));
        g.box_w = fmaxf(ATT_MIN_SIDE, floorf(w * scale));
        g.box_h = fmaxf(ATT_MIN_SIDE, floorf(h * scale));
    }
    return g;
}

float chat_feed_attachment_height(const Attachment *att, float feed_width) {
    AttGeometry g = chat_feed_att_geometry(att, feed_width);
    float height = ATT_BAR_H;
    if (g.has_box) {
        height += g.box_h + ATT_GAP;
    }
    if (g.has_title) {
        height += ATT_TITLE_H + ATT_GAP;
    }
    return height;
}

static StrSlice chat_feed_format_size(Arena *frame, uint64_t bytes) {
    if (bytes >= 1024u * 1024u) {
        return ui_frame_format(frame, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    }
    if (bytes >= 1024u) {
        return ui_frame_format(frame, "%.0f KB", (double)bytes / 1024.0);
    }
    return ui_frame_format(frame, "%u B", (unsigned)bytes);
}

static StrSlice chat_feed_att_status(const MediaEntry *entry, Arena *frame) {
    if (entry == NULL) {
        return str_from_cstr("Loading...");
    }
    switch (entry->state) {
    case MEDIA_ENTRY_NONE:
    case MEDIA_ENTRY_LOADING: return str_from_cstr("Loading...");
    case MEDIA_ENTRY_FETCHING: {
        uint64_t total = (entry->transfer_total > 0) ? entry->transfer_total : 1u;
        unsigned pct = (unsigned)((entry->transfer_done * 100u) / total);
        return ui_frame_format(frame, "Downloading %u%%", (pct > 100u) ? 100u : pct);
    }
    case MEDIA_ENTRY_FAILED:
        return str_from_cstr(entry->error == ERR_NOT_CONNECTED ? "Offline" : "Unavailable");
    case MEDIA_ENTRY_READY: return str_from_cstr("");
    }
    return str_from_cstr("");
}

static bool chat_feed_is_playing(const AppState *state, const Attachment *att) {
    return state->playback.is_active && attachment_sha_equal(state->playback.sha256, att->sha256);
}

static void chat_feed_att_box(const AppState *state, const ChatMessage *msg, uint32_t index,
                              const AttGeometry *g, Arena *frame) {
    const Attachment *att = &msg->attachment;
    const MediaEntry *entry = media_table_find_const(&state->media, att->sha256);
    bool is_playing = chat_feed_is_playing(state, att);
    void *texture = (entry != NULL) ? entry->texture : NULL;
    if (is_playing && state->playback.texture != NULL) {
        texture = state->playback.texture;
    }
    Clay_ElementId box_id = CLAY_IDI(CHAT_FEED_MEDIA_BOX_ID, index);
    bool is_hovered = Clay_PointerOver(box_id);
    Clay_ElementDeclaration box = {
        .id = box_id,
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(g->box_w), CLAY_SIZING_FIXED(g->box_h)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    };
    if (texture != NULL) {
        box.image.imageData = texture;
    } else {
        box.backgroundColor = THEME_INPUT_BG;
    }
    CLAY(box) {
        if (texture == NULL) {
            CLAY_TEXT(clay_str(chat_feed_att_status(entry, frame)), chat_feed_small_text(THEME_TEXT_DIM));
        } else if (att->kind == ATTACH_KIND_VIDEO && !media_controls_is_running(state, att)) {
            media_controls_play_disc(52.0f, is_hovered, frame);
        }
    }
}

static void chat_feed_att_player(const AppState *state, const ChatMessage *msg, uint32_t index, Arena *frame) {
    const Attachment *att = &msg->attachment;
    MediaControlsIds ids = {
        .play = CLAY_IDI(CHAT_FEED_MEDIA_PLAY_ID, index),
        .scrub = CLAY_IDI(CHAT_FEED_MEDIA_SCRUB_ID, index),
    };
    const MediaEntry *entry = media_table_find_const(&state->media, att->sha256);
    media_controls_layout(state, att, &ids, chat_feed_att_status(entry, frame), 28.0f, frame);
}

static void chat_feed_att_file_info(const Attachment *att, Arena *frame) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}, .clip = {.horizontal = true}}) {
        CLAY_TEXT(clay_str(attachment_name(att)), chat_feed_small_text(THEME_TEXT));
    }
    CLAY_TEXT(clay_str(chat_feed_format_size(frame, att->size)), chat_feed_small_text(THEME_TEXT_DIM));
}

void chat_feed_attachment(const AppState *state, const ChatMessage *msg, uint32_t index, float width,
                          Arena *frame) {
    const Attachment *att = &msg->attachment;
    AttGeometry g = chat_feed_att_geometry(att, width);
    bool is_playable = att->kind == ATTACH_KIND_AUDIO || att->kind == ATTACH_KIND_VIDEO;
    CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ATT_GAP}}) {
        if (g.has_box) {
            chat_feed_att_box(state, msg, index, &g, frame);
        }
        if (g.has_title) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(g.card_w), CLAY_SIZING_FIXED(ATT_TITLE_H)},
                             .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                  .clip = {.horizontal = true}}) {
                CLAY_TEXT(clay_str(attachment_name(att)), chat_feed_small_text(THEME_TEXT));
            }
        }
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_FIXED(g.card_w), CLAY_SIZING_FIXED(ATT_BAR_H)},
                .padding = {6, 6, 0, 0},
                .childGap = 8,
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = THEME_INPUT_BG,
            .cornerRadius = CLAY_CORNER_RADIUS(6),
        }) {
            if (is_playable) {
                chat_feed_att_player(state, msg, index, frame);
            } else {
                chat_feed_att_file_info(att, frame);
            }
            if (g.has_box) {
                icon_button(CLAY_IDI(CHAT_FEED_MEDIA_EXPAND_ID, index),
                            UI_ICON_EXPAND, 24.0f, false, frame);
            }
            chat_feed_button(CLAY_IDI(CHAT_FEED_MEDIA_SAVE_ID, index), str_from_cstr("Save"), false);
        }
    }
}
