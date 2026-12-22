#include "ui/components/chat/chat_feed_internal.h"

#include <math.h>

#include "ui/components/widgets/icon.h"
#include "ui/render/rich_view.h"
#include "ui/render/view.h"

#define CHIP_GAP       4.0f
#define CHIP_GLYPH     16.0f
#define CHIP_PAD_X     7.0f
#define CHIP_INNER_GAP 5.0f

Clay_TextElementConfig *chat_feed_small_text(Clay_Color color) {
    return CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_NONE,
    });
}

void chat_feed_button(Clay_ElementId id, StrSlice label, bool is_primary) {
    bool hovered = Clay_PointerOver(id);
    Clay_Color idle = is_primary ? THEME_BUTTON : (Clay_Color){0};
    Clay_Color hover = is_primary ? THEME_BUTTON_HOVER : THEME_ROW_HOVER;
    CLAY({
        .id = id,
        .layout = {
            .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(FEED_BUTTON_H)},
            .padding = {8, 8, 0, 0},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = hovered ? hover : idle,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(clay_str(label),
                  chat_feed_small_text(is_primary ? THEME_TEXT_ON_ACCENT : THEME_TEXT));
    }
}

static float chat_feed_chip_width(StrSlice count_text) {
    float count_w = 8.0f * (float)count_text.len;
    return 2.0f * CHIP_PAD_X + CHIP_GLYPH + CHIP_INNER_GAP + count_w;
}

static void chat_feed_chip(const AppState *state, const MsgReaction *r, uint32_t id_index, StrSlice count_text,
                           Arena *frame) {
    Clay_ElementId chip_id = CLAY_IDI(CHAT_FEED_REACTION_ID, id_index);
    Clay_Color idle = r->is_mine ? THEME_ROW_ACTIVE : THEME_INPUT_BG;
    CLAY({
        .id = chip_id,
        .layout = {
            .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(FEED_CHIP_H)},
            .padding = {(uint16_t)CHIP_PAD_X, (uint16_t)CHIP_PAD_X, 0, 0},
            .childGap = (uint16_t)CHIP_INNER_GAP,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = Clay_PointerOver(chip_id) ? THEME_ROW_HOVER : idle,
        .cornerRadius = CLAY_CORNER_RADIUS(FEED_CHIP_H / 2.0f),
    }) {
        rich_view_glyph(state, str_from_cstr(r->name), CHIP_GLYPH, frame);
        CLAY_TEXT(clay_str(count_text),
                  chat_feed_small_text(r->is_mine ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT_DIM));
    }
}

void chat_feed_reactions(const AppState *state, const ChatMessage *msg, uint32_t index, float width,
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

static void chat_feed_icon_btn(Clay_ElementId id, UiIconKind kind, Arena *frame) {
    bool hovered = Clay_PointerOver(id);
    CLAY({
        .id = id,
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(FEED_BUTTON_H), CLAY_SIZING_FIXED(FEED_BUTTON_H)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = hovered ? THEME_ROW_HOVER : THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(5),
    }) {
        icon_view(kind, FEED_BUTTON_H * 0.62f, hovered ? THEME_TEXT : THEME_TEXT_DIM, frame);
    }
}

static void chat_feed_menu_item(Clay_ElementId id, const char *label, bool is_danger) {
    bool hovered = Clay_PointerOver(id);
    Clay_Color idle_text = is_danger ? THEME_STATUS_ERROR : THEME_TEXT;
    CLAY({
        .id = id,
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(FEED_BUTTON_H)},
            .padding = {10, 10, 0, 0},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = hovered ? (is_danger ? THEME_STATUS_ERROR : THEME_ROW_HOVER) : THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(5),
    }) {
        CLAY_TEXT(clay_str(str_from_cstr(label)),
                  chat_feed_small_text((hovered && is_danger) ? THEME_TEXT_ON_ACCENT : idle_text));
    }
}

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
            chat_feed_menu_item(CLAY_IDI(CHAT_FEED_REPORT_ID, index), "Report message", true);
        }
    }
}

static float chat_feed_toolbar_offset_y(uint32_t index) {
    Clay_ElementData row = Clay_GetElementData(CLAY_IDI(CHAT_FEED_ROW_ID, index));
    Clay_ElementData feed = Clay_GetElementData(chat_feed_id());
    if (row.found && feed.found && row.boundingBox.y + FEED_TOOLBAR_LIFT < feed.boundingBox.y) {
        return FEED_TOOLBAR_INSET;
    }
    return FEED_TOOLBAR_LIFT;
}

static void chat_feed_hover_actions(uint32_t index, bool is_own, bool allow_reply, bool is_pinned,
                                    bool is_saved, bool show_more, Arena *frame) {
    CLAY({
        .id = CLAY_IDI(CHAT_FEED_TOOLBAR_ID, index),
        .layout = {
            .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 4,
            .childAlignment = {.x = CLAY_ALIGN_X_RIGHT},
        },
        .floating = {
            .attachTo = CLAY_ATTACH_TO_PARENT,
            .attachPoints = {.element = CLAY_ATTACH_POINT_RIGHT_TOP, .parent = CLAY_ATTACH_POINT_RIGHT_TOP},
            .offset = {-8.0f, chat_feed_toolbar_offset_y(index)},
            .zIndex = show_more ? 4 : 2,
            .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_CAPTURE,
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

void chat_feed_row_toolbar(const AppState *state, const ChatMessage *msg, uint32_t index, bool is_hovered,
                           Arena *frame) {
    bool is_reacting_here = state->is_picker_open && state->picker_message_id == msg->id;
    bool show_more = state->prod.b != NULL && state->prod.b->msg_menu_message_id == msg->id;
    bool is_wanted = is_hovered || is_reacting_here || show_more;
    if (!is_wanted || state->modal != MODAL_NONE || msg->delivery != MSG_DELIVERY_CONFIRMED || msg->is_deleted) {
        return;
    }
    bool is_own = msg->author_id == state->self_user_id;
    bool allow_reply = msg->parent_id == 0;
    bool is_pinned = pins_contains(&state->prod.pins, state->active_channel_id, msg->id);
    bool is_saved = state->prod.b != NULL &&
                    bookmarks_contains(&state->prod.b->bookmarks, state->active_channel_id, msg->id);
    chat_feed_hover_actions(index, is_own, allow_reply, is_pinned, is_saved, show_more, frame);
}
