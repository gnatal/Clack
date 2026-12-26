#include "ui/components/chat/thread_panel.h"

#include <math.h>
#include <stdalign.h>
#include <time.h>

#include "core/emoji_data.h"
#include "core/i18n.h"
#include "ui/render/clay_util.h"
#include "ui/components/widgets/avatar.h"
#include "ui/components/widgets/icon.h"
#include "ui/components/chat/input_bar.h"
#include "ui/components/chat/key_change_notice.h"
#include "ui/components/widgets/media_controls.h"
#include "ui/render/rich_view.h"
#include "ui/theme/theme.h"
#include "ui/render/view.h"
#include "ui/model/layout/virtual_list.h"

#define THREAD_PANEL_WIDTH  360.0f
#define THREAD_EST_ROW_H    54.0f
#define THREAD_OVERSCAN     320.0f

static Clay_TextElementConfig *thread_small_text(Clay_Color color) {
    return CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_NONE,
    });
}

static StrSlice thread_format_time(Arena *frame, int64_t ts_ms) {
    time_t secs = (time_t)(ts_ms / 1000);
    struct tm local = {0};
    if (localtime_r(&secs, &local) == NULL) {
        return str_from_cstr("--:--");
    }
    char *buf = arena_alloc(frame, 32, 1);
    if (buf == NULL) {
        return str_from_cstr("");
    }
    size_t len = strftime(buf, 32, "%b %d, %H:%M", &local);
    return str_make(buf, len);
}

