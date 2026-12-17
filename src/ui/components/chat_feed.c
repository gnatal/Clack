// Virtualized message feed.
//
// Only rows overlapping the viewport (plus an overscan band) become Clay
// elements; two fixed-height spacers stand in for the rest, so a frame costs
// the same with 20 or 1000 loaded messages. Row heights come from the last
// time a row was laid out (ChatMessage.height) or, before that, an estimate.
// After each frame, ui_feed_layout_info() reports the real heights, which
// app_feed_after_layout() caches, re-laying out with an anchor when they
// differ so the content does not jump.

#include "ui/components/chat_feed.h"

#include <math.h>
#include <stdalign.h>
#include <time.h>

#include "ui/clay_util.h"
#include "ui/components/avatar.h"
#include "ui/components/icon.h"
#include "ui/components/media_controls.h"
#include "ui/receipts.h"
#include "ui/rich_view.h"
#include "ui/syntax_hl.h"
#include "ui/theme.h"
#include "ui/unread.h"
#include "ui/view.h"
#include "ui/virtual_list.h"

// Messages from the same author closer together than this share one header.
#define GROUP_WINDOW_MS (5 * 60 * 1000)
#define FEED_PAD        ((float)THEME_PAD_M)
#define FEED_OVERSCAN   400.0f
// Keeps auto-scroll on when the user is within this distance of the bottom.
#define FEED_BOTTOM_SLACK 24.0f
// Used before the first layout reports the real feed size.
#define FEED_DEFAULT_WIDTH    600.0f
#define FEED_DEFAULT_VIEWPORT 2000.0f
// Estimate inputs (points), tuned for FONT_SIZE_BODY.
#define FEED_EST_CHAR_WIDTH 7.6f
#define FEED_EST_LINE       20.0f
#define FEED_EST_HEADER     32.0f
#define FEED_AVATAR_SIZE    24.0f  // Next to the author name (Part 5).
#define FEED_ROW_GAP        3.0f

// Attachments (points). Boxes are sized from the sender's width/height hints
// so a row keeps its height while the picture loads.
#define ATT_MAX_W      ((float)APP_MEDIA_BOX_MAX_POINTS)  // Media is decoded for this.
#define ATT_MAX_H      300.0f
#define ATT_DEFAULT_W  320.0f
#define ATT_DEFAULT_H  180.0f
#define ATT_MIN_SIDE   32.0f
#define ATT_CARD_W     380.0f
#define ATT_MIN_AVAIL  160.0f
#define ATT_BAR_H      34.0f
#define ATT_TITLE_H    20.0f
#define ATT_GAP        4.0f
#define ATT_BUTTON_H   24.0f

// Reaction chips (points).
#define CHIP_H         26.0f
#define CHIP_GAP       4.0f
#define CHIP_GLYPH     16.0f
#define CHIP_PAD_X     7.0f
#define CHIP_INNER_GAP 5.0f

// What the most recent layout drew: read back by ui_feed_layout_info().
typedef struct {
    size_t first;
    size_t end;
    size_t count;
    const float *heights;  // Frame arena; valid until the frame is reset.
} FeedLastLayout;

static FeedLastLayout g_last = {0};
static bool g_show_jump_pill = false;

// Part 14A: per-frame markers computed once in chat_feed_rows.
#define FEED_SEEN_MAX_NAMES 4u
typedef struct {
    size_t divider;      // Row the "New messages" divider sits above (UNREAD_NO_DIVIDER: none).
    size_t seen_row;     // Row that shows "Seen by" (SIZE_MAX: none).
    StrSlice seen_text;
    bool show_jump_pill; // The first unread row is above the viewport.
} FeedMarks;

// ===========================================================================
// Geometry
// ===========================================================================

static Clay_ElementId chat_feed_id(void) {
    return Clay_GetElementId(CLAY_STRING(CHAT_FEED_ID));
}

// Width of the feed in the previous layout (rows are measured at it).
static float chat_feed_width(void) {
    Clay_ElementData data = Clay_GetElementData(chat_feed_id());
    if (!data.found || data.boundingBox.width <= 0.0f) {
        return FEED_DEFAULT_WIDTH;
    }
    return data.boundingBox.width;
}

// Width message bodies wrap at (the row's content width).
static float chat_feed_text_width(float feed_width) {
    return fmaxf(feed_width - 4.0f * FEED_PAD, 50.0f);
}

static bool chat_feed_starts_group(const ChatMessage *prev, const ChatMessage *msg) {
    if (prev == NULL || prev->author_id != msg->author_id) {
        return true;
    }
    int64_t gap = msg->sent_at_ms - prev->sent_at_ms;
    return gap < 0 || gap > GROUP_WINDOW_MS;
}

