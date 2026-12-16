#ifndef CLACK_UI_COMPONENTS_CHAT_FEED_H
#define CLACK_UI_COMPONENTS_CHAT_FEED_H

#include "core/arena.h"
#include "ui/app.h"

#define CHAT_FEED_ID     "ChatFeed"
#define CHAT_FEED_ROW_ID "MsgRow"  // CLAY_IDI(.., window index)
// Attachment controls, CLAY_IDI(.., window index) too.
#define CHAT_FEED_MEDIA_PLAY_ID  "MediaPlay"
#define CHAT_FEED_MEDIA_BOX_ID   "MediaBox"  // Picture area; plays videos.
#define CHAT_FEED_MEDIA_SCRUB_ID "MediaScrub"
#define CHAT_FEED_MEDIA_SAVE_ID  "MediaSave"
#define CHAT_FEED_MEDIA_EXPAND_ID "MediaExpand"  // Open the full-window viewer.
// Reaction chips: CLAY_IDI(.., row * UI_HIT_REACTION_STRIDE + slot).
#define CHAT_FEED_REACTION_ID     "Reaction"
#define CHAT_FEED_ADD_REACTION_ID "AddReaction"  // CLAY_IDI(.., row), on hover.
#define CHAT_FEED_REPLY_ID        "MsgReply"     // CLAY_IDI(.., row), on hover.
#define CHAT_FEED_EDIT_ID         "MsgEdit"      // CLAY_IDI(.., row), on hover (own messages).
#define CHAT_FEED_DELETE_ID       "MsgDelete"    // CLAY_IDI(.., row), on hover (own messages).
#define CHAT_FEED_THREAD_BAR_ID   "MsgThreadBar" // CLAY_IDI(.., row): "N replies • View thread".
#define CHAT_FEED_BODY_ID         "MsgBody"      // CLAY_IDI(.., row): selectable text.
// Part 14A hover actions, CLAY_IDI(.., row).
#define CHAT_FEED_PIN_ID               "MsgPin"
#define CHAT_FEED_MARK_UNREAD_ID       "MsgMarkUnread"
#define CHAT_FEED_COPY_LINK_ID         "MsgCopyLink"
#define CHAT_FEED_JUMP_UNREAD_ID       "FeedJumpUnread"  // Floating "Jump to first unread" pill.
// Part 14B message actions, snippet card, translation card.
#define CHAT_FEED_SAVE_LATER_ID        "MsgSaveLater"
#define CHAT_FEED_REMIND_ID            "MsgRemind"
#define CHAT_FEED_FORWARD_ID           "MsgForward"
#define CHAT_FEED_QUOTE_ID             "MsgQuote"
#define CHAT_FEED_TRANSLATE_ID         "MsgTranslate"
#define CHAT_FEED_MORE_ID              "MsgMore"
#define CHAT_FEED_REPORT_ID            "MsgReport"  // Part 21: report to the admins.
#define CHAT_FEED_SNIPPET_TOGGLE_ID    "SnippetToggle"
#define CHAT_FEED_SNIPPET_COPY_ID      "SnippetCopy"
#define CHAT_FEED_SNIPPET_SAVE_ID      "SnippetSave"
#define CHAT_FEED_TRANSLATE_DISMISS_ID "TranslateDismiss"

// Virtualized, scrollable message list for the loaded MessageWindow.
// Consecutive messages from the same author within a few minutes share one
// name/time header. Also implements the ui_feed_* functions of view.h.
void chat_feed_layout(const AppState *state, Arena *frame);
// For frames that do not lay the feed out (the sign-in screen): forgets the
// previous frame's rows so nothing reads their stale heights.
void chat_feed_forget_layout(void);

#endif