static StrSlice thread_format_size(Arena *frame, uint64_t bytes) {
    if (bytes >= 1024u * 1024u) {
        return ui_frame_format(frame, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    }
    if (bytes >= 1024u) {
        return ui_frame_format(frame, "%.0f KB", (double)bytes / 1024.0);
    }
    return ui_frame_format(frame, "%u B", (unsigned)bytes);
}

static StrSlice thread_att_status(const MediaEntry *entry, Arena *frame) {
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

typedef struct {
    bool has_box;
    bool has_title;
    float box_w;
    float box_h;
    float card_w;
} ThreadAttGeometry;

static ThreadAttGeometry thread_att_geometry(const Attachment *att, float max_w) {
    ThreadAttGeometry g = {0};
    float avail = fmaxf(max_w, 120.0f);
    g.card_w = fminf(320.0f, avail);
    g.has_box = att->kind == ATTACH_KIND_IMAGE || att->kind == ATTACH_KIND_VIDEO;
    g.has_title = att->kind == ATTACH_KIND_AUDIO;
    if (g.has_box) {
        bool has_hint = att->width > 0 && att->height > 0;
        float w = has_hint ? (float)att->width : 280.0f;
        float h = has_hint ? (float)att->height : 160.0f;
        float scale = fminf(1.0f, fminf(avail / w, 220.0f / h));
        g.box_w = fmaxf(32.0f, floorf(w * scale));
        g.box_h = fmaxf(32.0f, floorf(h * scale));
    }
    return g;
}

static float thread_att_est_height(const Attachment *att, float max_w) {
    ThreadAttGeometry g = thread_att_geometry(att, max_w);
    float h = 38.0f;
    if (g.has_box) {
        h += g.box_h + 4.0f;
    }
    if (g.has_title) {
        h += 24.0f;
    }
    return h;
}

static void thread_attachment_view(const AppState *state, const Attachment *att, uint32_t id_index,
                                   float max_w, Arena *frame) {
    ThreadAttGeometry g = thread_att_geometry(att, max_w);
    bool is_playable = att->kind == ATTACH_KIND_AUDIO || att->kind == ATTACH_KIND_VIDEO;
    const MediaEntry *entry = media_table_find_const(&state->media, att->sha256);
    bool is_playing = state->playback.is_active && attachment_sha_equal(state->playback.sha256, att->sha256);
    CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 4}}) {
        if (g.has_box) {
            void *texture = (entry != NULL) ? entry->texture : NULL;
            if (is_playing && state->playback.texture != NULL) {
                texture = state->playback.texture;
            }
            Clay_ElementId box_id = CLAY_IDI(THREAD_PANEL_MEDIA_BOX_ID, id_index);
            bool is_hovered = Clay_PointerOver(box_id);
            Clay_ElementDeclaration box = {
                .id = box_id,
                .layout = {
                    .sizing = {CLAY_SIZING_FIXED(g.box_w), CLAY_SIZING_FIXED(g.box_h)},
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
                    CLAY_TEXT(clay_str(thread_att_status(entry, frame)), thread_small_text(THEME_TEXT_DIM));
                } else if (att->kind == ATTACH_KIND_VIDEO && !media_controls_is_running(state, att)) {
                    media_controls_play_disc(44.0f, is_hovered, frame);
                }
            }
        }
        if (g.has_title) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(g.card_w), CLAY_SIZING_FIXED(18)},
                             .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                  .clip = {.horizontal = true}}) {
                CLAY_TEXT(clay_str(attachment_name(att)), thread_small_text(THEME_TEXT));
            }
        }
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_FIXED(g.card_w), CLAY_SIZING_FIXED(32)},
                .padding = {6, 6, 0, 0},
                .childGap = 6,
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = THEME_INPUT_BG,
            .cornerRadius = CLAY_CORNER_RADIUS(6),
        }) {
            if (is_playable) {
                MediaControlsIds ids = {
                    .play = CLAY_IDI(THREAD_PANEL_MEDIA_PLAY_ID, id_index),
                    .scrub = CLAY_IDI(THREAD_PANEL_MEDIA_SCRUB_ID, id_index),
                };
                media_controls_layout(state, att, &ids, thread_att_status(entry, frame), 24.0f, frame);
            } else {
                CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}},
                      .clip = {.horizontal = true}}) {
                    CLAY_TEXT(clay_str(attachment_name(att)), thread_small_text(THEME_TEXT));
                }
                CLAY_TEXT(clay_str(thread_format_size(frame, att->size)),
                          thread_small_text(THEME_TEXT_DIM));
            }
            if (g.has_box) {
                icon_button(CLAY_IDI(THREAD_PANEL_MEDIA_EXPAND_ID, id_index),
                            UI_ICON_EXPAND, 24.0f, false, frame);
            }
            Clay_ElementId save_id = CLAY_IDI(THREAD_PANEL_MEDIA_SAVE_ID, id_index);
            bool save_hover = Clay_PointerOver(save_id);
            CLAY({
                .id = save_id,
                .layout = {
                    .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(24)},
                    .padding = {8, 8, 0, 0},
                    .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                },
                .backgroundColor = save_hover ? THEME_ROW_HOVER : (Clay_Color){0},
                .cornerRadius = CLAY_CORNER_RADIUS(5),
            }) {
                CLAY_TEXT(CLAY_STRING("Save"), thread_small_text(THEME_TEXT));
            }
        }
    }
}

static void thread_reply_reactions(const AppState *state, const ChatMessage *msg, uint32_t index,
                                   Arena *frame) {
    if (msg->reaction_count == 0) {
        return;
    }
    CLAY({.layout = {.childGap = 4, .padding = {0, 0, 2, 0}}}) {
        for (uint32_t slot = 0; slot < msg->reaction_count; slot++) {
            const MsgReaction *r = mw_msg_reaction(&state->thread.window, msg, slot);
            if (r == NULL) {
                break;
            }
            Clay_ElementId chip_id = CLAY_IDI(THREAD_PANEL_REACTION_ID, index * UI_HIT_REACTION_STRIDE + slot);
            Clay_Color idle = r->is_mine ? THEME_ROW_ACTIVE : THEME_INPUT_BG;
            StrSlice count_text = ui_frame_format(frame, "%u", (unsigned)r->count);
            CLAY({
                .id = chip_id,
                .layout = {
                    .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(24)},
                    .padding = {6, 6, 0, 0},
                    .childGap = 4,
                    .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                },
                .backgroundColor = Clay_PointerOver(chip_id) ? THEME_ROW_HOVER : idle,
                .cornerRadius = CLAY_CORNER_RADIUS(12),
            }) {
                rich_view_glyph(state, str_from_cstr(r->name), 15.0f, frame);
                CLAY_TEXT(clay_str(count_text),
                          thread_small_text(r->is_mine ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT_DIM));
            }
        }
    }
}

