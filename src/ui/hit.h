#ifndef CLACK_UI_HIT_H
#define CLACK_UI_HIT_H

#include <stdint.h>

// What a mouse click landed on, resolved from the last Clay layout by
// ui_hit_test() and handled by app_handle_click(). Keeps app.c free of Clay
// element ids and view.c free of state changes.
typedef enum {
    UI_HIT_NONE,
    UI_HIT_CHANNEL,         // index = position in the sidebar (Directory order).
    UI_HIT_NEW_CHANNEL,
    UI_HIT_INVITE,
    UI_HIT_MODAL_SUBMIT,
    UI_HIT_MODAL_CANCEL,
    UI_HIT_MODAL_BACKDROP,  // Outside the dialog: dismisses it.
    UI_HIT_MODAL_PANEL,     // Inside the dialog but on nothing clickable.
    UI_HIT_ATTACH,          // The composer's attach button.
    UI_HIT_MEDIA_PLAY,      // index = feed window row; play / pause.
    UI_HIT_MEDIA_SCRUB,     // index = row; fraction = position along the bar.
    UI_HIT_MEDIA_SAVE,      // index = row.
    // Part 4: emoji.
    UI_HIT_EMOJI_BUTTON,    // The composer's emoji button: toggles the picker.
    UI_HIT_PICKER_PANEL,    // Inside the picker but on nothing clickable.
    UI_HIT_PICKER_TAB,      // index = category (EMOJI_CAT_COUNT = custom emotes).
    UI_HIT_PICKER_ITEM,     // index = UI_PICK_ITEM_* encoding below.
    UI_HIT_PICKER_ADD_EMOTE,
    UI_HIT_REACTION,        // index = row * UI_HIT_REACTION_STRIDE + reaction slot.
    UI_HIT_ADD_REACTION,    // index = row: open the picker to react.
    UI_HIT_AUTOCOMPLETE,    // index = suggestion.
    // Part 5: accounts and profiles.
    UI_HIT_MODAL_FIELD,     // index = dialog field: focus it.
    UI_HIT_PROFILE_OPEN,    // Our own name in the sidebar: profile settings.
    UI_HIT_AVATAR_PICK,     // "Upload photo..." in the profile dialog.
    UI_HIT_AVATAR_REMOVE,
    UI_HIT_SIGN_OUT,
    // Direct messages and dialogs.
    UI_HIT_MODAL_CLOSE,     // The dialog's X.
    UI_HIT_AUTH_MODE,       // index = AuthMode: a welcome screen link (sign up, forgot password...).
    UI_HIT_MEMBER,          // index = Directory user index: open DMs with them.
    UI_HIT_NEW_DM,          // The sidebar's "+" next to DIRECT MESSAGES.
    // Full-window media viewer.
    UI_HIT_MEDIA_EXPAND,    // index = feed row: open its picture or video in the viewer.
    UI_HIT_VIEWER_BACKDROP, // Around the picture: closes the viewer.
    UI_HIT_VIEWER_PANEL,    // The viewer's bars, on nothing clickable.
    UI_HIT_VIEWER_PICTURE,  // The picture itself (videos: play / pause).
    UI_HIT_VIEWER_PLAY,
    UI_HIT_VIEWER_SCRUB,    // fraction = position along the bar.
    UI_HIT_VIEWER_CLOSE,
    UI_HIT_VIEWER_FULLSCREEN,
    UI_HIT_VIEWER_SAVE,
    // Part 6: voice and video calls.
    UI_HIT_CALL_VOICE,
    UI_HIT_CALL_VIDEO,
    UI_HIT_CALL_ACCEPT,
    UI_HIT_CALL_ACCEPT_VIDEO,
    UI_HIT_CALL_DECLINE,
    UI_HIT_CALL_MUTE,
    UI_HIT_CALL_CAMERA,
    UI_HIT_CALL_SCREEN,
    UI_HIT_CALL_BLUR,
    UI_HIT_CALL_HANGUP,
    UI_HIT_CALL_DEVICES,
    UI_HIT_CALL_RELAY,
    UI_HIT_CALL_PICK_MIC,      // index = device index in CallDeviceList.mics
    UI_HIT_CALL_PICK_SPEAKER,  // index = device index in CallDeviceList.speakers
    UI_HIT_CALL_PICK_CAMERA,   // index = device index in CallDeviceList.cameras
    // Part 19: Group Huddles & Call Polish.
    UI_HIT_HUDDLE_TOGGLE,
    UI_HIT_HUDDLE_MUTE,
    UI_HIT_HUDDLE_VIDEO,
    UI_HIT_HUDDLE_SCREEN,
    UI_HIT_HUDDLE_RECORD,
    UI_HIT_HUDDLE_BLUR,
    UI_HIT_HUDDLE_CAPTIONS,
    UI_HIT_HUDDLE_THREAD,
    UI_HIT_HUDDLE_LEAVE,
    UI_HIT_HUDDLE_CLEAR_ANNOTATE,
    // Part 9: E2EE key change warning acceptance.
    UI_HIT_E2EE_TRUST_KEY,
    // Part 10: local search and group membership.
    UI_HIT_SEARCH_OPEN,
    UI_HIT_SEARCH_RESULT,   // index = hit in AppSearch.hits.
    UI_HIT_MEMBERS_OPEN,
    UI_HIT_MEMBER_REMOVE,   // index = position in the active channel's member list.
    UI_HIT_LEAVE_CHANNEL,
    // Part 11: VS Code theme engine & Preferences modal.
    UI_HIT_SETTINGS_OPEN,
    UI_HIT_SETTINGS_TAB,          // index = SettingsTab.
    UI_HIT_THEME_SELECT_PRESET,   // index = built-in VS Code preset index.
    UI_HIT_THEME_SELECT_CUSTOM,   // index = AppState.custom_themes index.
    UI_HIT_THEME_IMPORT,          // Pick a VS Code *-color-theme.json file.
    UI_HIT_ZOOM_OUT,
    UI_HIT_ZOOM_IN,
    UI_HIT_ZOOM_RESET,
    UI_HIT_DENSITY_SET,           // index = UiDensity (0 comfortable, 1 compact).
    UI_HIT_REDUCED_MOTION_TOGGLE,
    // Part 12: Threads, Edit/Delete, Formatting toolbar, Opt-in Link Unfurling.
    UI_HIT_LINK_UNFURL_TOGGLE,
    UI_HIT_FORMAT_TOGGLE,
    UI_HIT_FORMAT_APPLY,          // index = InputFormatKind.
    UI_HIT_EDIT_CANCEL,
    UI_HIT_COMPOSER_FIELD,
    UI_HIT_THREAD_FIELD,
    UI_HIT_MSG_REPLY,             // index = feed row.
    UI_HIT_MSG_EDIT,              // index = feed row.
    UI_HIT_MSG_DELETE,            // index = feed row.
    UI_HIT_THREAD_CLOSE,
    UI_HIT_THREAD_BROADCAST_TOGGLE,
    UI_HIT_THREAD_EMOJI_BUTTON,
    UI_HIT_THREAD_REACTION,       // index = row * UI_HIT_REACTION_STRIDE + reaction slot.
    UI_HIT_THREAD_ADD_REACTION,   // index = thread reply row.
    UI_HIT_THREADS_VIEW,
    UI_HIT_THREADS_ITEM,          // index = AppThreadsView.items index.
    // Part 12 fixes: composer send/staged tray + thread attachments & toolbar.
    UI_HIT_INPUT_SEND,
    UI_HIT_STAGE_REMOVE,          // index = staged attachment slot.
    UI_HIT_THREAD_ATTACH,
    UI_HIT_THREAD_FORMAT_TOGGLE,
    UI_HIT_THREAD_FORMAT_APPLY,   // index = InputFormatKind.
    UI_HIT_THREAD_SEND,
    UI_HIT_THREAD_STAGE_REMOVE,   // index = thread staged attachment slot.
    UI_HIT_THREAD_MEDIA_PLAY,     // index = thread reply row or APP_THREAD_ROOT_MEDIA_INDEX.
    UI_HIT_THREAD_MEDIA_SCRUB,
    UI_HIT_THREAD_MEDIA_SAVE,
    UI_HIT_THREAD_MEDIA_EXPAND,
    // Part 13: the Activity Bar.
    UI_HIT_WORKSPACE_TILE,        // index = workspace position.
    UI_HIT_WORKSPACE_ADD,
    UI_HIT_WORKSPACE_INVITE_CREATE,  // Settings: copy a new invite link.
    // Slack-style composer toolbar actions.
    UI_HIT_MENTION_INSERT,
    UI_HIT_INPUT_VIDEO,
    UI_HIT_INPUT_MIC,
    UI_HIT_INPUT_CODE,
    UI_HIT_THREAD_MENTION_INSERT,
    // Part 14A: pins, unreads, receipts and permalinks.
    UI_HIT_MSG_PIN,               // index = feed row: pin or unpin.
    UI_HIT_MSG_MARK_UNREAD,       // index = feed row.
    UI_HIT_MSG_COPY_LINK,         // index = feed row.
    UI_HIT_PINS_OPEN,             // The header's pin badge: toggles the panel.
    UI_HIT_PINS_CLOSE,
    UI_HIT_PIN_JUMP,              // index = AppProductivity.pin_rows index.
    UI_HIT_PIN_UNPIN,             // index = AppProductivity.pin_rows index.
    UI_HIT_UNREADS_FILTER,        // The sidebar's "All Unreads" row.
    UI_HIT_JUMP_UNREAD,           // The feed's "Jump to first unread" pill.
    UI_HIT_READ_RECEIPTS_TOGGLE,  // Settings: opt-in read receipts.
    // Part 14B: Later, Reminders, Scheduled, Forward/Quote, Snippets, Translation.
    UI_HIT_LATER_VIEW,
    UI_HIT_SCHEDULED_VIEW,
    UI_HIT_LATER_TAB,             // index = BookmarkStatus.
    UI_HIT_BOOKMARK_JUMP,         // index = BookmarkTable index.
    UI_HIT_BOOKMARK_STATUS,       // index = item_idx * 4 + next_status.
    UI_HIT_BOOKMARK_REMOVE,       // index = BookmarkTable index.
    UI_HIT_REMINDER_SNOOZE,       // index = minutes (e.g. 20 or 60).
    UI_HIT_REMINDER_COMPLETE,     // index = ReminderTable index (UINT32_MAX = active due banner).
    UI_HIT_REMINDER_REMOVE,       // index = ReminderTable index.
    UI_HIT_REMINDER_JUMP,
    UI_HIT_SCHEDULED_EDIT,        // index = AppProdB.scheduled index.
    UI_HIT_SCHEDULED_SEND_NOW,    // index = AppProdB.scheduled index.
    UI_HIT_SCHEDULED_CANCEL,      // index = AppProdB.scheduled index.
    UI_HIT_MSG_SAVE_LATER,        // index = feed row.
    UI_HIT_MSG_REMIND,            // index = feed row.
    UI_HIT_MSG_FORWARD,           // index = feed row.
    UI_HIT_MSG_QUOTE,             // index = feed row.
    UI_HIT_MSG_TRANSLATE,         // index = feed row.
    UI_HIT_MSG_MORE,              // index = feed row.
    UI_HIT_SEND_LATER_MENU,
    UI_HIT_SEND_LATER_PRESET,     // index = preset (0..3).
    UI_HIT_SNIPPET_OPEN,
    UI_HIT_SNIPPET_TOGGLE,        // index = feed row.
    UI_HIT_SNIPPET_COPY,          // index = feed row.
    UI_HIT_SNIPPET_SAVE,          // index = feed row.
    UI_HIT_TRANSLATE_DISMISS,     // index = feed row.
    UI_HIT_REMIND_PRESET,         // index = preset (0..3).
    UI_HIT_FORWARD_TARGET,        // index = Directory channel index.
    UI_HIT_SNIPPET_LANG_PREV,
    UI_HIT_SNIPPET_LANG_NEXT,
    UI_HIT_TRANSLATE_TOGGLE,
    UI_HIT_TRANSLATE_CONFIGURE,
    // Part 15.
    UI_HIT_ACCOUNT_ACTION,        // index = account_action_index(AccountAction, param).
    UI_HIT_CHANNEL_ACTION,        // Part 16: index = channel_action_index(ChannelAction, param).
    UI_HIT_USER_CARD,             // index = Directory user index: their profile card.
    // Part 21.
    UI_HIT_ADMIN_ACTION,          // index = admin_action_index(AdminAction, param).
    UI_HIT_MSG_REPORT,            // index = feed row: report it to the admins.
    // Part 22.
    UI_HIT_POLISH_ACTION,         // index = polish_action_index(PolishAction, param).
} UiHitKind;

// Picker items: standard emoji index, or a custom emote index with this bit.
#define UI_PICK_ITEM_CUSTOM_BIT 0x10000u
#define UI_HIT_REACTION_STRIDE  32u

typedef struct {
    UiHitKind kind;
    uint32_t index;
    float fraction;  // 0..1 across the element (UI_HIT_MEDIA_SCRUB, UI_HIT_VIEWER_SCRUB).
} UiHit;

#endif