typedef struct {
    bool has_box;    // Images and videos: a picture area.
    bool has_title;  // Audio: a name line above the controls.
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

static float chat_feed_att_height(const AttGeometry *g) {
    float height = ATT_BAR_H;
    if (g->has_box) {
        height += g->box_h + ATT_GAP;
    }
    if (g->has_title) {
        height += ATT_TITLE_H + ATT_GAP;
    }
    return height;
}

static float chat_feed_estimate(const ChatMessage *msg, bool has_header, float width) {
    float text_width = width - 4.0f * FEED_PAD;
    if (text_width < 50.0f) {
        text_width = 50.0f;
    }
    float height = 3.0f;
    size_t body_len = msg->body_slice.len;
    if (body_len > 0) {
        float chars_per_line = text_width / FEED_EST_CHAR_WIDTH;
        float lines = 1.0f + (float)body_len / chars_per_line;
        height += floorf(lines) * FEED_EST_LINE;
    }
    if (msg->has_attachment) {
        AttGeometry g = chat_feed_att_geometry(&msg->attachment, width);
        height += chat_feed_att_height(&g) + ((body_len > 0) ? FEED_ROW_GAP : 0.0f);
    }
    if (msg->reaction_count > 0) {
        height += CHIP_H + FEED_ROW_GAP;  // Usually one line of chips.
    }
    return has_header ? height + FEED_EST_HEADER : height;
}

// Heights of every loaded row at `width`: measured where known, else estimated.
static float *chat_feed_heights(const MessageWindow *window, float width, Arena *frame) {
    size_t count = (window->count > 0) ? window->count : 1;
    float *heights = arena_alloc_array(frame, count, sizeof(float), alignof(float));
    if (heights == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < window->count; i++) {
        const ChatMessage *msg = &window->items[i];
        const ChatMessage *prev = (i > 0) ? &window->items[i - 1] : NULL;
        bool is_measured = msg->height > 0.0f && msg->height_width == width;
        heights[i] = is_measured ? msg->height
                                 : chat_feed_estimate(msg, chat_feed_starts_group(prev, msg), width);
    }
    return heights;
}

static float chat_feed_max_scroll(Clay_ScrollContainerData *data) {
    float max_scroll = data->contentDimensions.height - data->scrollContainerDimensions.height;
    return (max_scroll > 0.0f) ? max_scroll : 0.0f;
}

// ===========================================================================
// Rows
// ===========================================================================

static StrSlice chat_feed_format_time(Arena *frame, int64_t sent_at_ms) {
    // sent_at comes from the hub and is untrusted: any value must be safe.
    time_t secs = (time_t)(sent_at_ms / 1000);
    struct tm local = {0};
    if (localtime_r(&secs, &local) == NULL) {
        return str_from_cstr("--:--");
    }
    char *buf = arena_alloc(frame, 32, 1);
    if (buf == NULL) {
        return str_from_cstr("");
    }
    time_t now = time(NULL);
    struct tm today = {0};
    localtime_r(&now, &today);
    bool is_today = local.tm_year == today.tm_year && local.tm_yday == today.tm_yday;
    size_t len = strftime(buf, 32, is_today ? "%H:%M" : "%b %d, %H:%M", &local);
    return str_make(buf, len);
}

// Avatar, display name (or @name), the @name when they differ, and the time.
// Looked up at draw time, so a renamed user's past messages update too.
static void chat_feed_header(const AppState *state, const ChatMessage *msg, Arena *frame) {
    bool is_self = msg->author_id == state->self_user_id;
    bool is_compact = state->prefs.density == UI_DENSITY_COMPACT;
    const DirUser *user = dir_find_user(&state->dir, msg->author_id);
    StrSlice label = (user != NULL) ? str_from_cstr(dir_user_label(user))
                                    : mw_msg_author(&state->window, msg);
    float av_size = is_compact ? 18.0f : FEED_AVATAR_SIZE;
    CLAY({.layout = {.childGap = is_compact ? 6 : 8, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        avatar_view(state, user, av_size, false, frame);
        rich_view_inline(state, label, FONT_ID_BOLD, is_self ? THEME_ACCENT_SELF : THEME_ACCENT_PEER, frame);
        if (user != NULL && user->display_name[0] != '\0') {
            CLAY_TEXT(clay_str(ui_frame_format(frame, "@%s", user->name)), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT_DIM,
            }));
        }
        StrSlice time_text = chat_feed_format_time(frame, msg->sent_at_ms);
        if (time_text.len > 0) {
            CLAY_TEXT(clay_str(time_text), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT_DIM,
            }));
        }
        if (msg->delivery == MSG_DELIVERY_PENDING) {
            CLAY_TEXT(CLAY_STRING("Sending..."), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT_DIM,
            }));
        } else if (msg->delivery == MSG_DELIVERY_QUEUED) {
            CLAY_TEXT(CLAY_STRING("Sending when reconnected..."), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_STATUS_WAIT,
            }));
        } else if (msg->delivery == MSG_DELIVERY_FAILED) {
            CLAY_TEXT(CLAY_STRING("Failed to send"), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_STATUS_ERROR,
            }));
        }
        if (msg->edited_at_ms > 0 && !msg->is_deleted) {
            CLAY_TEXT(CLAY_STRING("(edited)"), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT_DIM,
            }));
        }
        if (msg->parent_id != 0 && msg->broadcast_to_channel) {
            CLAY_TEXT(CLAY_STRING("replied to a thread"), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_LINK,
            }));
        }
    }
}

// ===========================================================================
// Attachments
// ===========================================================================

static Clay_TextElementConfig *chat_feed_small_text(Clay_Color color) {
    return CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_NONE,
    });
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

// What to show while a picture is not displayable; empty when READY.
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

static void chat_feed_button(Clay_ElementId id, StrSlice label, bool is_primary) {
    CLAY({.id = id}) {
        bool hovered = Clay_Hovered();  // Inside the wrapper: this button, not its parent.
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(ATT_BUTTON_H)},
                .padding = {10, 10, 0, 0},
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = hovered ? THEME_BUTTON_HOVER : (is_primary ? THEME_BUTTON : THEME_BUTTON_QUIET),
            .cornerRadius = CLAY_CORNER_RADIUS(6),
        }) {
            CLAY_TEXT(clay_str(label),
                      chat_feed_small_text((hovered || is_primary) ? THEME_TEXT_ON_ACCENT : THEME_TEXT));
        }
    }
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
    Clay_ElementDeclaration box = {
        .id = CLAY_IDI(CHAT_FEED_MEDIA_BOX_ID, index),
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
        bool is_hovered = Clay_Hovered();
        if (texture == NULL) {
            CLAY_TEXT(clay_str(chat_feed_att_status(entry, frame)), chat_feed_small_text(THEME_TEXT_DIM));
        } else if (att->kind == ATTACH_KIND_VIDEO && !media_controls_is_running(state, att)) {
            media_controls_play_disc(52.0f, is_hovered, frame);  // Click anywhere on it plays.
        }
    }
}

// Play/pause, a progress bar that seeks when clicked, and the time.
static void chat_feed_att_player(const AppState *state, const ChatMessage *msg, uint32_t index, Arena *frame) {
    const Attachment *att = &msg->attachment;
    MediaControlsIds ids = {
        .play = CLAY_IDI(CHAT_FEED_MEDIA_PLAY_ID, index),
        .scrub = CLAY_IDI(CHAT_FEED_MEDIA_SCRUB_ID, index),
    };
    const MediaEntry *entry = media_table_find_const(&state->media, att->sha256);
    media_controls_layout(state, att, &ids, chat_feed_att_status(entry, frame), 28.0f, frame);
}

