#ifndef CLACK_UI_COMPONENTS_CHAT_FEED_H
#define CLACK_UI_COMPONENTS_CHAT_FEED_H

#include "core/arena.h"
#include "ui/app/app.h"

#define CHAT_FEED_ID     "ChatFeed"
#define CHAT_FEED_ROW_ID "MsgRow"
#define CHAT_FEED_MEDIA_PLAY_ID  "MediaPlay"
#define CHAT_FEED_MEDIA_BOX_ID   "MediaBox"
#define CHAT_FEED_MEDIA_SCRUB_ID "MediaScrub"
#define CHAT_FEED_MEDIA_SAVE_ID  "MediaSave"
#define CHAT_FEED_MEDIA_EXPAND_ID "MediaExpand"
#define CHAT_FEED_REACTION_ID     "Reaction"
#define CHAT_FEED_ADD_REACTION_ID "AddReaction"
#define CHAT_FEED_REPLY_ID        "MsgReply"
#define CHAT_FEED_EDIT_ID         "MsgEdit"
#define CHAT_FEED_DELETE_ID       "MsgDelete"
#define CHAT_FEED_THREAD_BAR_ID   "MsgThreadBar"
#define CHAT_FEED_BODY_ID         "MsgBody"
#define CHAT_FEED_PIN_ID               "MsgPin"
#define CHAT_FEED_MARK_UNREAD_ID       "MsgMarkUnread"
#define CHAT_FEED_COPY_LINK_ID         "MsgCopyLink"
#define CHAT_FEED_JUMP_UNREAD_ID       "FeedJumpUnread"
#define CHAT_FEED_SAVE_LATER_ID        "MsgSaveLater"
#define CHAT_FEED_REMIND_ID            "MsgRemind"
#define CHAT_FEED_FORWARD_ID           "MsgForward"
#define CHAT_FEED_QUOTE_ID             "MsgQuote"
#define CHAT_FEED_TRANSLATE_ID         "MsgTranslate"
#define CHAT_FEED_MORE_ID              "MsgMore"
#define CHAT_FEED_TOOLBAR_ID           "MsgToolbar"
#define CHAT_FEED_REPORT_ID            "MsgReport"
#define CHAT_FEED_SNIPPET_TOGGLE_ID    "SnippetToggle"
#define CHAT_FEED_SNIPPET_COPY_ID      "SnippetCopy"
#define CHAT_FEED_SNIPPET_SAVE_ID      "SnippetSave"
#define CHAT_FEED_TRANSLATE_DISMISS_ID "TranslateDismiss"
#define APPS_ACTION_ID                 "AppsAction"

void chat_feed_layout(const AppState *state, Arena *frame);
void chat_feed_forget_layout(void);

#endif
