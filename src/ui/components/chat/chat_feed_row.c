#include "ui/components/chat/chat_feed_internal.h"

#include <time.h>

#include "core/i18n.h"

#include "ui/components/widgets/avatar.h"
#include "ui/render/rich_view.h"
#include "ui/render/view.h"

#define FEED_AVATAR_SIZE    24.0f

static StrSlice chat_feed_format_time(Arena *frame, int64_t sent_at_ms) {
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

static void chat_feed_header_text(StrSlice text, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
    }));
}

static void chat_feed_header_status(const ChatMessage *msg) {
    if (msg->delivery == MSG_DELIVERY_PENDING) {
        chat_feed_header_text(str_from_cstr("Sending..."), THEME_TEXT_DIM);
    } else if (msg->delivery == MSG_DELIVERY_QUEUED) {
        chat_feed_header_text(str_from_cstr("Sending when reconnected..."), THEME_STATUS_WAIT);
    } else if (msg->delivery == MSG_DELIVERY_FAILED) {
        chat_feed_header_text(str_from_cstr("Failed to send"), THEME_STATUS_ERROR);
    }
    if (msg->edited_at_ms > 0 && !msg->is_deleted) {
        chat_feed_header_text(str_from_cstr("(edited)"), THEME_TEXT_DIM);
    }
    if (msg->parent_id != 0 && msg->broadcast_to_channel) {
        chat_feed_header_text(str_from_cstr("replied to a thread"), THEME_LINK);
    }
}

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
        if (user != NULL && user->is_bot) {
            chat_feed_bot_pill();
        }
        if (user != NULL && user->display_name[0] != '\0') {
            chat_feed_header_text(ui_frame_format(frame, "@%s", user->name), THEME_TEXT_DIM);
        }
        StrSlice time_text = chat_feed_format_time(frame, msg->sent_at_ms);
        if (time_text.len > 0) {
            chat_feed_header_text(time_text, THEME_TEXT_DIM);
        }
        chat_feed_header_status(msg);
    }
}

void chat_feed_bot_pill(void) {
    CLAY({.layout = {.padding = {5, 5, 1, 1}}, .backgroundColor = THEME_BUTTON, .cornerRadius = CLAY_CORNER_RADIUS(4)}) {
        CLAY_TEXT(clay_str(str_from_cstr(TR("BOT"))), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT_ON_ACCENT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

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

static void chat_feed_row_text(const AppState *state, const ChatMessage *msg, StrSlice body, uint32_t index,
                               bool has_header, float width, Arena *frame) {
    size_t sel_start = 0;
    size_t sel_end = 0;
    selection_range(&state->selection, msg->id, body.len, &sel_start, &sel_end);
    bool is_unsent = msg->delivery == MSG_DELIVERY_PENDING || msg->delivery == MSG_DELIVERY_QUEUED;
    rich_view_body(state, CLAY_IDI(CHAT_FEED_BODY_ID, index), body, chat_feed_text_width(width),
                   is_unsent ? THEME_TEXT_DIM : THEME_TEXT, sel_start, sel_end, frame);
    if (!has_header && msg->edited_at_ms > 0) {
        CLAY_TEXT(CLAY_STRING("(edited)"), chat_feed_small_text(THEME_TEXT_DIM));
    }
    StrSlice first_url = {0};
    if (state->prefs.link_unfurling && rich_text_first_url(body, &first_url)) {
        chat_feed_unfurl_card(app_unfurl_lookup(state, first_url), width);
    }
}

static void chat_feed_row_content(const AppState *state, const ChatMessage *msg, uint32_t index, bool has_header,
                                  float width, Arena *frame) {
    if (msg->is_deleted) {
        CLAY_TEXT(CLAY_STRING("This message was deleted."), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_ITALIC,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT_DIM,
        }));
        return;
    }
    StrSlice body = mw_msg_body(&state->window, msg);
    SnippetMeta snippet = {0};
    if (mw_msg_card(&state->window, msg).len > 0) {
        if (!chat_feed_app_card(state, msg, index, width, frame)) {
            chat_feed_row_text(state, msg, body, index, has_header, width, frame);
            CLAY_TEXT(clay_str(str_from_cstr(TR("Card not shown: the sender is not a known app."))),
                      chat_feed_small_text(THEME_TEXT_DIM));
        }
    } else if (msg->has_attachment && snippet_parse_caption(body, &snippet)) {
        chat_feed_snippet_card(state, msg, &snippet, index, width, frame);
    } else {
        if (body.len > 0) {
            chat_feed_row_text(state, msg, body, index, has_header, width, frame);
        }
        if (msg->has_attachment) {
            chat_feed_attachment(state, msg, index, width, frame);
        }
    }
    chat_feed_translation_card(app_prod_translation_lookup(state, msg->id), index, width, frame);
}

void chat_feed_message_row(const AppState *state, size_t index, float width, const FeedMarks *marks,
                           Arena *frame) {
    const ChatMessage *msg = &state->window.items[index];
    const ChatMessage *prev = (index > 0) ? &state->window.items[index - 1] : NULL;
    uint32_t row = (uint32_t)index;
    bool has_header = chat_feed_starts_group(prev, msg);
    bool is_compact = state->prefs.density == UI_DENSITY_COMPACT;
    uint16_t top_pad = has_header ? (is_compact ? 4 : 8) : (is_compact ? 0 : 1);
    uint16_t bot_pad = (mw_msg_card(&state->window, msg).len > 0) ? 6 : (is_compact ? 1 : 2);
    uint16_t gap = is_compact ? 1 : (uint16_t)FEED_ROW_GAP;
    Clay_ElementId row_id = CLAY_IDI(CHAT_FEED_ROW_ID, row);
    bool is_hovered = Clay_PointerOver(row_id) || Clay_PointerOver(CLAY_IDI(CHAT_FEED_TOOLBAR_ID, row));
    CLAY({
        .id = row_id,
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_M, THEME_PAD_M, top_pad, bot_pad},
            .childGap = gap,
        },
        .backgroundColor = is_hovered ? THEME_ROW_HOVER : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        if (index == marks->divider) {
            chat_feed_unread_divider();
        }
        if (has_header) {
            chat_feed_header(state, msg, frame);
        }
        chat_feed_row_content(state, msg, row, has_header, width, frame);
        chat_feed_thread_bar(row, msg->reply_count, frame);
        if (msg->reaction_count > 0) {
            chat_feed_reactions(state, msg, row, width, frame);
        }
        if (index == marks->seen_row) {
            CLAY_TEXT(clay_str(marks->seen_text), chat_feed_small_text(THEME_TEXT_DIM));
        }
        chat_feed_row_toolbar(state, msg, row, is_hovered, frame);
    }
}