// Name and size of a picture or plain file.
static void chat_feed_att_file_info(const Attachment *att, Arena *frame) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}, .clip = {.horizontal = true}}) {
        CLAY_TEXT(clay_str(attachment_name(att)), chat_feed_small_text(THEME_TEXT));
    }
    CLAY_TEXT(clay_str(chat_feed_format_size(frame, att->size)), chat_feed_small_text(THEME_TEXT_DIM));
}

static void chat_feed_attachment(const AppState *state, const ChatMessage *msg, uint32_t index, float width,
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

// ===========================================================================
// Reactions
// ===========================================================================

static float chat_feed_chip_width(StrSlice count_text) {
    float count_w = 8.0f * (float)count_text.len;  // Digits of the small font, generously.
    return 2.0f * CHIP_PAD_X + CHIP_GLYPH + CHIP_INNER_GAP + count_w;
}

static void chat_feed_chip(const AppState *state, const MsgReaction *r, uint32_t id_index, StrSlice count_text,
                           Arena *frame) {
    Clay_Color idle = r->is_mine ? THEME_ROW_ACTIVE : THEME_INPUT_BG;
    CLAY({
        .id = CLAY_IDI(CHAT_FEED_REACTION_ID, id_index),
        .layout = {
            .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(CHIP_H)},
            .padding = {(uint16_t)CHIP_PAD_X, (uint16_t)CHIP_PAD_X, 0, 0},
            .childGap = (uint16_t)CHIP_INNER_GAP,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = Clay_Hovered() ? THEME_BUTTON_QUIET : idle,
        .cornerRadius = CLAY_CORNER_RADIUS(CHIP_H / 2.0f),
    }) {
        rich_view_glyph(state, str_from_cstr(r->name), CHIP_GLYPH, frame);
        CLAY_TEXT(clay_str(count_text),
                  chat_feed_small_text(r->is_mine ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT_DIM));
    }
}

// Chips wrap onto as many lines as the row needs (Clay rows never wrap).
static void chat_feed_reactions(const AppState *state, const ChatMessage *msg, uint32_t index, float width,
                                Arena *frame) {
    float avail = fmaxf(width - 4.0f * FEED_PAD, 120.0f);
    uint32_t slot = 0;
    CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)CHIP_GAP}}) {
        while (slot < msg->reaction_count) {
            CLAY({.layout = {.childGap = (uint16_t)CHIP_GAP}}) {
                float used = 0.0f;
                do {
                    const MsgReaction *r = mw_msg_reaction(&state->window, msg, slot);
                    if (r == NULL) {
                        slot = msg->reaction_count;
                        break;
                    }
                    StrSlice count_text = ui_frame_format(frame, "%u", (unsigned)r->count);
                    used += chat_feed_chip_width(count_text) + CHIP_GAP;
                    chat_feed_chip(state, r, index * UI_HIT_REACTION_STRIDE + slot, count_text, frame);
                    slot++;
                } while (slot < msg->reaction_count &&
                         used + chat_feed_chip_width(str_from_cstr("000")) <= avail);
            }
        }
    }
}

static void chat_feed_action_btn(Clay_ElementId id, const char *label, bool is_danger) {
    CLAY({.id = id}) {
        bool hovered = Clay_Hovered();  // Inside the wrapper: this button, not its parent.
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(ATT_BUTTON_H)},
                .padding = {8, 8, 0, 0},
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = hovered ? (is_danger ? THEME_STATUS_ERROR : THEME_BUTTON_HOVER) : THEME_MODAL,
            .cornerRadius = CLAY_CORNER_RADIUS(5),
        }) {
            CLAY_TEXT(clay_str(str_from_cstr(label)),
                      chat_feed_small_text(hovered ? THEME_TEXT_ON_ACCENT : THEME_TEXT));
        }
    }
}

// A square hover-bar button holding an icon (Slack-style quick action).
static void chat_feed_icon_btn(Clay_ElementId id, UiIconKind kind, Arena *frame) {
    CLAY({.id = id}) {
        bool hovered = Clay_Hovered();
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_FIXED(ATT_BUTTON_H), CLAY_SIZING_FIXED(ATT_BUTTON_H)},
                .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = hovered ? THEME_BUTTON_QUIET : THEME_MODAL,
            .cornerRadius = CLAY_CORNER_RADIUS(5),
        }) {
            icon_view(kind, ATT_BUTTON_H * 0.62f, hovered ? THEME_TEXT : THEME_TEXT_DIM, frame);
        }
    }
}

// A full-width row of the overflow dropdown: left-aligned label, hover tint.
static void chat_feed_menu_item(Clay_ElementId id, const char *label, bool is_danger) {
    // Clay_Hovered() reports on the currently open element, so it must be
    // asked inside this item's own wrapper, not before it (that would be the
    // whole menu, lighting every row at once).
    CLAY({.id = id, .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {
        bool hovered = Clay_Hovered();
        Clay_Color idle_text = is_danger ? THEME_STATUS_ERROR : THEME_TEXT;
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ATT_BUTTON_H)},
                .padding = {10, 10, 0, 0},
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = hovered ? (is_danger ? THEME_STATUS_ERROR : THEME_BUTTON_HOVER) : THEME_MODAL,
            .cornerRadius = CLAY_CORNER_RADIUS(5),
        }) {
            CLAY_TEXT(clay_str(str_from_cstr(label)),
                      chat_feed_small_text(hovered ? THEME_TEXT_ON_ACCENT : idle_text));
        }
    }
}

// Everything that is not one of the four quick actions lives here.
static void chat_feed_more_menu(uint32_t index, bool is_own, bool is_pinned, bool is_saved) {
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_FIT(.min = 160), CLAY_SIZING_FIT(0)},
            .padding = {4, 4, 4, 4},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 2,
        },
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        chat_feed_menu_item(CLAY_IDI(CHAT_FEED_PIN_ID, index), is_pinned ? "Unpin" : "Pin", false);
        chat_feed_menu_item(CLAY_IDI(CHAT_FEED_SAVE_LATER_ID, index),
                            is_saved ? "Saved for later" : "Save for later", false);
        chat_feed_menu_item(CLAY_IDI(CHAT_FEED_REMIND_ID, index), "Remind me", false);
        chat_feed_menu_item(CLAY_IDI(CHAT_FEED_MARK_UNREAD_ID, index), "Mark unread", false);
        chat_feed_menu_item(CLAY_IDI(CHAT_FEED_COPY_LINK_ID, index), "Copy link", false);
        chat_feed_menu_item(CLAY_IDI(CHAT_FEED_QUOTE_ID, index), "Quote", false);
        chat_feed_menu_item(CLAY_IDI(CHAT_FEED_TRANSLATE_ID, index), "Translate", false);
        if (is_own) {
            chat_feed_menu_item(CLAY_IDI(CHAT_FEED_EDIT_ID, index), "Edit", false);
            chat_feed_menu_item(CLAY_IDI(CHAT_FEED_DELETE_ID, index), "Delete", true);
        } else {
            chat_feed_menu_item(CLAY_IDI(CHAT_FEED_REPORT_ID, index), "Report message", true);  // Part 21.
        }
    }
}

