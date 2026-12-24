#ifndef CLACK_UI_COMPONENTS_CHAT_FEED_INTERNAL_H
#define CLACK_UI_COMPONENTS_CHAT_FEED_INTERNAL_H

#include "ui/render/clay_util.h"
#include "ui/components/chat/chat_feed.h"
#include "ui/model/text/snippet.h"
#include "ui/theme/theme.h"

#define FEED_PAD      ((float)THEME_PAD_M)
#define FEED_ROW_GAP  3.0f
#define FEED_CHIP_H   26.0f
#define FEED_BUTTON_H 24.0f
#define FEED_TOOLBAR_LIFT  (-20.0f)
#define FEED_TOOLBAR_INSET 2.0f

typedef struct {
    size_t first;
    size_t end;
    size_t count;
    const float *heights;
} FeedLastLayout;

typedef struct {
    size_t divider;
    size_t seen_row;
    StrSlice seen_text;
    bool show_jump_pill;
} FeedMarks;

Clay_ElementId chat_feed_id(void);
float chat_feed_width(void);
float chat_feed_text_width(float feed_width);
bool chat_feed_starts_group(const ChatMessage *prev, const ChatMessage *msg);
float *chat_feed_heights(const MessageWindow *window, float width, Arena *frame);
float chat_feed_max_scroll(Clay_ScrollContainerData *data);
const FeedLastLayout *chat_feed_last_layout(void);

void chat_feed_message_row(const AppState *state, size_t index, float width, const FeedMarks *marks,
                           Arena *frame);

Clay_TextElementConfig *chat_feed_small_text(Clay_Color color);
void chat_feed_button(Clay_ElementId id, StrSlice label, bool is_primary);
void chat_feed_reactions(const AppState *state, const ChatMessage *msg, uint32_t index, float width,
                         Arena *frame);
void chat_feed_row_toolbar(const AppState *state, const ChatMessage *msg, uint32_t index, bool is_hovered,
                           Arena *frame);

float chat_feed_attachment_height(const Attachment *att, float feed_width);
void chat_feed_attachment(const AppState *state, const ChatMessage *msg, uint32_t index, float width,
                          Arena *frame);

void chat_feed_snippet_card(const AppState *state, const ChatMessage *msg,
                            const SnippetMeta *meta, uint32_t index, float width,
                            Arena *frame);
void chat_feed_translation_card(const AppTranslationEntry *tr, uint32_t index, float width,
                                Arena *frame);
void chat_feed_unfurl_card(const AppUnfurlEntry *entry, float width);
#define FEED_CARD_TEXT_ID "AppCardText"
#define FEED_CARD_PAD_X   22.0f
#define FEED_CARD_FIELD_W 120.0f

bool chat_feed_app_card(const AppState *state, const ChatMessage *msg, uint32_t index, float width, Arena *frame);
float chat_feed_card_width(float width);
void chat_feed_bot_pill(void);
void chat_feed_thread_bar(uint32_t index, uint32_t reply_count, Arena *frame);

#endif
