#include "ui/components/chat_feed.h"

#include <time.h>

#include "ui/clay_util.h"
#include "ui/theme.h"
#include "ui/view.h"

// Messages from the same author closer together than this share one header.
#define GROUP_WINDOW_MS (5 * 60 * 1000)

static StrSlice chat_feed_format_time(Arena *frame, int64_t sent_at_ms) {
    // sent_at comes from the peer and is untrusted: any value must be safe.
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

static bool chat_feed_starts_group(const ChatMessage *prev, const ChatMessage *msg) {
    if (prev == NULL || prev->kind != msg->kind || prev->kind == MSG_KIND_SYSTEM) {
        return true;
    }
    if (!str_equals(prev->author, msg->author)) {
        return true;
    }
    int64_t gap = msg->sent_at_ms - prev->sent_at_ms;
    return gap < 0 || gap > GROUP_WINDOW_MS;
}

static void chat_feed_system_row(const ChatMessage *msg) {
    CLAY({
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .padding = {THEME_PAD_M, THEME_PAD_M, THEME_PAD_S, THEME_PAD_S},
            .childAlignment = {.x = CLAY_ALIGN_X_CENTER},
        },
    }) {
        CLAY_TEXT(clay_str(msg->body), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT_DIM,
            .wrapMode = CLAY_TEXT_WRAP_WORDS,
        }));
    }
}

static void chat_feed_header(const ChatMessage *msg, Arena *frame) {
    Clay_Color name_color = (msg->kind == MSG_KIND_OUTGOING) ? THEME_ACCENT_SELF : THEME_ACCENT_PEER;
    CLAY({.layout = {.childGap = 8, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        CLAY_TEXT(clay_str(msg->author), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_BODY,
            .textColor = name_color,
        }));
        StrSlice time_text = chat_feed_format_time(frame, msg->sent_at_ms);
        if (time_text.len > 0) {
            CLAY_TEXT(clay_str(time_text), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT_DIM,
            }));
        }
    }
}

static void chat_feed_message_row(const ChatMessage *msg, bool has_header, Arena *frame) {
    uint16_t top_pad = has_header ? 8 : 1;
    CLAY({
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_M, THEME_PAD_M, top_pad, 2},
            .childGap = 3,
        },
        .backgroundColor = Clay_Hovered() ? THEME_ROW_HOVER : THEME_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        if (has_header) {
            chat_feed_header(msg, frame);
        }
        CLAY_TEXT(clay_str(msg->body), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BODY,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_WORDS,
        }));
    }
}

static void chat_feed_empty_state(void) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                     .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
        CLAY_TEXT(CLAY_STRING("No messages yet. Say hello!"), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BODY,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT_DIM,
        }));
    }
}

void chat_feed_layout(const AppState *state, Arena *frame) {
    CLAY({
        .id = CLAY_ID(CHAT_FEED_ID),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_M, THEME_PAD_M, THEME_PAD_M, THEME_PAD_M},
        },
        .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
    }) {
        if (state->message_count == 0) {
            chat_feed_empty_state();
        }
        const ChatMessage *prev = NULL;
        for (size_t i = 0; i < state->message_count; i++) {
            const ChatMessage *msg = &state->messages[i];
            if (msg->kind == MSG_KIND_SYSTEM) {
                chat_feed_system_row(msg);
            } else {
                chat_feed_message_row(msg, chat_feed_starts_group(prev, msg), frame);
            }
            prev = msg;
        }
    }
}