// Shown over the row's top-right corner while hovered. Floats so row height
// never changes on hover. Four icon quick actions (React, Thread, Forward,
// vertical dots);
// the rest open in a dropdown under the bar.
static void chat_feed_hover_actions(uint32_t index, bool is_own, bool allow_reply, bool is_pinned,
                                    bool is_saved, bool show_more, Arena *frame) {
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 4,
            .childAlignment = {.x = CLAY_ALIGN_X_RIGHT},
        },
        .floating = {
            .attachTo = CLAY_ATTACH_TO_PARENT,
            .attachPoints = {.element = CLAY_ATTACH_POINT_RIGHT_TOP, .parent = CLAY_ATTACH_POINT_RIGHT_TOP},
            .offset = {-8.0f, 2.0f},
            .zIndex = show_more ? 4 : 2,
            .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH,
            .clipTo = CLAY_CLIP_TO_ATTACHED_PARENT,
        },
    }) {
        CLAY({
            .layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)},
                       .padding = {2, 2, 2, 2},
                       .childGap = 2,
                       .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
            .backgroundColor = THEME_MODAL,
            .cornerRadius = CLAY_CORNER_RADIUS(6),
            .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        }) {
            chat_feed_icon_btn(CLAY_IDI(CHAT_FEED_ADD_REACTION_ID, index), UI_ICON_ADD_REACTION, frame);
            if (allow_reply) {
                chat_feed_icon_btn(CLAY_IDI(CHAT_FEED_REPLY_ID, index), UI_ICON_THREAD, frame);
            }
            chat_feed_icon_btn(CLAY_IDI(CHAT_FEED_FORWARD_ID, index), UI_ICON_FORWARD, frame);
            chat_feed_icon_btn(CLAY_IDI(CHAT_FEED_MORE_ID, index), UI_ICON_MORE_VERTICAL, frame);
        }
        if (show_more) {
            chat_feed_more_menu(index, is_own, is_pinned, is_saved);
        }
    }
}

static void chat_feed_snippet_line(SyntaxLang lang, StrSlice line, const UiTheme *theme) {
    SyntaxToken tokens[64];
    size_t count = syntax_hl_tokenize(lang, line, tokens, 64u);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 0},
          .clip = {.horizontal = true}}) {
        if (count == 0 || line.len == 0) {
            CLAY_TEXT(CLAY_STRING(" "), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_MONO,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = theme->text,
                .wrapMode = CLAY_TEXT_WRAP_NONE,
            }));
            return;
        }
        for (size_t i = 0; i < count; i++) {
            StrSlice slice = str_make(line.ptr + tokens[i].start, tokens[i].len);
            CLAY_TEXT(clay_str(slice), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_MONO,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = syntax_hl_color(tokens[i].kind, theme),
                .wrapMode = CLAY_TEXT_WRAP_NONE,
            }));
        }
    }
}

static void chat_feed_snippet_card(const AppState *state, const ChatMessage *msg,
                                   const SnippetMeta *meta, uint32_t index, float width,
                                   Arena *frame) {
    const AppSnippetCacheEntry *entry = app_prod_snippet_lookup(state, msg->attachment.sha256);
    bool is_expanded = (entry != NULL) && entry->is_expanded;
    float card_w = fminf(560.0f, fmaxf(width - 4.0f * FEED_PAD, 220.0f));
    const UiTheme *theme = ui_theme_active();
    StrSlice title = (meta->title[0] != '\0') ? str_from_cstr(meta->title)
                                              : str_from_cstr(msg->attachment.name);
    StrSlice meta_lbl = ui_frame_format(frame, "[%s]  %u lines",
                                        syntax_hl_lang_name(meta->lang),
                                        (unsigned)meta->line_count);
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(card_w), CLAY_SIZING_FIT(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
        .backgroundColor = THEME_CODE_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(8),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        // Header bar
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                .padding = {10, 10, 6, 6},
                .childGap = 8,
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = THEME_INPUT_BG,
            .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
        }) {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                             .layoutDirection = CLAY_TOP_TO_BOTTOM,
                             .childGap = 1},
                  .clip = {.horizontal = true}}) {
                CLAY_TEXT(clay_str(title), CLAY_TEXT_CONFIG({
                    .fontId = FONT_ID_SMALL_BOLD,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = THEME_TEXT,
                    .wrapMode = CLAY_TEXT_WRAP_NONE,
                }));
                CLAY_TEXT(clay_str(meta_lbl), chat_feed_small_text(THEME_TEXT_DIM));
            }
            chat_feed_button(CLAY_IDI(CHAT_FEED_SNIPPET_TOGGLE_ID, index),
                             str_from_cstr(is_expanded ? "Collapse" : "Expand"), false);
            chat_feed_button(CLAY_IDI(CHAT_FEED_SNIPPET_COPY_ID, index),
                             str_from_cstr("Copy"), false);
            chat_feed_button(CLAY_IDI(CHAT_FEED_SNIPPET_SAVE_ID, index),
                             str_from_cstr("Save"), false);
        }
        // Body
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                .padding = {10, 10, 8, 8},
                .layoutDirection = CLAY_TOP_TO_BOTTOM,
                .childGap = 2,
            },
        }) {
            if (entry == NULL || entry->is_loading) {
                CLAY_TEXT(CLAY_STRING("Decrypting snippet..."), chat_feed_small_text(THEME_TEXT_DIM));
            } else if (entry->has_failed || entry->text == NULL) {
                CLAY_TEXT(CLAY_STRING("Could not load snippet contents."),
                          chat_feed_small_text(THEME_TEXT_DIM));
            } else {
                uint32_t max_lines = is_expanded ? SNIPPET_EXPANDED_MAX_LINES : SNIPPET_COLLAPSED_LINES;
                const char *p = entry->text;
                const char *end = entry->text + entry->text_len;
                uint32_t shown = 0;
                while (p < end && shown < max_lines) {
                    const char *nl = memchr(p, '\n', (size_t)(end - p));
                    size_t llen = (nl != NULL) ? (size_t)(nl - p) : (size_t)(end - p);
                    if (llen > 0 && p[llen - 1u] == '\r') {
                        llen--;
                    }
                    chat_feed_snippet_line(meta->lang, str_make(p, llen), theme);
                    shown++;
                    p = (nl != NULL) ? (nl + 1) : end;
                }
                if (p < end) {
                    CLAY_TEXT(CLAY_STRING("... (click Expand to view more)"),
                              chat_feed_small_text(THEME_TEXT_DIM));
                }
            }
        }
    }
}