static void thread_reply_add_reaction(uint32_t index) {
    Clay_ElementId id = CLAY_IDI(THREAD_PANEL_ADD_REACT_ID, index);
    bool hovered = Clay_PointerOver(id);
    CLAY({
        .id = id,
        .layout = {
            .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(22)},
            .padding = {8, 8, 0, 0},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = hovered ? THEME_BUTTON_HOVER : THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(5),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        .floating = {
            .attachTo = CLAY_ATTACH_TO_PARENT,
            .attachPoints = {.element = CLAY_ATTACH_POINT_RIGHT_TOP, .parent = CLAY_ATTACH_POINT_RIGHT_TOP},
            .offset = {-4.0f, 2.0f},
            .zIndex = 2,
            .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH,
            .clipTo = CLAY_CLIP_TO_ATTACHED_PARENT,
        },
    }) {
        CLAY_TEXT(CLAY_STRING("+ React"), thread_small_text(hovered ? THEME_TEXT_ON_ACCENT : THEME_TEXT));
    }
}

static void thread_reply_row(const AppState *state, const MessageWindow *win, size_t index,
                             float text_w, Arena *frame) {
    const ChatMessage *msg = &win->items[index];
    const DirUser *user = dir_find_user(&state->dir, msg->author_id);
    bool is_self = msg->author_id == state->self_user_id;
    StrSlice author = (user != NULL) ? str_from_cstr(dir_user_label(user)) : mw_msg_author(win, msg);
    Clay_ElementId row_id = CLAY_IDI("ThreadReplyRow", (uint32_t)index);
    bool is_hovered = Clay_PointerOver(row_id);
    CLAY({
        .id = row_id,
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_S, THEME_PAD_S, 6, 6},
            .childGap = 3,
        },
        .backgroundColor = is_hovered ? THEME_ROW_HOVER : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY({.layout = {.childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            avatar_view(state, user, 18.0f, false, frame);
            rich_view_inline(state, author, FONT_ID_SMALL_BOLD,
                             is_self ? THEME_ACCENT_SELF : THEME_ACCENT_PEER, frame);
            CLAY_TEXT(clay_str(thread_format_time(frame, msg->sent_at_ms)),
                      thread_small_text(THEME_TEXT_DIM));
            if (msg->edited_at_ms > 0 && !msg->is_deleted) {
                CLAY_TEXT(CLAY_STRING("(edited)"), thread_small_text(THEME_TEXT_DIM));
            }
            if (msg->delivery == MSG_DELIVERY_QUEUED) {
                CLAY_TEXT(CLAY_STRING("Queued"), thread_small_text(THEME_STATUS_WAIT));
            } else if (msg->delivery == MSG_DELIVERY_PENDING) {
                CLAY_TEXT(CLAY_STRING("Sending..."), thread_small_text(THEME_TEXT_DIM));
            }
        }
        if (msg->is_deleted) {
            CLAY_TEXT(CLAY_STRING("This message was deleted."), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_ITALIC,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT_DIM,
            }));
        } else {
            StrSlice body = mw_msg_body(win, msg);
            if (body.len > 0) {
                Clay_Color fg = (msg->delivery == MSG_DELIVERY_PENDING ||
                                 msg->delivery == MSG_DELIVERY_QUEUED)
                                    ? THEME_TEXT_DIM
                                    : THEME_TEXT;
                rich_view_body(state, CLAY_IDI("ThreadMsgBody", (uint32_t)index), body, text_w, fg,
                               0, 0, frame);
            }
            const Attachment *att = mw_msg_attachment(win, msg);
            if (att != NULL) {
                thread_attachment_view(state, att, (uint32_t)index, text_w, frame);
            }
            thread_reply_reactions(state, msg, (uint32_t)index, frame);
        }
        bool is_reacting = state->is_picker_open && state->picker_message_id == msg->id;
        if ((is_hovered || is_reacting) && state->modal == MODAL_NONE &&
            msg->delivery == MSG_DELIVERY_CONFIRMED && !msg->is_deleted) {
            thread_reply_add_reaction((uint32_t)index);
        }
    }
}

