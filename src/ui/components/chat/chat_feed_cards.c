#include "ui/components/chat/chat_feed_internal.h"

#include <math.h>
#include <string.h>

#include "ui/components/widgets/icon.h"
#include "ui/model/text/syntax_hl.h"
#include "ui/render/view.h"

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

static void chat_feed_snippet_header(const ChatMessage *msg, const SnippetMeta *meta, uint32_t index,
                                     bool is_expanded, Arena *frame) {
    const char *name = (meta->title[0] != '\0') ? meta->title : msg->attachment.name;
    StrSlice title = ui_frame_format(frame, "%s", name);
    StrSlice meta_lbl = ui_frame_format(frame, "[%s]  %u lines", syntax_hl_lang_name(meta->lang),
                                        (unsigned)meta->line_count);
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
        IconTool copy = {.icon = UI_ICON_COPY, .tooltip = str_from_cstr("Copy"), .is_tip_above = true};
        icon_tool(CLAY_IDI(CHAT_FEED_SNIPPET_COPY_ID, index), &copy, frame);
        chat_feed_button(CLAY_IDI(CHAT_FEED_SNIPPET_SAVE_ID, index), str_from_cstr("Save"), false);
    }
}

static void chat_feed_snippet_lines(const AppSnippetCacheEntry *entry, SyntaxLang lang) {
    const UiTheme *theme = ui_theme_active();
    uint32_t max_lines = entry->is_expanded ? SNIPPET_EXPANDED_MAX_LINES : SNIPPET_COLLAPSED_LINES;
    const char *p = entry->text;
    const char *end = entry->text + entry->text_len;
    uint32_t shown = 0;
    while (p < end && shown < max_lines) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t llen = (nl != NULL) ? (size_t)(nl - p) : (size_t)(end - p);
        if (llen > 0 && p[llen - 1u] == '\r') {
            llen--;
        }
        chat_feed_snippet_line(lang, str_make(p, llen), theme);
        shown++;
        p = (nl != NULL) ? (nl + 1) : end;
    }
    if (p < end) {
        CLAY_TEXT(CLAY_STRING("... (click Expand to view more)"), chat_feed_small_text(THEME_TEXT_DIM));
    }
}

void chat_feed_snippet_card(const AppState *state, const ChatMessage *msg,
                            const SnippetMeta *meta, uint32_t index, float width,
                            Arena *frame) {
    const AppSnippetCacheEntry *entry = app_prod_snippet_lookup(state, msg->attachment.sha256);
    bool is_expanded = (entry != NULL) && entry->is_expanded;
    float card_w = fminf(560.0f, fmaxf(width - 4.0f * FEED_PAD, 220.0f));
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(card_w), CLAY_SIZING_FIT(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
        .backgroundColor = THEME_CODE_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(8),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        chat_feed_snippet_header(msg, meta, index, is_expanded, frame);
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
                chat_feed_snippet_lines(entry, meta->lang);
            }
        }
    }
}

static void chat_feed_action_btn(Clay_ElementId id, const char *label, bool is_danger) {
    bool hovered = Clay_PointerOver(id);
    Clay_Color fg = is_danger ? (hovered ? THEME_TEXT_ON_ACCENT : THEME_STATUS_ERROR) : THEME_TEXT;
    CLAY({
        .id = id,
        .layout = {
            .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(FEED_BUTTON_H)},
            .padding = {8, 8, 0, 0},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = hovered ? (is_danger ? THEME_STATUS_ERROR : THEME_ROW_HOVER) : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(5),
    }) {
        CLAY_TEXT(clay_str(str_from_cstr(label)), chat_feed_small_text(fg));
    }
}

void chat_feed_translation_card(const AppTranslationEntry *tr, uint32_t index, float width,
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

void chat_feed_unfurl_card(const AppUnfurlEntry *entry, float width) {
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

void chat_feed_thread_bar(uint32_t index, uint32_t reply_count, Arena *frame) {
    if (reply_count == 0) {
        return;
    }
    StrSlice label = ui_frame_format(frame, "%u %s  |  View thread",
                                     (unsigned)reply_count, reply_count == 1u ? "reply" : "replies");
    Clay_ElementId bar_id = CLAY_IDI(CHAT_FEED_THREAD_BAR_ID, index);
    bool bar_hover = Clay_PointerOver(bar_id);
    CLAY({
        .id = bar_id,
        .layout = {
            .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(24)},
            .padding = {8, 8, 0, 0},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = bar_hover ? THEME_ROW_HOVER : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = bar_hover ? THEME_LINK_HOVER : THEME_LINK,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}
