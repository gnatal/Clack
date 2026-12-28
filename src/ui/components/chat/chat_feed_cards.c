#include "ui/components/chat/chat_feed_internal.h"

#include <math.h>
#include <string.h>

#include "ui/components/widgets/icon.h"
#include "ui/model/text/syntax_hl.h"
#include "ui/render/rich_view.h"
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

static void chat_feed_snippet_header(const Attachment *att, const SnippetMeta *meta, uint32_t index,
                                     bool is_expanded, Arena *frame) {
    const char *name = (meta->title[0] != '\0') ? meta->title : att->name;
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
    const Attachment *att = mw_msg_attachment(&state->window, msg);
    if (att == NULL) {
        return;
    }
    const AppSnippetCacheEntry *entry = app_prod_snippet_lookup(state, att->sha256);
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
        chat_feed_snippet_header(att, meta, index, is_expanded, frame);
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

float chat_feed_card_width(float width) {
    return fminf(520.0f, fmaxf(width - 4.0f * FEED_PAD, 220.0f));
}

static Clay_Color chat_feed_status_color(CardStatus status) {
    switch (status) {
    case CARD_STATUS_NEUTRAL: return THEME_TEXT_DIM;
    case CARD_STATUS_INFO:    return THEME_LINK;
    case CARD_STATUS_SUCCESS: return THEME_STATUS_OK;
    case CARD_STATUS_WARNING: return THEME_STATUS_WAIT;
    case CARD_STATUS_DANGER:  return THEME_STATUS_ERROR;
    }
    return THEME_TEXT_DIM;
}

static Clay_ElementId chat_feed_apps_id(AppsAction action, uint32_t slot, uint32_t option, uint32_t row) {
    return CLAY_IDI(APPS_ACTION_ID, apps_action_index(action, slot, option, row));
}

static void chat_feed_card_title(const AppState *state, const Card *card, uint32_t row, float text_w, Arena *frame) {
    if (card->title[0] == '\0') {
        return;
    }
    bool is_link = card->url[0] != '\0';
    Clay_ElementId id = chat_feed_apps_id(APPS_ACT_CARD_TITLE, 0, 0, row);
    Clay_Color link = Clay_PointerOver(id) ? THEME_LINK_HOVER : THEME_LINK;
    CLAY({.id = is_link ? id : (Clay_ElementId){0}}) {
        rich_view_wrapped(state, str_from_cstr(card->title), FONT_ID_BOLD, is_link ? link : THEME_TEXT, text_w, frame);
    }
}

static void chat_feed_card_fields(const AppState *state, const Card *card, float text_w, Arena *frame) {
    for (uint32_t i = 0; i < card->field_count; i++) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 8}}) {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(FEED_CARD_FIELD_W)}}, .clip = {.horizontal = true}}) {
                rich_view_inline(state, str_from_cstr(card->fields[i].name), FONT_ID_SMALL, THEME_TEXT_DIM, frame);
            }
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
                rich_view_wrapped(state, str_from_cstr(card->fields[i].value), FONT_ID_SMALL, THEME_TEXT,
                                  text_w - FEED_CARD_FIELD_W - 8.0f, frame);
            }
        }
    }
}