static void thread_panel_autocomplete(const AppState *state, Arena *frame) {
    if (!state->thread.has_focus) {
        return;
    }
    EmojiMatch matches[APP_EMOJI_MAX_SUGGESTIONS];
    size_t count = app_emoji_suggestions(state, matches, APP_EMOJI_MAX_SUGGESTIONS, NULL);
    if (count == 0) {
        return;
    }
    uint32_t selected = (state->autocomplete_index < count) ? state->autocomplete_index : 0u;
    CLAY({
        .id = CLAY_ID("ThreadAutocomplete"),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(310), CLAY_SIZING_FIT(0)},
            .padding = CLAY_PADDING_ALL(4),
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 2,
        },
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        .floating = {
            .attachTo = CLAY_ATTACH_TO_PARENT,
            .attachPoints = {.element = CLAY_ATTACH_POINT_RIGHT_BOTTOM, .parent = CLAY_ATTACH_POINT_RIGHT_TOP},
            .offset = {-THEME_PAD_S, 0},
            .zIndex = 5,
        },
    }) {
        for (size_t i = 0; i < count; i++) {
            const EmojiMatch *match = &matches[i];
            StrSlice name = match->is_custom ? str_from_cstr(state->emotes.items[match->index].name)
                                             : str_from_cstr(emoji_at(match->index)->name);
            Clay_ElementId sug_id = CLAY_IDI(INPUT_BAR_SUGGESTION_ID, (uint32_t)i);
            bool highlighted = (i == selected) || Clay_PointerOver(sug_id);
            CLAY({
                .id = sug_id,
                .layout = {
                    .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)},
                    .padding = {8, 8, 0, 0},
                    .childGap = 10,
                    .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                },
                .backgroundColor = highlighted ? THEME_ROW_ACTIVE : THEME_MODAL,
                .cornerRadius = CLAY_CORNER_RADIUS(6),
            }) {
                rich_view_glyph_item(state, match->is_custom, match->index, 20.0f, frame);
                CLAY_TEXT(clay_str(ui_frame_format(frame, ":%.*s:", (int)name.len, name.ptr)),
                          CLAY_TEXT_CONFIG({.fontId = FONT_ID_BODY, .fontSize = FONT_SIZE_BODY,
                                            .textColor = highlighted ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT}));
                if (match->is_custom) {
                    CLAY_TEXT(CLAY_STRING("custom"),
                              thread_small_text(highlighted ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT_DIM));
                }
            }
        }
    }
}