static void chat_feed_translation_card(const AppTranslationEntry *tr, uint32_t index, float width,
                                       Arena *frame) {
    if (tr == NULL || !tr->is_used) {
        return;
    }
    float card_w = fminf(480.0f, fmaxf(width - 4.0f * FEED_PAD, 200.0f));
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(card_w), CLAY_SIZING_FIT(0)},
            .padding = {10, 10, 6, 6},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 4,
        },
        .backgroundColor = THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = THEME_BUTTON, .width = {.left = 3, .top = 1, .right = 1, .bottom = 1}},
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .childGap = 8,
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            StrSlice hdr = tr->is_pending
                               ? ui_frame_format(frame, "Translating to %s...", tr->lang)
                               : (tr->is_error
                                      ? str_from_cstr("Translation failed (check endpoint in Settings)")
                                      : ui_frame_format(frame, "Translated (%s)", tr->lang));
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
                CLAY_TEXT(clay_str(hdr), chat_feed_small_text(
                    tr->is_error ? THEME_STATUS_ERROR : THEME_TEXT_DIM));
            }
            if (!tr->is_pending) {
                chat_feed_action_btn(CLAY_IDI(CHAT_FEED_TRANSLATE_DISMISS_ID, index), "Dismiss", false);
            }
        }
        if (!tr->is_pending && !tr->is_error && tr->text != NULL && tr->text_len > 0) {
            CLAY_TEXT(clay_str(str_make(tr->text, tr->text_len)), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_BODY,
                .fontSize = FONT_SIZE_BODY,
                .textColor = THEME_TEXT,
                .wrapMode = CLAY_TEXT_WRAP_WORDS,
            }));
        }
    }
}

static void chat_feed_unfurl_card(const AppUnfurlEntry *entry, float width) {
    if (entry == NULL || entry->status != UNFURL_ENTRY_READY || !entry->meta.has_metadata) {
        return;
    }
    float card_w = fminf(440.0f, fmaxf(width - 4.0f * FEED_PAD, 180.0f));
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(card_w), CLAY_SIZING_FIT(0)},
            .padding = {10, 10, 8, 8},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 3,
        },
        .backgroundColor = THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = THEME_LINK, .width = {.left = 3, .top = 1, .right = 1, .bottom = 1}},
    }) {
        if (entry->meta.site_name[0] != '\0') {
            CLAY_TEXT(clay_str(str_from_cstr(entry->meta.site_name)), chat_feed_small_text(THEME_TEXT_DIM));
        }
        if (entry->meta.title[0] != '\0') {
            CLAY_TEXT(clay_str(str_from_cstr(entry->meta.title)), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL_BOLD,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_LINK,
                .wrapMode = CLAY_TEXT_WRAP_WORDS,
            }));
        }
        if (entry->meta.description[0] != '\0') {
            CLAY_TEXT(clay_str(str_from_cstr(entry->meta.description)), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT_DIM,
                .wrapMode = CLAY_TEXT_WRAP_WORDS,
            }));
        }
    }
}

