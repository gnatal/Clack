#include "ui/components/thread_panel.h"

#include <math.h>
#include <stdalign.h>
#include <time.h>

#include "core/emoji_data.h"
#include "ui/clay_util.h"
#include "ui/components/avatar.h"
#include "ui/components/icon.h"
#include "ui/components/input_bar.h"
#include "ui/rich_view.h"
#include "ui/theme.h"
#include "ui/view.h"
#include "ui/virtual_list.h"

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

static void thread_reply_reactions(const AppState *state, const ChatMessage *msg, uint32_t index,
                                   Arena *frame) {
    if (msg->reaction_count == 0) {
        return;
    }
    CLAY({.layout = {.childGap = 4, .padding = {0, 0, 2, 0}}}) {
        for (uint32_t slot = 0; slot < msg->reaction_count; slot++) {
            const MsgReaction *r = &msg->reactions[slot];
            Clay_Color idle = r->is_mine ? THEME_ROW_ACTIVE : THEME_INPUT_BG;
            StrSlice count_text = ui_frame_format(frame, "%u", (unsigned)r->count);
            CLAY({
                .id = CLAY_IDI(THREAD_PANEL_REACTION_ID, index * UI_HIT_REACTION_STRIDE + slot),
                .layout = {
                    .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(24)},
                    .padding = {6, 6, 0, 0},
                    .childGap = 4,
                    .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                },
                .backgroundColor = Clay_Hovered() ? THEME_BUTTON_QUIET : idle,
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
    CLAY({
        .id = CLAY_IDI("ThreadReplyRow", (uint32_t)index),
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_S, THEME_PAD_S, 6, 6},
            .childGap = 3,
        },
        .backgroundColor = Clay_Hovered() ? THEME_ROW_HOVER : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        bool is_hovered = Clay_Hovered();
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
            bool highlighted = (i == selected) || Clay_Hovered();
            CLAY({
                .id = CLAY_IDI(INPUT_BAR_SUGGESTION_ID, (uint32_t)i),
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
        .border = {.color = THEME_DIVIDER, .width = {.left = 1}},
    }) {
        // Header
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
            icon_button(CLAY_ID(THREAD_PANEL_CLOSE_ID), UI_ICON_CLOSE, 26.0f, false, frame);
        }

        // Scrollable root + virtualized replies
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
            // Root message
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
                } else if (th->root_body_len > 0) {
                    rich_view_body(state, CLAY_ID("ThreadRootBody"),
                                   str_make(th->root_body, th->root_body_len),
                                   text_w - 16.0f, THEME_TEXT, 0, 0, frame);
                }
            }

            // Reply count divider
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

            // Virtualized reply rows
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

        // Thread composer + emoji button + autocomplete + "Also send to #channel" checkbox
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
            bool has_focus = state->modal == MODAL_NONE && th->has_focus;
            bool is_thread_picker = state->is_picker_open && state->picker_message_id == 0 &&
                                    state->picker_in_thread;
            StrSlice ph = (state->conn_status == CONN_STATUS_ONLINE)
                              ? str_from_cstr("Reply in thread... (Shift+Enter for newline)")
                              : str_from_cstr("Reply (offline: queued until reconnect)");
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                             .childGap = THEME_PAD_S,
                             .childAlignment = {.y = CLAY_ALIGN_Y_BOTTOM}}}) {
                bool emoji_lit = Clay_PointerOver(CLAY_ID(THREAD_PANEL_EMOJI_ID)) || is_thread_picker;
                CLAY({
                    .id = CLAY_ID(THREAD_PANEL_EMOJI_ID),
                    .layout = {
                        .sizing = {CLAY_SIZING_FIXED(THEME_INPUT_HEIGHT),
                                   CLAY_SIZING_FIXED(THEME_INPUT_HEIGHT)},
                        .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
                    },
                    .backgroundColor = emoji_lit ? THEME_BUTTON_HOVER : THEME_INPUT_BG,
                    .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
                    .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
                }) {
                    CLAY_TEXT(CLAY_STRING(":)"), CLAY_TEXT_CONFIG({
                        .fontId = FONT_ID_BOLD,
                        .fontSize = FONT_SIZE_BODY,
                        .textColor = emoji_lit ? THEME_TEXT_ON_ACCENT : THEME_TEXT,
                    }));
                }
                input_bar_field(state, &th->input, ph, has_focus, INPUT_FIELD_THREAD, false, frame);
            }

            bool bc = th->broadcast_to_channel;
            CLAY({
                .id = CLAY_ID(THREAD_PANEL_BROADCAST_ID),
                .layout = {
                    .sizing = {.width = CLAY_SIZING_FIT(0)},
                    .padding = {6, 6, 4, 4},
                    .childGap = 6,
                    .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                },
                .backgroundColor = Clay_Hovered() ? THEME_ROW_HOVER : (Clay_Color){0},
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
                CLAY({
                    .id = CLAY_IDI(THREADS_VIEW_ITEM_ID, i),
                    .layout = {
                        .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                        .layoutDirection = CLAY_TOP_TO_BOTTOM,
                        .padding = CLAY_PADDING_ALL(THEME_PAD_M),
                        .childGap = 4,
                    },
                    .backgroundColor = Clay_Hovered() ? THEME_ROW_HOVER : THEME_INPUT_BG,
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