void thread_panel_layout(const AppState *state, Arena *frame) {
    if (!state->thread.is_open) {
        return;
    }
    const AppThread *th = &state->thread;
    const DirChannel *ch = dir_find_channel(&state->dir, th->channel_id);
    StrSlice ch_title = (ch != NULL) ? ui_channel_title(state, ch, frame) : str_from_cstr("#channel");
    float text_w = THREAD_PANEL_WIDTH - 4.0f * (float)THEME_PAD_M;

    CLAY({
        .id = CLAY_ID(THREAD_PANEL_ID),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(THREAD_PANEL_WIDTH), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
        .backgroundColor = THEME_BG,
        .border = {.color = THEME_DIVIDER,
                   .width = i18n_active_is_rtl() ? (Clay_BorderWidth){.right = 1} : (Clay_BorderWidth){.left = 1}},
    }) {
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(THEME_HEADER_HEIGHT)},
                .padding = {THEME_PAD_M, THEME_PAD_M, 0, 0},
                .childGap = 8,
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
            .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
        }) {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                             .layoutDirection = CLAY_TOP_TO_BOTTOM,
                             .childGap = 2}}) {
                CLAY_TEXT(CLAY_STRING("Thread"), CLAY_TEXT_CONFIG({
                    .fontId = FONT_ID_BOLD,
                    .fontSize = FONT_SIZE_BODY,
                    .textColor = THEME_TEXT,
                }));
                CLAY_TEXT(clay_str(ch_title), thread_small_text(THEME_TEXT_DIM));
            }
            IconTool close_tool = {.icon = UI_ICON_CLOSE, .tooltip = str_from_cstr("Close")};
            icon_tool(CLAY_ID(THREAD_PANEL_CLOSE_ID), &close_tool, frame);
        }

        CLAY({
            .id = CLAY_ID(THREAD_PANEL_LIST_ID),
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                .layoutDirection = CLAY_TOP_TO_BOTTOM,
                .padding = {THEME_PAD_M, THEME_PAD_M, THEME_PAD_M, THEME_PAD_M},
                .childGap = 6,
            },
            .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
        }) {
            const DirUser *root_user = dir_find_user(&state->dir, th->root_author_id);
            StrSlice root_author = (root_user != NULL) ? str_from_cstr(dir_user_label(root_user))
                                                       : str_from_cstr(th->root_author);
            CLAY({
                .layout = {
                    .sizing = {.width = CLAY_SIZING_GROW(0)},
                    .layoutDirection = CLAY_TOP_TO_BOTTOM,
                    .padding = CLAY_PADDING_ALL(THEME_PAD_S),
                    .childGap = 4,
                },
                .backgroundColor = THEME_INPUT_BG,
                .cornerRadius = CLAY_CORNER_RADIUS(6),
                .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
            }) {
                CLAY({.layout = {.childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                    avatar_view(state, root_user, 20.0f, false, frame);
                    rich_view_inline(state, root_author, FONT_ID_BOLD, THEME_ACCENT_SELF, frame);
                    CLAY_TEXT(clay_str(thread_format_time(frame, th->root_sent_at_ms)),
                              thread_small_text(THEME_TEXT_DIM));
                    if (th->root_edited_at_ms > 0 && !th->root_is_deleted) {
                        CLAY_TEXT(CLAY_STRING("(edited)"), thread_small_text(THEME_TEXT_DIM));
                    }
                }
                if (th->root_is_deleted) {
                    CLAY_TEXT(CLAY_STRING("This message was deleted."), CLAY_TEXT_CONFIG({
                        .fontId = FONT_ID_ITALIC,
                        .fontSize = FONT_SIZE_SMALL,
                        .textColor = THEME_TEXT_DIM,
                    }));
                } else {
                    if (th->root_body_len > 0) {
                        rich_view_body(state, CLAY_ID("ThreadRootBody"),
                                       str_make(th->root_body, th->root_body_len),
                                       text_w - 16.0f, THEME_TEXT, 0, 0, frame);
                    }
                    if (th->root_has_attachment) {
                        thread_attachment_view(state, &th->root_attachment,
                                               APP_THREAD_ROOT_MEDIA_INDEX, text_w - 16.0f, frame);
                    }
                }
            }

            uint32_t rc = (uint32_t)th->window.count;
            if (th->root_reply_count > rc) {
                rc = th->root_reply_count;
            }
            StrSlice rc_label = ui_frame_format(frame, "%u %s", (unsigned)rc,
                                                rc == 1u ? "reply" : "replies");
            CLAY({
                .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {2, 2, 4, 4}},
                .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
            }) {
                CLAY_TEXT(clay_str(rc_label), thread_small_text(THEME_TEXT_DIM));
            }

            const MessageWindow *win = &th->window;
            if (th->is_loading && win->count == 0) {
                CLAY_TEXT(CLAY_STRING("Loading replies..."), thread_small_text(THEME_TEXT_DIM));
            } else if (win->count == 0) {
                CLAY_TEXT(CLAY_STRING("No replies yet. Start the discussion below."),
                          thread_small_text(THEME_TEXT_DIM));
            } else {
                float *heights = arena_alloc_array(frame, win->count, sizeof(float), alignof(float));
                if (heights != NULL) {
                    for (size_t i = 0; i < win->count; i++) {
                        float est = THREAD_EST_ROW_H + (float)(win->items[i].body_slice.len / 36u) * 18.0f;
                        const Attachment *att = mw_msg_attachment(win, &win->items[i]);
                        if (att != NULL) {
                            est += thread_att_est_height(att, text_w);
                        }
                        heights[i] = (win->items[i].height > 0.0f) ? win->items[i].height : est;
                    }
                    Clay_ScrollContainerData sdata =
                        Clay_GetScrollContainerData(Clay_GetElementId(CLAY_STRING(THREAD_PANEL_LIST_ID)));
                    float scroll = (sdata.found && sdata.scrollPosition != NULL) ? -sdata.scrollPosition->y : 0.0f;
                    float viewport = (sdata.found && sdata.scrollContainerDimensions.height > 0.0f)
                                         ? sdata.scrollContainerDimensions.height
                                         : 800.0f;
                    VirtualRange vr = virtual_list_range(heights, win->count, scroll, viewport, THREAD_OVERSCAN);
                    if (vr.top_pad > 0.0f) {
                        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(vr.top_pad)}}}) {}
                    }
                    for (size_t i = vr.first; i < vr.end; i++) {
                        thread_reply_row(state, win, i, text_w, frame);
                    }
                    if (vr.bottom_pad > 0.0f) {
                        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(vr.bottom_pad)}}}) {}
                    }
                }
            }
        }

        CLAY({
            .id = CLAY_ID(THREAD_PANEL_COMPOSER_ID),
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                .padding = {THEME_PAD_M, THEME_PAD_M, THEME_PAD_S, THEME_PAD_M},
                .layoutDirection = CLAY_TOP_TO_BOTTOM,
                .childGap = 6,
            },
            .border = {.color = THEME_DIVIDER, .width = {.top = 1}},
        }) {
            thread_panel_autocomplete(state, frame);
            input_bar_transfers_for(state, th->root_id, frame);
            key_change_notice_layout(state, dir_find_channel(&state->dir, th->channel_id), KEY_NOTICE_IN_THREAD, frame);
            bool has_focus = state->modal == MODAL_NONE && th->has_focus;
            bool is_thread_picker = state->is_picker_open && state->picker_message_id == 0 &&
                                    state->picker_in_thread;
            bool has_content = th->input.len > 0 || th->attachments.count > 0;
            StrSlice ph = str_from_cstr("Reply...");
            if (th->attachments.count > 0) {
                ph = str_from_cstr("Add a caption or press Enter to reply...");
            } else if (state->conn_status != CONN_STATUS_ONLINE) {
                ph = str_from_cstr("Reply (offline: queued until reconnect)");
            }
            CLAY({
                .layout = {
                    .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                    .layoutDirection = CLAY_TOP_TO_BOTTOM,
                },
                .backgroundColor = THEME_INPUT_BG,
                .cornerRadius = CLAY_CORNER_RADIUS(10),
                .border = {.color = input_bar_card_border(has_focus), .width = CLAY_BORDER_OUTSIDE(1)},
            }) {
                if (th->show_format_toolbar) {
                    input_bar_format_bar(THREAD_PANEL_FORMAT_BTN_ID, false);
                }
                if (th->attachments.count > 0) {
                    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                                     .padding = {12, 12, 8, 2}}}) {
                        input_bar_staged_tray(&th->attachments, THREAD_PANEL_STAGE_REMOVE_ID,
                                              THREAD_PANEL_WIDTH - 2.0f * (float)THEME_PAD_M - 24.0f, frame);
                    }
                }
                CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                                 .padding = {0, 0, 2, 0}}}) {
                    input_bar_embedded_field(state, &th->input, ph, has_focus, INPUT_FIELD_THREAD, frame);
                }
                CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                                 .padding = {6, 6, 4, 6},
                                 .childGap = 2,
                                 .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                    input_bar_attach_button(THREAD_PANEL_ATTACH_ID, th->attachments.count > 0, frame);
                    input_bar_text_tool(THREAD_PANEL_FORMAT_TOGGLE_ID, CLAY_STRING("Aa"),
                                        th->show_format_toolbar);
                    input_bar_icon_tool(THREAD_PANEL_EMOJI_ID, UI_ICON_SMILE, 17.0f,
                                        is_thread_picker, false, frame);
                    input_bar_text_tool(THREAD_PANEL_MENTION_ID, CLAY_STRING("@"), false);
                    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
                    input_bar_send_button(THREAD_PANEL_SEND_ID, has_content, frame);
                }
            }

            bool bc = th->broadcast_to_channel;
            Clay_ElementId bc_id = CLAY_ID(THREAD_PANEL_BROADCAST_ID);
            CLAY({
                .id = bc_id,
                .layout = {
                    .sizing = {.width = CLAY_SIZING_FIT(0)},
                    .padding = {6, 6, 4, 4},
                    .childGap = 6,
                    .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                },
                .backgroundColor = Clay_PointerOver(bc_id) ? THEME_ROW_HOVER : (Clay_Color){0},
                .cornerRadius = CLAY_CORNER_RADIUS(4),
            }) {
                StrSlice box = bc ? str_from_cstr("[x]") : str_from_cstr("[ ]");
                StrSlice lbl = ui_frame_format(frame, "%.*s Also send to %.*s",
                                               (int)box.len, box.ptr, (int)ch_title.len, ch_title.ptr);
                CLAY_TEXT(clay_str(lbl), thread_small_text(bc ? THEME_TEXT : THEME_TEXT_DIM));
            }
        }
    }
}