static void chat_feed_thread_bar(uint32_t index, uint32_t reply_count, Arena *frame) {
    if (reply_count == 0) {
        return;
    }
    StrSlice label = ui_frame_format(frame, "%u %s  |  View thread",
                                     (unsigned)reply_count, reply_count == 1u ? "reply" : "replies");
    CLAY({
        .id = CLAY_IDI(CHAT_FEED_THREAD_BAR_ID, index),
        .layout = {
            .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(24)},
            .padding = {8, 8, 0, 0},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = Clay_Hovered() ? THEME_ROW_ACTIVE : THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = Clay_Hovered() ? THEME_ROW_ACTIVE_TEXT : THEME_LINK,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

// ===========================================================================
// Message rows
// ===========================================================================

// The red "New messages" line above the first unread message.
static void chat_feed_unread_divider(void) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(18)},
                     .childGap = 8,
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}},
              .backgroundColor = THEME_STATUS_ERROR}) {}
        CLAY_TEXT(CLAY_STRING("New messages"), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_STATUS_ERROR,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static void chat_feed_message_row(const AppState *state, size_t index, float width, const FeedMarks *marks,
                                  Arena *frame) {
    const ChatMessage *msg = &state->window.items[index];
    const ChatMessage *prev = (index > 0) ? &state->window.items[index - 1] : NULL;
    bool has_header = chat_feed_starts_group(prev, msg);
    bool is_compact = state->prefs.density == UI_DENSITY_COMPACT;
    uint16_t top_pad = has_header ? (is_compact ? 4 : 8) : (is_compact ? 0 : 1);
    uint16_t bot_pad = is_compact ? 1 : 2;
    uint16_t gap = is_compact ? 1 : (uint16_t)FEED_ROW_GAP;
    // No background unless hovered: every rectangle splits the emoji batch
    // (render.c), and the feed background is already THEME_BG.
    CLAY({
        .id = CLAY_IDI(CHAT_FEED_ROW_ID, (uint32_t)index),
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_M, THEME_PAD_M, top_pad, bot_pad},
            .childGap = gap,
        },
        .backgroundColor = Clay_Hovered() ? THEME_ROW_HOVER : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        bool is_hovered = Clay_Hovered();
        if (index == marks->divider) {
            chat_feed_unread_divider();
        }
        if (has_header) {
            chat_feed_header(state, msg, frame);
        }
        if (msg->is_deleted) {
            CLAY_TEXT(CLAY_STRING("This message was deleted."), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_ITALIC,
                .fontSize = FONT_SIZE_BODY,
                .textColor = THEME_TEXT_DIM,
            }));
        } else {
            StrSlice body = mw_msg_body(&state->window, msg);
            SnippetMeta s_meta = {0};
            bool is_snippet = msg->has_attachment && !msg->is_deleted &&
                              snippet_parse_caption(body, &s_meta);
            if (!is_snippet && body.len > 0) {
                size_t sel_start = 0;
                size_t sel_end = 0;
                selection_range(&state->selection, msg->id, body.len, &sel_start, &sel_end);
                Clay_Color body_color = (msg->delivery == MSG_DELIVERY_PENDING ||
                                         msg->delivery == MSG_DELIVERY_QUEUED)
                                            ? THEME_TEXT_DIM
                                            : THEME_TEXT;
                rich_view_body(state, CLAY_IDI(CHAT_FEED_BODY_ID, (uint32_t)index), body,
                               chat_feed_text_width(width), body_color, sel_start, sel_end, frame);
                if (!has_header && msg->edited_at_ms > 0) {
                    CLAY_TEXT(CLAY_STRING("(edited)"), chat_feed_small_text(THEME_TEXT_DIM));
                }
                if (state->prefs.link_unfurling) {
                    StrSlice first_url = {0};
                    if (rich_text_first_url(body, &first_url)) {
                        chat_feed_unfurl_card(app_unfurl_lookup(state, first_url), width);
                    }
                }
            }
            if (is_snippet) {
                chat_feed_snippet_card(state, msg, &s_meta, (uint32_t)index, width, frame);
            } else if (msg->has_attachment) {
                chat_feed_attachment(state, msg, (uint32_t)index, width, frame);
            }
            const AppTranslationEntry *tr = app_prod_translation_lookup(state, msg->id);
            if (tr != NULL) {
                chat_feed_translation_card(tr, (uint32_t)index, width, frame);
            }
        }
        if (msg->reply_count > 0) {
            chat_feed_thread_bar((uint32_t)index, msg->reply_count, frame);
        }
        if (msg->reaction_count > 0) {
            chat_feed_reactions(state, msg, (uint32_t)index, width, frame);
        }
        if (index == marks->seen_row) {
            CLAY_TEXT(clay_str(marks->seen_text), chat_feed_small_text(THEME_TEXT_DIM));
        }
        bool is_reacting_here = state->is_picker_open && state->picker_message_id == msg->id;
        bool show_more = state->prod.b != NULL && state->prod.b->msg_menu_message_id == msg->id;
        if ((is_hovered || is_reacting_here || show_more) && state->modal == MODAL_NONE &&
            msg->delivery == MSG_DELIVERY_CONFIRMED && !msg->is_deleted) {
            bool is_own = msg->author_id == state->self_user_id;
            bool allow_reply = msg->parent_id == 0;
            bool is_pinned = pins_contains(&state->prod.pins, state->active_channel_id, msg->id);
            bool is_saved = state->prod.b != NULL &&
                            bookmarks_contains(&state->prod.b->bookmarks, state->active_channel_id, msg->id);
            chat_feed_hover_actions((uint32_t)index, is_own, allow_reply, is_pinned, is_saved, show_more, frame);
        }
    }
}

static void chat_feed_spacer(float height) {
    if (height > 0.0f) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(height)}}}) {}
    }
}

static void chat_feed_empty_state(const AppState *state, Arena *frame) {
    const DirChannel *channel = app_active_channel(state);
    StrSlice text = str_from_cstr("No channel open.");
    if (channel != NULL && state->is_page_pending) {
        text = str_from_cstr("Loading...");
    } else if (channel != NULL && channel->dm_peer_id == state->self_user_id && channel->dm_peer_id != 0) {
        text = str_from_cstr("Your own space: notes, drafts and links only you can see.");
    } else if (channel != NULL && channel->dm_peer_id != 0) {
        StrSlice title = ui_channel_title(state, channel, frame);
        text = ui_frame_format(frame, "This is the start of your conversation with %.*s.", (int)title.len,
                               title.ptr);
    } else if (channel != NULL) {
        text = ui_frame_format(frame, "This is the start of #%s. Say hello!", channel->name);
    }
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                     .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
        CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BODY,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT_DIM,
        }));
    }
}

// "Seen by Alice, Bob" under our newest message, when read receipts are on.
static void chat_feed_seen_by(const AppState *state, FeedMarks *marks, Arena *frame) {
    const MessageWindow *window = &state->window;
    if (!state->prefs.read_receipts || window->has_newer) {
        return;
    }
    size_t row = window->count;
    while (row > 0 && (window->items[row - 1u].author_id != state->self_user_id ||
                       mw_id_is_pending(window->items[row - 1u].id))) {
        row--;
    }
    if (row == 0) {
        return;
    }
    uint64_t ids[FEED_SEEN_MAX_NAMES + 1u];
    uint32_t n = receipts_seen_by(&state->prod.receipts, state->active_channel_id, window->items[row - 1u].id,
                                  state->self_user_id, ids, FEED_SEEN_MAX_NAMES + 1u);
    if (n == 0) {
        return;
    }
    StrSlice text = str_from_cstr("Seen by");
    for (uint32_t i = 0; i < n && i < FEED_SEEN_MAX_NAMES; i++) {
        const char *name = dir_user_label(dir_find_user(&state->dir, ids[i]));
        text = ui_frame_format(frame, "%.*s%s %s", (int)text.len, text.ptr, i == 0 ? "" : ",", name);
    }
    if (n > FEED_SEEN_MAX_NAMES) {
        text = ui_frame_format(frame, "%.*s and others", (int)text.len, text.ptr);
    }
    marks->seen_row = row - 1u;
    marks->seen_text = text;
}