static void chat_feed_card_control(const AppState *state, const CardAction *action, uint32_t slot, uint32_t row,
                                   bool is_open, float max_w, Arena *frame) {
    AppsAction kind = (action->kind == CARD_ACTION_SELECT) ? APPS_ACT_CARD_SELECT : APPS_ACT_CARD_PRESS;
    Clay_ElementId id = chat_feed_apps_id(kind, slot, 0, row);
    bool is_hover = Clay_PointerOver(id);
    CLAY({
        .id = id,
        .layout = {.sizing = {CLAY_SIZING_FIT(0, max_w), CLAY_SIZING_FIXED(FEED_BUTTON_H)}, .padding = {8, 8, 0, 0},
                   .childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = (is_hover || is_open) ? THEME_ROW_HOVER : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(5),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        .clip = {.horizontal = true},
    }) {
        Clay_Color fg = (action->kind == CARD_ACTION_LINK) ? THEME_LINK : THEME_TEXT;
        rich_view_inline(state, str_from_cstr(action->label), FONT_ID_SMALL_BOLD, fg, frame);
        if (action->kind == CARD_ACTION_SELECT) {
            icon_view(UI_ICON_CHEVRON_DOWN, 10.0f, THEME_TEXT_DIM, frame);
        }
    }
}

static void chat_feed_card_options(const AppState *state, const CardAction *action, uint32_t slot, uint32_t row,
                                   Arena *frame) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = CLAY_PADDING_ALL(4), .childGap = 1},
          .backgroundColor = THEME_MODAL,
          .cornerRadius = CLAY_CORNER_RADIUS(6)}) {
        for (uint32_t i = 0; i < action->option_count; i++) {
            Clay_ElementId id = chat_feed_apps_id(APPS_ACT_CARD_PICK, slot, i, row);
            bool is_hover = Clay_PointerOver(id);
            CLAY({.id = id,
                  .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {8, 8, 4, 4}},
                  .backgroundColor = is_hover ? THEME_ROW_HOVER : (Clay_Color){0},
                  .cornerRadius = CLAY_CORNER_RADIUS(4)}) {
                rich_view_inline(state, str_from_cstr(action->options[i].label), FONT_ID_SMALL, THEME_TEXT, frame);
            }
        }
    }
}

static void chat_feed_card_actions(const AppState *state, const Card *card, uint64_t message_id, uint32_t row,
                                   float card_w, Arena *frame) {
    bool is_open = state->apps != NULL && state->apps->open_select_message_id == message_id && message_id != 0;
    uint32_t open_slot = is_open ? state->apps->open_select_slot : CARD_MAX_ACTIONS;
    uint32_t per_row = (card_w >= 420.0f) ? 3u : 2u;
    float row_w = card_w - FEED_CARD_PAD_X;
    for (uint32_t first = 0; first < card->action_count; first += per_row) {
        uint32_t count = card->action_count - first;
        if (count > per_row) {
            count = per_row;
        }
        float max_w = fmaxf((row_w - 6.0f * (float)(count - 1u)) / (float)count, 48.0f);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 6}}) {
            for (uint32_t i = first; i < first + count; i++) {
                chat_feed_card_control(state, &card->actions[i], i, row, i == open_slot, max_w, frame);
            }
        }
    }
    if (open_slot < card->action_count && card->actions[open_slot].kind == CARD_ACTION_SELECT) {
        chat_feed_card_options(state, &card->actions[open_slot], open_slot, row, frame);
    }
}

bool chat_feed_app_card(const AppState *state, const ChatMessage *msg, uint32_t index, float width, Arena *frame) {
    Card *card = arena_alloc(frame, sizeof(*card), _Alignof(Card));
    if (card == NULL || !app_apps_card_for_row(state, index, card)) {
        return false;
    }
    float card_w = chat_feed_card_width(width);
    float text_w = card_w - FEED_CARD_PAD_X;
    Clay_Color accent = chat_feed_status_color(card->status);
    CLAY({
        .layout = {.sizing = {CLAY_SIZING_FIXED(card_w), CLAY_SIZING_FIT(0)}, .padding = {12, 10, 8, 8},
                   .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 6},
        .backgroundColor = THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = accent, .width = {.left = 4}},
    }) {
        chat_feed_card_title(state, card, index, text_w, frame);
        if (card->text[0] != '\0') {
            rich_view_body(state, CLAY_IDI(FEED_CARD_TEXT_ID, index), str_from_cstr(card->text), text_w, THEME_TEXT, 0,
                           0, frame);
        }
        chat_feed_card_fields(state, card, text_w, frame);
        chat_feed_card_actions(state, card, msg->id, index, card_w, frame);
    }
    return true;
}
