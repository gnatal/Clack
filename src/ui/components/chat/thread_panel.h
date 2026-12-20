#ifndef CLACK_UI_COMPONENTS_THREAD_PANEL_H
#define CLACK_UI_COMPONENTS_THREAD_PANEL_H

#include "core/arena.h"
#include "ui/app/app.h"

#define THREAD_PANEL_ID            "ThreadPanel"
#define THREAD_PANEL_LIST_ID       "ThreadList"
#define THREAD_PANEL_COMPOSER_ID   "ThreadComposer"
#define THREAD_PANEL_ATTACH_ID     "ThreadAttachButton"
#define THREAD_PANEL_EMOJI_ID      "ThreadEmojiButton"
#define THREAD_PANEL_FORMAT_TOGGLE_ID "ThreadFormatToggle"
#define THREAD_PANEL_MENTION_ID    "ThreadMentionBtn"
#define THREAD_PANEL_FORMAT_BTN_ID "ThreadFormatBtn"
#define THREAD_PANEL_SEND_ID       "ThreadSendBtn"
#define THREAD_PANEL_STAGE_REMOVE_ID "ThreadStageRemove"
#define THREAD_PANEL_MEDIA_BOX_ID  "ThreadMediaBox"
#define THREAD_PANEL_MEDIA_PLAY_ID "ThreadMediaPlay"
#define THREAD_PANEL_MEDIA_SCRUB_ID "ThreadMediaScrub"
#define THREAD_PANEL_MEDIA_SAVE_ID "ThreadMediaSave"
#define THREAD_PANEL_MEDIA_EXPAND_ID "ThreadMediaExpand"
#define THREAD_PANEL_REACTION_ID   "ThreadReaction"
#define THREAD_PANEL_ADD_REACT_ID  "ThreadAddReaction"
#define THREAD_PANEL_CLOSE_ID      "ThreadCloseBtn"
#define THREAD_PANEL_BROADCAST_ID  "ThreadBroadcastToggle"
#define THREADS_VIEW_ID            "ThreadsView"
#define THREADS_VIEW_ITEM_ID       "ThreadsViewItem"

void thread_panel_layout(const AppState *state, Arena *frame);

void threads_view_layout(const AppState *state, Arena *frame);

#endif