static FeedMarks chat_feed_marks(const AppState *state, const float *heights, float scroll, Arena *frame) {
    FeedMarks marks = {.divider = UNREAD_NO_DIVIDER, .seen_row = SIZE_MAX};
    const MessageWindow *window = &state->window;
    if (state->prod.has_divider) {
        marks.divider = unread_divider_index(window, state->prod.divider_read_id, state->self_user_id);
        if (marks.divider != UNREAD_NO_DIVIDER) {
            float bottom = virtual_list_offset_of(heights, window->count, marks.divider) + heights[marks.divider];
            marks.show_jump_pill = bottom < scroll - FEED_PAD;
        } else {
            // Unread messages exist above the loaded slice.
            marks.show_jump_pill = window->has_older && state->prod.divider_read_id + 1u < mw_first_id(window);
        }
    }
    chat_feed_seen_by(state, &marks, frame);
    return marks;
}

static void chat_feed_jump_pill(void) {
    CLAY({
        .id = CLAY_ID(CHAT_FEED_JUMP_UNREAD_ID),
        .layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(26)},
                   .padding = {12, 12, 0, 0},
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = Clay_Hovered() ? THEME_BUTTON_HOVER : THEME_STATUS_ERROR,
        .cornerRadius = CLAY_CORNER_RADIUS(13),
        .floating = {
            .attachTo = CLAY_ATTACH_TO_PARENT,
            .attachPoints = {.element = CLAY_ATTACH_POINT_CENTER_TOP, .parent = CLAY_ATTACH_POINT_CENTER_TOP},
            .offset = {0.0f, 8.0f},
            .zIndex = 3,
        },
    }) {
        CLAY_TEXT(CLAY_STRING("Jump to first unread"), chat_feed_small_text(THEME_TEXT_ON_ACCENT));
    }
}

// Lays out only the visible band of rows between two spacers.
static void chat_feed_rows(const AppState *state, Arena *frame) {
    const MessageWindow *window = &state->window;
    float width = chat_feed_width();
    float *heights = chat_feed_heights(window, width, frame);
    if (heights == NULL) {
        return;
    }
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(chat_feed_id());
    float scroll = 0.0f;
    float viewport = FEED_DEFAULT_VIEWPORT;
    if (data.found && data.scrollPosition != NULL) {
        scroll = -data.scrollPosition->y;
        viewport = data.scrollContainerDimensions.height;
    }
    VirtualRange range = virtual_list_range(heights, window->count, scroll - FEED_PAD, viewport,
                                            FEED_OVERSCAN);
    FeedMarks marks = chat_feed_marks(state, heights, scroll, frame);
    g_show_jump_pill = marks.show_jump_pill;
    chat_feed_spacer(range.top_pad);
    for (size_t i = range.first; i < range.end; i++) {
        chat_feed_message_row(state, i, width, &marks, frame);
    }
    chat_feed_spacer(range.bottom_pad);
    g_last = (FeedLastLayout){range.first, range.end, window->count, heights};
}

void chat_feed_layout(const AppState *state, Arena *frame) {
    g_last = (FeedLastLayout){0};
    g_show_jump_pill = false;
    // A still outer box: the jump pill floats over it, not over the scrolled content.
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {
        CLAY({
            .id = CLAY_ID(CHAT_FEED_ID),
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                .layoutDirection = CLAY_TOP_TO_BOTTOM,
                .padding = {THEME_PAD_M, THEME_PAD_M, THEME_PAD_M, THEME_PAD_M},
            },
            .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
        }) {
            if (state->window.count == 0) {
                chat_feed_empty_state(state, frame);
            } else {
                chat_feed_rows(state, frame);
            }
        }
        if (g_show_jump_pill) {
            chat_feed_jump_pill();
        }
    }
}

// ===========================================================================
// Scrolling (view.h)
// ===========================================================================

void chat_feed_forget_layout(void) {
    g_last = (FeedLastLayout){0};
}

bool ui_feed_is_at_bottom(void) {
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(chat_feed_id());
    if (!data.found || data.scrollPosition == NULL) {
        return true;
    }
    // Clay scroll positions are negative offsets (content moves up).
    return -data.scrollPosition->y >= chat_feed_max_scroll(&data) - FEED_BOTTOM_SLACK;
}

void ui_feed_scroll_to_bottom(void) {
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(chat_feed_id());
    if (data.found && data.scrollPosition != NULL) {
        data.scrollPosition->y = -chat_feed_max_scroll(&data);
    }
}

void ui_feed_scroll_by(float dy) {
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(chat_feed_id());
    if (!data.found || data.scrollPosition == NULL) {
        return;
    }
    float scroll = -data.scrollPosition->y - dy;
    float max_scroll = chat_feed_max_scroll(&data);
    if (scroll > max_scroll) {
        scroll = max_scroll;
    }
    if (scroll < 0.0f) {
        scroll = 0.0f;
    }
    data.scrollPosition->y = -scroll;
}

FeedAnchor ui_feed_capture_anchor(const AppState *state, Arena *frame) {
    FeedAnchor anchor = {0};
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(chat_feed_id());
    const MessageWindow *window = &state->window;
    if (!data.found || data.scrollPosition == NULL || window->count == 0) {
        return anchor;
    }
    float *heights = chat_feed_heights(window, chat_feed_width(), frame);
    if (heights == NULL) {
        return anchor;
    }
    float content_top = -data.scrollPosition->y - FEED_PAD;
    float row_top = 0.0f;
    size_t index = virtual_list_index_at(heights, window->count, content_top, &row_top);
    anchor.is_set = true;
    anchor.message_id = window->items[index].id;
    anchor.offset = row_top - content_top;
    return anchor;
}

void ui_feed_restore_anchor(const AppState *state, FeedAnchor anchor, Arena *frame) {
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(chat_feed_id());
    const MessageWindow *window = &state->window;
    int64_t index = mw_find(window, anchor.message_id);
    if (!anchor.is_set || !data.found || data.scrollPosition == NULL || index < 0) {
        return;
    }
    float *heights = chat_feed_heights(window, chat_feed_width(), frame);
    if (heights == NULL) {
        return;
    }
    float row_top = virtual_list_offset_of(heights, window->count, (size_t)index);
    float total = virtual_list_offset_of(heights, window->count, window->count) + 2.0f * FEED_PAD;
    float max_scroll = total - data.scrollContainerDimensions.height;
    float scroll = row_top - anchor.offset;
    if (scroll > max_scroll) {
        scroll = max_scroll;
    }
    if (scroll < 0.0f) {
        scroll = 0.0f;
    }
    data.scrollPosition->y = -scroll;
}