void threads_view_layout(const AppState *state, Arena *frame) {
    const AppThreadsView *tv = &state->threads_view;
    CLAY({
        .id = CLAY_ID(THREADS_VIEW_ID),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
        .backgroundColor = THEME_BG,
    }) {
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(THEME_HEADER_HEIGHT)},
                .padding = {THEME_PAD_L, THEME_PAD_L, 0, 0},
                .layoutDirection = CLAY_TOP_TO_BOTTOM,
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                .childGap = 2,
            },
            .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
        }) {
            CLAY_TEXT(CLAY_STRING("Threads"), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_BOLD,
                .fontSize = FONT_SIZE_BODY,
                .textColor = THEME_TEXT,
            }));
            CLAY_TEXT(CLAY_STRING("Threads you started, replied to, or follow — newest replies first"),
                      thread_small_text(THEME_TEXT_DIM));
        }

        CLAY({
            .id = CLAY_ID("ThreadsViewList"),
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                .layoutDirection = CLAY_TOP_TO_BOTTOM,
                .padding = CLAY_PADDING_ALL(THEME_PAD_L),
                .childGap = 8,
            },
            .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
        }) {
            if (tv->is_loading && tv->count == 0) {
                CLAY_TEXT(CLAY_STRING("Loading threads..."), thread_small_text(THEME_TEXT_DIM));
            } else if (tv->count == 0) {
                CLAY_TEXT(CLAY_STRING("No active threads yet. Hover any message and click Reply to start one."),
                          thread_small_text(THEME_TEXT_DIM));
            }
            for (uint32_t i = 0; i < tv->count; i++) {
                const AppThreadSummary *item = &tv->items[i];
                const DirChannel *ch = dir_find_channel(&state->dir, item->channel_id);
                StrSlice ch_name = (ch != NULL) ? ui_channel_title(state, ch, frame) : str_from_cstr("#channel");
                StrSlice meta = ui_frame_format(frame, "%.*s  |  %s  |  %u %s",
                                                (int)ch_name.len, ch_name.ptr, item->author,
                                                (unsigned)item->reply_count,
                                                item->reply_count == 1u ? "reply" : "replies");
                Clay_ElementId item_id = CLAY_IDI(THREADS_VIEW_ITEM_ID, i);
                CLAY({
                    .id = item_id,
                    .layout = {
                        .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                        .layoutDirection = CLAY_TOP_TO_BOTTOM,
                        .padding = CLAY_PADDING_ALL(THEME_PAD_M),
                        .childGap = 4,
                    },
                    .backgroundColor = Clay_PointerOver(item_id) ? THEME_ROW_HOVER : THEME_INPUT_BG,
                    .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
                    .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
                }) {
                    CLAY_TEXT(clay_str(meta), CLAY_TEXT_CONFIG({
                        .fontId = FONT_ID_SMALL_BOLD,
                        .fontSize = FONT_SIZE_SMALL,
                        .textColor = THEME_ACCENT_SELF,
                    }));
                    CLAY_TEXT(clay_str(str_from_cstr(item->preview)), CLAY_TEXT_CONFIG({
                        .fontId = FONT_ID_BODY,
                        .fontSize = FONT_SIZE_BODY,
                        .textColor = THEME_TEXT,
                        .wrapMode = CLAY_TEXT_WRAP_WORDS,
                    }));
                }
            }
        }
    }
}