FeedLayoutInfo ui_feed_layout_info(const AppState *state, Arena *frame) {
    FeedLayoutInfo info = {0};
    if (g_last.heights == NULL || g_last.count != state->window.count || g_last.end <= g_last.first) {
        return info;
    }
    size_t n = g_last.end - g_last.first;
    float *measured = arena_alloc_array(frame, n, sizeof(float), alignof(float));
    if (measured == NULL) {
        return info;
    }
    for (size_t i = 0; i < n; i++) {
        uint32_t row = (uint32_t)(g_last.first + i);
        Clay_ElementData data = Clay_GetElementData(Clay_GetElementIdWithIndex(CLAY_STRING(CHAT_FEED_ROW_ID), row));
        measured[i] = data.found ? data.boundingBox.height : g_last.heights[row];
    }
    info.first = g_last.first;
    info.end = g_last.end;
    info.measured = measured;
    info.width = chat_feed_width();
    info.was_at_bottom = ui_feed_is_at_bottom();
    info.anchor = ui_feed_capture_anchor(state, frame);
    return info;
}

// ===========================================================================
// Text selection hit testing (view.h)
// ===========================================================================

static Clay_BoundingBox chat_feed_row_box(const char *id, size_t row, bool *out_found) {
    Clay_ElementData data = Clay_GetElementData(Clay_GetElementIdWithIndex(clay_str(str_from_cstr(id)),
                                                                           (uint32_t)row));
    *out_found = data.found;
    return data.boundingBox;
}

// The laid-out row under y, clamped to the first/last row drawn.
static size_t chat_feed_row_at(float y) {
    for (size_t row = g_last.first; row < g_last.end; row++) {
        bool found = false;
        Clay_BoundingBox box = chat_feed_row_box(CHAT_FEED_ROW_ID, row, &found);
        if (found && y < box.y + box.height) {
            return row;
        }
    }
    return g_last.end - 1u;
}

FeedTextHit ui_feed_text_hit(const AppState *state, float x, float y, bool should_clamp, Arena *frame) {
    FeedTextHit hit = {0};
    Clay_ElementData feed = Clay_GetElementData(chat_feed_id());
    bool is_inside = feed.found && x >= feed.boundingBox.x && x < feed.boundingBox.x + feed.boundingBox.width &&
                     y >= feed.boundingBox.y && y < feed.boundingBox.y + feed.boundingBox.height;
    if ((!is_inside && !should_clamp) || g_last.end <= g_last.first || g_last.end > state->window.count) {
        return hit;
    }
    size_t row = chat_feed_row_at(y);
    const ChatMessage *msg = &state->window.items[row];
    hit.found = true;
    hit.message_id = msg->id;
    bool has_body = false;
    Clay_BoundingBox body = chat_feed_row_box(CHAT_FEED_BODY_ID, row, &has_body);
    if (!has_body || y < body.y) {
        return hit;  // Header or above the text: the start.
    }
    StrSlice msg_body = mw_msg_body(&state->window, msg);
    if (y >= body.y + body.height) {
        hit.offset = (uint32_t)msg_body.len;  // Below it (attachments, reactions): the end.
        return hit;
    }
    const RichLayout *layout = rich_view_layout(state, msg_body, chat_feed_text_width(chat_feed_width()), true,
                                                frame);
    if (layout != NULL) {
        RichStyle style = rich_view_style(state, true);
        hit.offset = (uint32_t)rich_text_offset_at(layout, msg_body, x - body.x, y - body.y, &style);
    }
    return hit;
}

bool ui_feed_pointer_over_text(void) {
    Clay_ElementIdArray ids = Clay_GetPointerOverIds();
    uint32_t body_id = Clay_GetElementId(CLAY_STRING(CHAT_FEED_BODY_ID)).baseId;
    for (int32_t i = 0; i < ids.length; i++) {
        if (ids.internalArray[i].baseId == body_id) {
            return true;
        }
    }
    return false;
}

bool ui_feed_bounds(float *out_top, float *out_bottom) {
    Clay_ElementData feed = Clay_GetElementData(chat_feed_id());
    if (!feed.found) {
        return false;
    }
    *out_top = feed.boundingBox.y;
    *out_bottom = feed.boundingBox.y + feed.boundingBox.height;
    return true;
}

bool ui_feed_rich_click(const AppState *state, float x, float y, Arena *frame, StrSlice *out_link,
                        StrSlice *out_code_copy) {
    if (out_link != NULL) {
        *out_link = (StrSlice){0};
    }
    if (out_code_copy != NULL) {
        *out_code_copy = (StrSlice){0};
    }
    Clay_ElementData feed = Clay_GetElementData(chat_feed_id());
    if (!feed.found || x < feed.boundingBox.x || x >= feed.boundingBox.x + feed.boundingBox.width ||
        y < feed.boundingBox.y || y >= feed.boundingBox.y + feed.boundingBox.height ||
        g_last.end <= g_last.first || g_last.end > state->window.count) {
        return false;
    }
    size_t row = chat_feed_row_at(y);
    const ChatMessage *msg = &state->window.items[row];
    if (msg->is_deleted) {
        return false;
    }
    bool has_body = false;
    Clay_BoundingBox body = chat_feed_row_box(CHAT_FEED_BODY_ID, row, &has_body);
    if (!has_body || x < body.x || x >= body.x + body.width || y < body.y || y >= body.y + body.height) {
        return false;
    }
    StrSlice msg_body = mw_msg_body(&state->window, msg);
    if (msg_body.len == 0) {
        return false;
    }
    const RichLayout *layout = rich_view_layout(state, msg_body, chat_feed_text_width(chat_feed_width()), true,
                                                frame);
    if (layout == NULL) {
        return false;
    }
    float lx = x - body.x;
    float ly = y - body.y;
    const RichBlock *code_blk = rich_text_code_copy_at(layout, lx, ly);
    if (code_blk != NULL && (size_t)code_blk->code_start + code_blk->code_len <= msg_body.len) {
        if (out_code_copy != NULL) {
            *out_code_copy = str_make(&msg_body.ptr[code_blk->code_start], code_blk->code_len);
        }
        return true;
    }
    const RichRun *link_run = rich_text_link_at(layout, lx, ly);
    if (link_run != NULL) {
        if (out_link != NULL) {
            *out_link = link_run->link_url;
        }
        return true;
    }
    return false;
}
