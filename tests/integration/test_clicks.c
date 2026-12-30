#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include "core/card.h"
#include "core/i18n.h"
#include "crypto/crypto.h"
#include "media/cache.h"
#include "test_tmpdir.h"
#include "test_util.h"
#include "ui/app/app_internal.h"
#include "ui/components/chat/chat_feed.h"
#include "ui/components/chat/chat_feed_internal.h"
#include "ui/components/chat/emoji_picker.h"
#include "ui/components/chat/input_bar.h"
#include "ui/components/chat/key_change_notice.h"
#include "ui/components/chat/thread_panel.h"
#include "ui/components/dialogs/admin_console.h"
#include "ui/components/dialogs/channel_views.h"
#include "ui/components/dialogs/media_viewer.h"
#include "ui/components/dialogs/modals.h"
#include "ui/components/dialogs/welcome.h"
#include "ui/components/navigation/activity_bar.h"
#include "ui/components/navigation/cache_replaced_banner.h"
#include "ui/components/navigation/channel_header.h"
#include "ui/components/navigation/sidebar.h"
#include "ui/components/panels/call_bar.h"
#include "ui/components/panels/member_list.h"
#include "ui/components/panels/pins_panel.h"
#include "ui/components/panels/productivity_views.h"
#include "ui/components/panels/unreads_view.h"
#include "ui/components/settings/account_views.h"
#include "ui/components/settings/settings_modal.h"
#include "ui/platform/a11y.h"
#include "ui/render/clay_util.h"
#include "ui/render/render.h"
#include "ui/render/text.h"
#include "ui/render/view.h"

#define WIN_W 1200.0f
#define WIN_H 760.0f

#define CLAY_TEST_MAX_ELEMENTS      1536
#define CLAY_TEST_MAX_MEASURE_WORDS 4096

#define USER_SELF      1u
#define USER_ALICE     2u
#define USER_BOT       3u
#define USER_OTHER_BOT 4u

#define CH_GENERAL 10u
#define CH_RANDOM  11u
#define CH_DM      12u

#define MSG_PLAIN  100u
#define MSG_CARD   101u
#define MSG_FORGED 102u

#define CARD_JSON                                                                                       \
    "{\"title\":\"Release v1.0\",\"url\":\"https://example.com/release\","                              \
    "\"text\":\"[docs](https://example.com/docs) before shipping\","                                    \
    "\"fields\":[{\"name\":\"Env\",\"value\":\"prod\"}],"                                                \
    "\"actions\":["                                                                                     \
    "{\"type\":\"button\",\"id\":\"approve\",\"label\":\"Approve\",\"value\":\"ok\"},"                  \
    "{\"type\":\"select\",\"id\":\"region\",\"label\":\"Region\",\"options\":["                         \
    "{\"label\":\"US\",\"value\":\"us\"},{\"label\":\"EU\",\"value\":\"eu\"},"                          \
    "{\"label\":\"AP\",\"value\":\"ap\"}]},"                                                            \
    "{\"type\":\"link\",\"label\":\"Logs\",\"url\":\"https://example.com/logs\"},"                      \
    "{\"type\":\"button\",\"id\":\"rollback\",\"label\":\"Rollback\",\"value\":\"rb\"},"                \
    "{\"type\":\"button\",\"id\":\"cancel\",\"label\":\"Cancel\",\"value\":\"no\"}"                     \
    "]}"

typedef struct {
    AppState *state;
    Arena frame;
    UiText *text;
    uint32_t clay_errors;
    uint32_t cmd_count;
    NetCommandType last_cmd_type;
    uint64_t last_channel_id;
    uint64_t last_message_id;
    uint8_t last_action_index;
    uint8_t last_option_index;
    char last_command_name[PROTO_MAX_NAME_BYTES + 1];
    char last_command_args[PROTO_MAX_COMMAND_ARGS_BYTES + 1];
    uint32_t url_count;
    char last_url[UNFURL_MAX_URL_BYTES];
    uint32_t sidebar_sync_count;
    uint64_t last_sidebar_version;
    uint8_t last_sidebar_blob[PROTO_MAX_SIDEBAR_BLOB_BYTES];
    size_t last_sidebar_blob_len;
    CanvasDoc canvas_peer;
    uint32_t canvas_op_count;
    uint64_t canvas_nonce;
} ClickHarness;

typedef struct {
    const char *label;
    uint32_t offset;
    UiHitKind expected;
    uint32_t expected_index;
} HitCase;

static ClickHarness *g_active_harness = NULL;

static const HitCase ACTION_HIT_CASES[] = {
    {SIDEBAR_ROW_ID, 2u, UI_HIT_CHANNEL, 2u},
    {UNREADS_VIEW_ITEM_ID, 1u, UI_HIT_CHANNEL, 1u},
    {SIDEBAR_NEW_CHANNEL_ID, 0u, UI_HIT_NEW_CHANNEL, 0u},
    {CHANNEL_HEADER_INVITE_ID, 0u, UI_HIT_INVITE, 0u},
    {MODAL_SUBMIT_ID, 0u, UI_HIT_MODAL_SUBMIT, 0u},
    {MODAL_CANCEL_ID, 0u, UI_HIT_MODAL_CANCEL, 0u},
    {INPUT_BAR_ATTACH_ID, 0u, UI_HIT_ATTACH, 0u},
    {CHAT_FEED_MEDIA_PLAY_ID, 1u, UI_HIT_MEDIA_PLAY, 1u},
    {CHAT_FEED_MEDIA_SCRUB_ID, 1u, UI_HIT_MEDIA_SCRUB, 1u},
    {CHAT_FEED_MEDIA_SAVE_ID, 1u, UI_HIT_MEDIA_SAVE, 1u},
    {INPUT_BAR_EMOJI_ID, 0u, UI_HIT_EMOJI_BUTTON, 0u},
    {EMOJI_PICKER_TAB_ID, 1u, UI_HIT_PICKER_TAB, 1u},
    {EMOJI_PICKER_ITEM_ID, 2u, UI_HIT_PICKER_ITEM, 2u},
    {EMOJI_PICKER_ADD_ID, 0u, UI_HIT_PICKER_ADD_EMOTE, 0u},
    {CHAT_FEED_REACTION_ID, 3u, UI_HIT_REACTION, 3u},
    {CHAT_FEED_ADD_REACTION_ID, 1u, UI_HIT_ADD_REACTION, 1u},
    {INPUT_BAR_SUGGESTION_ID, 2u, UI_HIT_AUTOCOMPLETE, 2u},
    {INPUT_BAR_FIELD_ID, INPUT_FIELD_MODAL + 1u, UI_HIT_MODAL_FIELD, 1u},
    {SIDEBAR_PROFILE_ID, 0u, UI_HIT_PROFILE_OPEN, 0u},
    {MODAL_AVATAR_PICK_ID, 0u, UI_HIT_AVATAR_PICK, 0u},
    {MODAL_AVATAR_REMOVE_ID, 0u, UI_HIT_AVATAR_REMOVE, 0u},
    {MODAL_AVATAR_CROP_ID, 0u, UI_HIT_AVATAR_CROP, 0u},
    {MODAL_AVATAR_ZOOM_ID, 0u, UI_HIT_AVATAR_ZOOM, 0u},
    {MODAL_AVATAR_ZOOM_STEP_ID, 1u, UI_HIT_AVATAR_ZOOM_STEP, 1u},
    {MODAL_SIGN_OUT_ID, 0u, UI_HIT_SIGN_OUT, 0u},
    {MODAL_CLOSE_ID, 0u, UI_HIT_MODAL_CLOSE, 0u},
    {WELCOME_MODE_ID, 1u, UI_HIT_AUTH_MODE, 1u},
    {WELCOME_MODE_ID, AUTH_MODE_SSO, UI_HIT_AUTH_MODE, AUTH_MODE_SSO},
    {MEMBER_LIST_ROW_ID, 4u, UI_HIT_MEMBER, 4u},
    {SIDEBAR_NEW_DM_ID, 0u, UI_HIT_NEW_DM, 0u},
    {CHAT_FEED_MEDIA_EXPAND_ID, 1u, UI_HIT_MEDIA_EXPAND, 1u},
    {VIEWER_PICTURE_ID, 0u, UI_HIT_VIEWER_PICTURE, 0u},
    {VIEWER_PLAY_ID, 0u, UI_HIT_VIEWER_PLAY, 0u},
    {VIEWER_SCRUB_ID, 0u, UI_HIT_VIEWER_SCRUB, 0u},
    {VIEWER_CLOSE_ID, 0u, UI_HIT_VIEWER_CLOSE, 0u},
    {VIEWER_FULLSCREEN_ID, 0u, UI_HIT_VIEWER_FULLSCREEN, 0u},
    {VIEWER_SAVE_ID, 0u, UI_HIT_VIEWER_SAVE, 0u},
    {CHANNEL_HEADER_CALL_ID, 0u, UI_HIT_CALL_VOICE, 0u},
    {CHANNEL_HEADER_VIDEO_ID, 0u, UI_HIT_CALL_VIDEO, 0u},
    {CALL_BAR_ACCEPT_ID, 0u, UI_HIT_CALL_ACCEPT, 0u},
    {CALL_BAR_ACCEPT_VIDEO_ID, 0u, UI_HIT_CALL_ACCEPT_VIDEO, 0u},
    {CALL_BAR_DECLINE_ID, 0u, UI_HIT_CALL_DECLINE, 0u},
    {CALL_BAR_MUTE_ID, 0u, UI_HIT_CALL_MUTE, 0u},
    {CALL_BAR_CAM_ID, 0u, UI_HIT_CALL_CAMERA, 0u},
    {CALL_BAR_SCREEN_ID, 0u, UI_HIT_CALL_SCREEN, 0u},
    {CALL_BAR_DRAW_ID, 0u, UI_HIT_CALL_DRAW, 0u},
    {CALL_BAR_CLEAR_DRAWINGS_ID, 0u, UI_HIT_CALL_CLEAR_DRAWINGS, 0u},
    {CALL_BAR_SHARED_SCREEN_ID, 0u, UI_HIT_CALL_SHARED_SCREEN, 0u},
    {CALL_BAR_BLUR_ID, 0u, UI_HIT_CALL_BLUR, 0u},
    {CALL_BAR_HANGUP_ID, 0u, UI_HIT_CALL_HANGUP, 0u},
    {CHANNEL_HEADER_DEVICES_ID, 0u, UI_HIT_CALL_DEVICES, 0u},
    {CALL_BAR_RELAY_ID, 0u, UI_HIT_CALL_RELAY, 0u},
    {MODAL_CALL_MIC_ID, 1u, UI_HIT_CALL_PICK_MIC, 1u},
    {MODAL_CALL_SPEAKER_ID, 1u, UI_HIT_CALL_PICK_SPEAKER, 1u},
    {MODAL_CALL_CAMERA_ID, 1u, UI_HIT_CALL_PICK_CAMERA, 1u},
    {CHANNEL_HEADER_HUDDLE_ID, 0u, UI_HIT_HUDDLE_TOGGLE, 0u},
    {HUDDLE_BAR_MUTE_ID, 0u, UI_HIT_HUDDLE_MUTE, 0u},
    {HUDDLE_BAR_VIDEO_ID, 0u, UI_HIT_HUDDLE_VIDEO, 0u},
    {HUDDLE_BAR_SCREEN_ID, 0u, UI_HIT_HUDDLE_SCREEN, 0u},
    {HUDDLE_BAR_RECORD_ID, 0u, UI_HIT_HUDDLE_RECORD, 0u},
    {HUDDLE_BAR_BLUR_ID, 0u, UI_HIT_HUDDLE_BLUR, 0u},
    {HUDDLE_BAR_CAPTIONS_ID, 0u, UI_HIT_HUDDLE_CAPTIONS, 0u},
    {HUDDLE_BAR_CAPTIONS_MODEL_ID, 0u, UI_HIT_CAPTIONS_MODEL, 0u},
    {SETTINGS_CAPTIONS_MODEL_ID, 0u, UI_HIT_CAPTIONS_MODEL, 0u},
    {HUDDLE_BAR_THREAD_ID, 0u, UI_HIT_HUDDLE_THREAD, 0u},
    {HUDDLE_BAR_LEAVE_ID, 0u, UI_HIT_HUDDLE_LEAVE, 0u},
    {CHANNEL_HEADER_TRUST_KEY_ID, 0u, UI_HIT_E2EE_TRUST_KEY, 0u},
    {KEY_NOTICE_TRUST_KEY_ID, 3u, UI_HIT_E2EE_TRUST_KEY, 4u},
    {CHANNEL_HEADER_SEARCH_ID, 0u, UI_HIT_SEARCH_OPEN, 0u},
    {MODAL_SEARCH_HIT_ID, 2u, UI_HIT_SEARCH_RESULT, 2u},
    {CHANNEL_HEADER_MEMBERS_ID, 0u, UI_HIT_MEMBERS_OPEN, 0u},
    {MODAL_MEMBER_REMOVE_ID, 2u, UI_HIT_MEMBER_REMOVE, 2u},
    {MODAL_LEAVE_ID, 0u, UI_HIT_LEAVE_CHANNEL, 0u},
    {SIDEBAR_SETTINGS_ID, 0u, UI_HIT_SETTINGS_OPEN, 0u},
    {SETTINGS_TAB_ID, 2u, UI_HIT_SETTINGS_TAB, 2u},
    {SETTINGS_THEME_PRESET_ID, 1u, UI_HIT_THEME_SELECT_PRESET, 1u},
    {SETTINGS_THEME_CUSTOM_ID, 1u, UI_HIT_THEME_SELECT_CUSTOM, 1u},
    {SETTINGS_THEME_IMPORT_ID, 0u, UI_HIT_THEME_IMPORT, 0u},
    {SETTINGS_ZOOM_OUT_ID, 0u, UI_HIT_ZOOM_OUT, 0u},
    {SETTINGS_ZOOM_IN_ID, 0u, UI_HIT_ZOOM_IN, 0u},
    {SETTINGS_ZOOM_RESET_ID, 0u, UI_HIT_ZOOM_RESET, 0u},
    {SETTINGS_DENSITY_ID, 1u, UI_HIT_DENSITY_SET, 1u},
    {SETTINGS_REDUCED_MOTION_ID, 0u, UI_HIT_REDUCED_MOTION_TOGGLE, 0u},
    {SETTINGS_LINK_UNFURL_ID, 0u, UI_HIT_LINK_UNFURL_TOGGLE, 0u},
    {INPUT_BAR_FORMAT_TOGGLE_ID, 0u, UI_HIT_FORMAT_TOGGLE, 0u},
    {INPUT_BAR_FORMAT_BTN_ID, 1u, UI_HIT_FORMAT_APPLY, 1u},
    {INPUT_BAR_EDIT_CANCEL_ID, 0u, UI_HIT_EDIT_CANCEL, 0u},
    {INPUT_BAR_FIELD_ID, INPUT_FIELD_COMPOSER, UI_HIT_COMPOSER_FIELD, 0u},
    {INPUT_BAR_FIELD_ID, INPUT_FIELD_THREAD, UI_HIT_THREAD_FIELD, 0u},
    {CHAT_FEED_REPLY_ID, 1u, UI_HIT_MSG_REPLY, 1u},
    {CHAT_FEED_EDIT_ID, 1u, UI_HIT_MSG_EDIT, 1u},
    {CHAT_FEED_DELETE_ID, 1u, UI_HIT_MSG_DELETE, 1u},
    {THREAD_PANEL_CLOSE_ID, 0u, UI_HIT_THREAD_CLOSE, 0u},
    {THREAD_PANEL_BROADCAST_ID, 0u, UI_HIT_THREAD_BROADCAST_TOGGLE, 0u},
    {THREAD_PANEL_EMOJI_ID, 0u, UI_HIT_THREAD_EMOJI_BUTTON, 0u},
    {THREAD_PANEL_REACTION_ID, 2u, UI_HIT_THREAD_REACTION, 2u},
    {THREAD_PANEL_ADD_REACT_ID, 2u, UI_HIT_THREAD_ADD_REACTION, 2u},
    {SIDEBAR_THREADS_ID, 0u, UI_HIT_THREADS_VIEW, 0u},
    {THREADS_VIEW_ITEM_ID, 2u, UI_HIT_THREADS_ITEM, 2u},
    {INPUT_BAR_SEND_ID, 0u, UI_HIT_INPUT_SEND, 0u},
    {INPUT_BAR_STAGE_REMOVE_ID, 1u, UI_HIT_STAGE_REMOVE, 1u},
    {INPUT_BAR_STAGE_ERROR_DISMISS_ID, 1u, UI_HIT_STAGE_ERROR_DISMISS, 1u},
    {THREAD_PANEL_ATTACH_ID, 0u, UI_HIT_THREAD_ATTACH, 0u},
    {THREAD_PANEL_FORMAT_TOGGLE_ID, 0u, UI_HIT_THREAD_FORMAT_TOGGLE, 0u},
    {THREAD_PANEL_FORMAT_BTN_ID, 1u, UI_HIT_THREAD_FORMAT_APPLY, 1u},
    {THREAD_PANEL_SEND_ID, 0u, UI_HIT_THREAD_SEND, 0u},
    {THREAD_PANEL_STAGE_REMOVE_ID, 1u, UI_HIT_THREAD_STAGE_REMOVE, 1u},
    {THREAD_PANEL_MEDIA_PLAY_ID, 1u, UI_HIT_THREAD_MEDIA_PLAY, 1u},
    {THREAD_PANEL_MEDIA_SCRUB_ID, 1u, UI_HIT_THREAD_MEDIA_SCRUB, 1u},
    {THREAD_PANEL_MEDIA_SAVE_ID, 1u, UI_HIT_THREAD_MEDIA_SAVE, 1u},
    {THREAD_PANEL_MEDIA_EXPAND_ID, 1u, UI_HIT_THREAD_MEDIA_EXPAND, 1u},
    {ACTIVITY_BAR_TILE_ID, 1u, UI_HIT_WORKSPACE_TILE, 1u},
    {ACTIVITY_BAR_ADD_ID, 0u, UI_HIT_WORKSPACE_ADD, 0u},
    {SETTINGS_INVITE_LINK_ID, 0u, UI_HIT_WORKSPACE_INVITE_CREATE, 0u},
    {INPUT_BAR_MENTION_ID, 0u, UI_HIT_MENTION_INSERT, 0u},
    {INPUT_BAR_VIDEO_ID, 0u, UI_HIT_INPUT_VIDEO, 0u},
    {INPUT_BAR_MIC_ID, 0u, UI_HIT_INPUT_MIC, 0u},
    {INPUT_BAR_CODE_ID, 0u, UI_HIT_INPUT_CODE, 0u},
    {THREAD_PANEL_MENTION_ID, 0u, UI_HIT_THREAD_MENTION_INSERT, 0u},
    {CHAT_FEED_PIN_ID, 1u, UI_HIT_MSG_PIN, 1u},
    {CHAT_FEED_MARK_UNREAD_ID, 1u, UI_HIT_MSG_MARK_UNREAD, 1u},
    {CHAT_FEED_COPY_LINK_ID, 1u, UI_HIT_MSG_COPY_LINK, 1u},
    {CHANNEL_HEADER_PINS_ID, 0u, UI_HIT_PINS_OPEN, 0u},
    {PINS_PANEL_CLOSE_ID, 0u, UI_HIT_PINS_CLOSE, 0u},
    {PINS_PANEL_JUMP_ID, 1u, UI_HIT_PIN_JUMP, 1u},
    {PINS_PANEL_UNPIN_ID, 1u, UI_HIT_PIN_UNPIN, 1u},
    {SIDEBAR_UNREADS_ID, 0u, UI_HIT_UNREADS_VIEW, 0u},
    {CHAT_FEED_JUMP_UNREAD_ID, 0u, UI_HIT_JUMP_UNREAD, 0u},
    {SETTINGS_READ_RECEIPTS_ID, 0u, UI_HIT_READ_RECEIPTS_TOGGLE, 0u},
    {SIDEBAR_LATER_ID, 0u, UI_HIT_LATER_VIEW, 0u},
    {SIDEBAR_SCHEDULED_ID, 0u, UI_HIT_SCHEDULED_VIEW, 0u},
    {PROD_LATER_TAB_ID, 2u, UI_HIT_LATER_TAB, 2u},
    {PROD_BOOKMARK_JUMP_ID, 1u, UI_HIT_BOOKMARK_JUMP, 1u},
    {PROD_BOOKMARK_STATUS_ID, 1u, UI_HIT_BOOKMARK_STATUS, 1u},
    {PROD_BOOKMARK_REMOVE_ID, 1u, UI_HIT_BOOKMARK_REMOVE, 1u},
    {PROD_REMINDER_SNOOZE_ID, 20u, UI_HIT_REMINDER_SNOOZE, 20u},
    {PROD_REMINDER_COMPLETE_ID, 1u, UI_HIT_REMINDER_COMPLETE, 1u},
    {PROD_REMINDER_RESTORE_ID, 2u, UI_HIT_REMINDER_RESTORE, 2u},
    {PROD_REMINDER_REMOVE_ID, 1u, UI_HIT_REMINDER_REMOVE, 1u},
    {PROD_REMINDER_JUMP_ID, 0u, UI_HIT_REMINDER_JUMP, 0u},
    {PROD_SCHEDULED_EDIT_ID, 1u, UI_HIT_SCHEDULED_EDIT, 1u},
    {PROD_SCHEDULED_SEND_NOW_ID, 1u, UI_HIT_SCHEDULED_SEND_NOW, 1u},
    {PROD_SCHEDULED_CANCEL_ID, 1u, UI_HIT_SCHEDULED_CANCEL, 1u},
    {CHAT_FEED_SAVE_LATER_ID, 1u, UI_HIT_MSG_SAVE_LATER, 1u},
    {CHAT_FEED_REMIND_ID, 1u, UI_HIT_MSG_REMIND, 1u},
    {CHAT_FEED_FORWARD_ID, 1u, UI_HIT_MSG_FORWARD, 1u},
    {CHAT_FEED_QUOTE_ID, 1u, UI_HIT_MSG_QUOTE, 1u},
    {CHAT_FEED_TRANSLATE_ID, 1u, UI_HIT_MSG_TRANSLATE, 1u},
    {CHAT_FEED_MORE_ID, 1u, UI_HIT_MSG_MORE, 1u},
    {INPUT_BAR_SEND_LATER_ID, 0u, UI_HIT_SEND_LATER_MENU, 0u},
    {INPUT_BAR_SEND_LATER_PRESET_ID, 3u, UI_HIT_SEND_LATER_PRESET, 3u},
    {INPUT_BAR_SNIPPET_ID, 0u, UI_HIT_SNIPPET_OPEN, 0u},
    {CHAT_FEED_SNIPPET_TOGGLE_ID, 1u, UI_HIT_SNIPPET_TOGGLE, 1u},
    {CHAT_FEED_SNIPPET_COPY_ID, 1u, UI_HIT_SNIPPET_COPY, 1u},
    {CHAT_FEED_SNIPPET_SAVE_ID, 1u, UI_HIT_SNIPPET_SAVE, 1u},
    {CHAT_FEED_TRANSLATE_DISMISS_ID, 1u, UI_HIT_TRANSLATE_DISMISS, 1u},
    {MODAL_REMIND_PRESET_ID, 1u, UI_HIT_REMIND_PRESET, 1u},
    {MODAL_FORWARD_TARGET_ID, 1u, UI_HIT_FORWARD_TARGET, 1u},
    {KEY_NOTICE_DISMISS_ID, 1u, UI_HIT_KEY_NOTICE_DISMISS, 1u},
    {CACHE_REPLACED_DISMISS_ID, 0u, UI_HIT_CACHE_NOTICE_DISMISS, 0u},
    {MODAL_SNIPPET_LANG_PREV_ID, 0u, UI_HIT_SNIPPET_LANG_PREV, 0u},
    {MODAL_SNIPPET_LANG_NEXT_ID, 0u, UI_HIT_SNIPPET_LANG_NEXT, 0u},
    {SETTINGS_TRANSLATE_TOGGLE_ID, 0u, UI_HIT_TRANSLATE_TOGGLE, 0u},
    {SETTINGS_TRANSLATE_CONFIG_ID, 0u, UI_HIT_TRANSLATE_CONFIGURE, 0u},
    {ACCOUNT_ACTION_ID, 0x00010002u, UI_HIT_ACCOUNT_ACTION, 0x00010002u},
    {CHANNEL_ACTION_ID, 0x00020003u, UI_HIT_CHANNEL_ACTION, 0x00020003u},
    {ACCOUNT_USER_ID, 5u, UI_HIT_USER_CARD, 5u},
    {ADMIN_ACTION_ID, 0x00030004u, UI_HIT_ADMIN_ACTION, 0x00030004u},
    {APPS_ACTION_ID, 0x40000001u, UI_HIT_APPS_ACTION, 0x40000001u},
    {CHAT_FEED_REPORT_ID, 1u, UI_HIT_MSG_REPORT, 1u},
    {POLISH_ACTION_ID, 0x00010001u, UI_HIT_POLISH_ACTION, 0x00010001u},
    {ACTIVITY_BAR_USER_ID, 0u, UI_HIT_USER_MENU_TOGGLE, 0u},
};

static Clay_Dimensions measure_fixed(Clay_StringSlice text, Clay_TextElementConfig *config, void *userdata) {
    (void)config;
    (void)userdata;
    return (Clay_Dimensions){(float)text.length * 8.0f, 16.0f};
}

static void on_clay_error(Clay_ErrorData error) {
    if (g_active_harness != NULL) {
        g_active_harness->clay_errors++;
    }
    fprintf(stderr, "clay error %d: %.*s\n", (int)error.errorType,
            (int)error.errorText.length, error.errorText.chars);
}

static void peer_apply_canvas_op(ClickHarness *h, const NetCommand *cmd) {
    const AppDocState *docs = &h->state->chan->docs;
    static uint8_t plain[CANVAS_MAX_OP_BYTES];
    size_t len = 0;
    DocOpContext ctx = {.channel_id = cmd->data.doc_op.channel_id, .doc_id = cmd->data.doc_op.doc_id,
                        .doc_kind = (uint8_t)PROTO_DOC_CANVAS, .author_id = USER_SELF};
    CHECK(docs->key_count > 0 &&
          doc_op_open(&h->state->e2ee.identity.pub, &ctx, &docs->keys[docs->key_count - 1u],
                      bytes_make(cmd->data.doc_op.ciphertext, cmd->data.doc_op.ciphertext_len), plain,
                      sizeof(plain), &len) == ERR_OK);
    CHECK(canvas_apply(&h->canvas_peer, bytes_make(plain, len)) == ERR_OK);
    h->canvas_op_count++;
    h->canvas_nonce = cmd->data.doc_op.client_nonce;
}

static void on_send_command(const NetCommand *cmd, void *userdata) {
    ClickHarness *h = userdata;
    h->cmd_count++;
    h->last_cmd_type = cmd->type;
    if (cmd->type == NET_CMD_COMMAND_INVOKE) {
        h->last_channel_id = cmd->data.command_invoke.channel_id;
        str_copy_truncated(h->last_command_name, sizeof(h->last_command_name),
                           str_from_cstr(cmd->data.command_invoke.name));
        str_copy_truncated(h->last_command_args, sizeof(h->last_command_args),
                           str_make(cmd->data.command_invoke.args, cmd->data.command_invoke.args_len));
    } else if (cmd->type == NET_CMD_CARD_ACTION) {
        h->last_channel_id = cmd->data.card_action.channel_id;
        h->last_message_id = cmd->data.card_action.message_id;
        h->last_action_index = cmd->data.card_action.action_index;
        h->last_option_index = cmd->data.card_action.option_index;
    } else if (cmd->type == NET_CMD_PIN_SET) {
        h->last_channel_id = cmd->data.pin_set.channel_id;
        h->last_message_id = cmd->data.pin_set.message_id;
    } else if (cmd->type == NET_CMD_SIDEBAR_SYNC) {
        h->sidebar_sync_count++;
        h->last_sidebar_version = cmd->data.sidebar_sync.version;
        size_t n = cmd->data.sidebar_sync.blob_len;
        if (n > sizeof(h->last_sidebar_blob)) {
            n = sizeof(h->last_sidebar_blob);
        }
        if (cmd->data.sidebar_sync.blob != NULL && n > 0) {
            memcpy(h->last_sidebar_blob, cmd->data.sidebar_sync.blob, n);
        }
        h->last_sidebar_blob_len = n;
    } else if (cmd->type == NET_CMD_DOC_OP && cmd->data.doc_op.doc_kind == PROTO_DOC_CANVAS) {
        peer_apply_canvas_op(h, cmd);
    }
}

static void on_open_url(StrSlice url, void *userdata) {
    ClickHarness *h = userdata;
    h->url_count++;
    str_copy_truncated(h->last_url, sizeof(h->last_url), url);
}

static void harness_layout(ClickHarness *h) {
    AppState *state = h->state;
    state->window_w = WIN_W;
    state->window_h = WIN_H;
    Clay_SetLayoutDimensions((Clay_Dimensions){WIN_W, WIN_H});
    arena_reset(&h->frame);
    (void)ui_build_layout(state, h->text, &h->frame);
    if (state->should_scroll_to_bottom) {
        ui_feed_scroll_to_bottom();
        arena_reset(&h->frame);
        (void)ui_build_layout(state, h->text, &h->frame);
        state->should_scroll_to_bottom = false;
    }
    FeedLayoutInfo info = ui_feed_layout_info(state, &h->frame);
    app_feed_after_layout(state, &info);
    arena_reset(&h->frame);
    CHECK(h->clay_errors == 0u);
}

static bool harness_lookup_element(Clay_ElementId wanted, Clay_BoundingBox *out_box) {
    static ClayElementInfo elements[CLAY_TEST_MAX_ELEMENTS];
    size_t count = clay_util_list_elements(elements, CLAY_TEST_MAX_ELEMENTS);
    for (size_t i = 0; i < count; i++) {
        if (elements[i].id.id == wanted.id) {
            if (out_box != NULL) {
                *out_box = elements[i].box;
            }
            return elements[i].box.width > 0.0f && elements[i].box.height > 0.0f;
        }
    }
    return false;
}

static bool harness_find_box(ClickHarness *h, Clay_ElementId wanted, Clay_BoundingBox *out_box) {
    harness_layout(h);
    return harness_lookup_element(wanted, out_box);
}

static UiHit harness_press_point(ClickHarness *h, float x, float y) {
    Clay_SetPointerState((Clay_Vector2){x, y}, false);
    harness_layout(h);
    UiHit hit = app_handle_pointer_press(h->state, x, y, 1u, false, &h->frame);
    Clay_SetPointerState((Clay_Vector2){-1.0f, -1.0f}, false);
    arena_reset(&h->frame);
    return hit;
}

static void harness_click_id(ClickHarness *h, Clay_ElementId wanted, UiHitKind expected_kind,
                             uint32_t expected_index) {
    Clay_BoundingBox box = {0};
    CHECK(harness_find_box(h, wanted, &box));
    UiHit elem_hit = ui_hit_for_element(wanted);
    CHECK(elem_hit.kind == expected_kind && elem_hit.index == expected_index);
    UiHit hit = harness_press_point(h, box.x + box.width * 0.5f, box.y + box.height * 0.5f);
    CHECK(hit.kind == expected_kind && hit.index == expected_index);
}

static void register_command(AppState *state, uint64_t cmd_id, uint64_t bot_id, const char *name,
                             const char *usage, const char *desc) {
    NetEvent evt = {.type = NET_EVT_COMMAND};
    evt.data.command.command_id = cmd_id;
    evt.data.command.bot_id = bot_id;
    str_copy_truncated(evt.data.command.name, sizeof(evt.data.command.name), str_from_cstr(name));
    str_copy_truncated(evt.data.command.usage, sizeof(evt.data.command.usage), str_from_cstr(usage));
    str_copy_truncated(evt.data.command.description, sizeof(evt.data.command.description), str_from_cstr(desc));
    app_apps_on_net_event(state, &evt);
}

static void insert_msg(AppState *state, uint64_t id, uint64_t author_id, const char *author,
                       const char *body, int64_t sent_ms) {
    ChatMessageInput in = {
        .id = id,
        .author_id = author_id,
        .author = str_from_cstr(author),
        .body = str_from_cstr(body),
        .sent_at_ms = sent_ms,
    };
    CHECK(mw_insert(&state->window, &in, MW_TRIM_OLDEST) == MW_INSERTED);
}

static void seed_workspace(AppState *state) {
    DirChannel *ch = NULL;
    CHECK(dir_upsert_user(&state->dir, USER_SELF, str_from_cstr("me"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_user(&state->dir, USER_ALICE, str_from_cstr("alice"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_user(&state->dir, USER_BOT, str_from_cstr("deploybot"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_user(&state->dir, USER_OTHER_BOT, str_from_cstr("otherbot"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    dir_find_user(&state->dir, USER_BOT)->is_bot = true;
    dir_find_user(&state->dir, USER_OTHER_BOT)->is_bot = true;

    CHECK(dir_upsert_channel(&state->dir, CH_GENERAL, str_from_cstr("general"), &ch) == ERR_OK);
    CHECK(dir_upsert_channel(&state->dir, CH_RANDOM, str_from_cstr("random"), &ch) == ERR_OK);
    CHECK(dir_upsert_dm(&state->dir, CH_DM, USER_ALICE, &ch) == ERR_OK);
    CHECK(dir_add_member(&state->dir, CH_GENERAL, USER_SELF) == ERR_OK);
    CHECK(dir_add_member(&state->dir, CH_GENERAL, USER_ALICE) == ERR_OK);
    CHECK(dir_add_member(&state->dir, CH_GENERAL, USER_BOT) == ERR_OK);
    CHECK(dir_add_member(&state->dir, CH_RANDOM, USER_SELF) == ERR_OK);
    CHECK(dir_add_member(&state->dir, CH_RANDOM, USER_ALICE) == ERR_OK);

    state->self_user_id = USER_SELF;
    state->has_account = true;
    state->conn_status = CONN_STATUS_ONLINE;
    state->active_channel_id = CH_GENERAL;
    state->modal = MODAL_NONE;
    mw_reset(&state->window, CH_GENERAL);

    register_command(state, 1u, USER_BOT, "deploy", "<env>", "Ship a release");
    register_command(state, 2u, USER_BOT, "ping", "", "Check bot");
    register_command(state, 3u, USER_OTHER_BOT, "secret", "", "Not in channel");
}

static void reset_composer(AppState *state, const char *text) {
    input_edit_clear(&state->input);
    if (text != NULL && text[0] != '\0') {
        CHECK(input_edit_insert(&state->input, str_from_cstr(text)));
    }
    state->apps->is_dismissed = false;
    state->apps->suggestion_index = 0;
}

static void check_command_popup_footer_blocks_feed(ClickHarness *h) {
    AppState *state = h->state;
    Clay_BoundingBox popup = {0};
    reset_composer(state, "/d");
    CHECK(harness_find_box(h, CLAY_ID("CommandPopup"), &popup));
    h->url_count = 0;
    UiHit hit = harness_press_point(h, popup.x + popup.width * 0.5f, popup.y + popup.height - 6.0f);
    CHECK(hit.kind == UI_HIT_NONE);
    CHECK(!state->selection.is_active && !state->selection.is_dragging);
    CHECK(h->url_count == 0u);
    reset_composer(state, "");
}

static void check_command_popup_clicks(ClickHarness *h) {
    AppState *state = h->state;
    Clay_ElementId pick0 = CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_COMMAND_PICK, 0, 0, 0));
    Clay_ElementId pick1 = CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_COMMAND_PICK, 0, 0, 1));

    reset_composer(state, "/d");
    CHECK(!harness_find_box(h, pick1, NULL));
    harness_click_id(h, pick0, UI_HIT_APPS_ACTION, pick0.offset);
    CHECK(str_equals(input_edit_text(&state->input), str_from_cstr("/deploy ")));

    CHECK(input_edit_insert(&state->input, str_from_cstr("prod --fast")));
    uint32_t cmds = h->cmd_count;
    harness_click_id(h, pick0, UI_HIT_APPS_ACTION, pick0.offset);
    CHECK(h->cmd_count == cmds + 1u && h->last_cmd_type == NET_CMD_COMMAND_INVOKE);
    CHECK(h->last_channel_id == CH_GENERAL && strcmp(h->last_command_name, "deploy") == 0);
    CHECK(strcmp(h->last_command_args, "prod --fast") == 0 && input_edit_text(&state->input).len == 0);

    reset_composer(state, "/p");
    harness_click_id(h, pick0, UI_HIT_APPS_ACTION, pick0.offset);
    CHECK(str_equals(input_edit_text(&state->input), str_from_cstr("/ping ")));
    cmds = h->cmd_count;
    harness_click_id(h, pick0, UI_HIT_APPS_ACTION, pick0.offset);
    CHECK(h->cmd_count == cmds + 1u && strcmp(h->last_command_name, "ping") == 0 && h->last_command_args[0] == '\0');

    reset_composer(state, "/r");
    harness_click_id(h, pick0, UI_HIT_APPS_ACTION, pick0.offset);
    CHECK(str_equals(input_edit_text(&state->input), str_from_cstr("/remind ")));
    CHECK(input_edit_insert(&state->input, str_from_cstr("me in 20m stretch")));
    uint32_t rem_before = state->prod.b->reminders.count;
    harness_click_id(h, pick0, UI_HIT_APPS_ACTION, pick0.offset);
    CHECK(state->prod.b->reminders.count == rem_before + 1u);

    state->conn_status = CONN_STATUS_SIGNED_OUT;
    reset_composer(state, "/ping ");
    cmds = h->cmd_count;
    harness_click_id(h, pick0, UI_HIT_APPS_ACTION, pick0.offset);
    CHECK(h->cmd_count == cmds && state->apps->ephemeral_count == 1u);
    Clay_ElementId dismiss0 = CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_EPHEMERAL_DISMISS, 0, 0, 0));
    harness_click_id(h, dismiss0, UI_HIT_APPS_ACTION, dismiss0.offset);
    CHECK(state->apps->ephemeral_count == 0u);
    state->conn_status = CONN_STATUS_ONLINE;
    reset_composer(state, "");
}

static void seed_card_messages(AppState *state) {
    char card_body[2048];
    int n = snprintf(card_body, sizeof(card_body), "Release v1.0%s%s", CARD_MARKER, CARD_JSON);
    CHECK(n > 0 && (size_t)n < sizeof(card_body));
    mw_reset(&state->window, CH_GENERAL);
    insert_msg(state, MSG_PLAIN, USER_ALICE, "alice", "Hello team", 1700000000000ll);
    insert_msg(state, MSG_CARD, USER_BOT, "deploybot", card_body, 1700000060000ll);
    insert_msg(state, MSG_FORGED, USER_ALICE, "alice", card_body, 1700000120000ll);
    state->should_scroll_to_bottom = true;
}

static void check_card_select_and_offline(ClickHarness *h, uint32_t row) {
    AppState *state = h->state;
    Clay_ElementId sel = CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_CARD_SELECT, 1, 0, row));
    Clay_ElementId opt2 = CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_CARD_PICK, 1, 2, row));

    CHECK(!harness_find_box(h, opt2, NULL));
    harness_click_id(h, sel, UI_HIT_APPS_ACTION, sel.offset);
    CHECK(state->apps->open_select_message_id == MSG_CARD && state->apps->open_select_slot == 1u);

    uint32_t cmds = h->cmd_count;
    harness_click_id(h, opt2, UI_HIT_APPS_ACTION, opt2.offset);
    CHECK(h->cmd_count == cmds + 1u && h->last_cmd_type == NET_CMD_CARD_ACTION);
    CHECK(h->last_channel_id == CH_GENERAL && h->last_message_id == MSG_CARD);
    CHECK(h->last_action_index == 1u && h->last_option_index == 2u && state->apps->open_select_message_id == 0u);

    harness_click_id(h, sel, UI_HIT_APPS_ACTION, sel.offset);
    CHECK(state->apps->open_select_message_id == MSG_CARD);
    harness_click_id(h, sel, UI_HIT_APPS_ACTION, sel.offset);
    CHECK(state->apps->open_select_message_id == 0u);

    state->conn_status = CONN_STATUS_SIGNED_OUT;
    Clay_ElementId btn0 = CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_CARD_PRESS, 0, 0, row));
    cmds = h->cmd_count;
    harness_click_id(h, btn0, UI_HIT_APPS_ACTION, btn0.offset);
    CHECK(h->cmd_count == cmds && state->apps->ephemeral_count == 1u);
    Clay_ElementId dismiss0 = CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_EPHEMERAL_DISMISS, 0, 0, 0));
    harness_click_id(h, dismiss0, UI_HIT_APPS_ACTION, dismiss0.offset);
    CHECK(state->apps->ephemeral_count == 0u);
    state->conn_status = CONN_STATUS_ONLINE;
}

static void check_card_button_clicks(ClickHarness *h) {
    AppState *state = h->state;
    seed_card_messages(state);
    uint32_t row = 1u;
    uint32_t forged_row = 2u;

    Clay_ElementId forged_btn = CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_CARD_PRESS, 0, 0, forged_row));
    CHECK(!harness_find_box(h, forged_btn, NULL));

    Clay_ElementId btn0 = CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_CARD_PRESS, 0, 0, row));
    uint32_t cmds = h->cmd_count;
    harness_click_id(h, btn0, UI_HIT_APPS_ACTION, btn0.offset);
    CHECK(h->cmd_count == cmds + 1u && h->last_cmd_type == NET_CMD_CARD_ACTION && h->last_message_id == MSG_CARD);
    CHECK(h->last_action_index == 0u && h->last_option_index == 0u);

    Clay_ElementId btn3 = CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_CARD_PRESS, 3, 0, row));
    cmds = h->cmd_count;
    harness_click_id(h, btn3, UI_HIT_APPS_ACTION, btn3.offset);
    CHECK(h->cmd_count == cmds + 1u && h->last_action_index == 3u && h->last_option_index == 0u);

    Clay_ElementId link2 = CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_CARD_PRESS, 2, 0, row));
    cmds = h->cmd_count;
    uint32_t urls = h->url_count;
    harness_click_id(h, link2, UI_HIT_APPS_ACTION, link2.offset);
    CHECK(h->cmd_count == cmds && h->url_count == urls + 1u && strcmp(h->last_url, "https://example.com/logs") == 0);

    Clay_ElementId title = CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_CARD_TITLE, 0, 0, row));
    urls = h->url_count;
    harness_click_id(h, title, UI_HIT_APPS_ACTION, title.offset);
    CHECK(h->url_count == urls + 1u && strcmp(h->last_url, "https://example.com/release") == 0);

    if (h->text != NULL) {
        Clay_BoundingBox card_text = {0};
        CHECK(harness_find_box(h, CLAY_IDI(FEED_CARD_TEXT_ID, row), &card_text));
        urls = h->url_count;
        UiHit hit = harness_press_point(h, card_text.x + 8.0f, card_text.y + 8.0f);
        CHECK(hit.kind == UI_HIT_NONE && h->url_count == urls + 1u);
        CHECK(strcmp(h->last_url, "https://example.com/docs") == 0);
    }

    check_card_select_and_offline(h, row);
    check_command_popup_footer_blocks_feed(h);
}

static void check_scrolled_off_card_does_not_steal_input_clicks(ClickHarness *h) {
    AppState *state = h->state;
    char card_body[2048];
    int n = snprintf(card_body, sizeof(card_body), "Release v1.0%s%s", CARD_MARKER, CARD_JSON);
    CHECK(n > 0 && (size_t)n < sizeof(card_body));

    mw_reset(&state->window, CH_GENERAL);
    int64_t ts = 1700000000000ll;
    for (uint64_t i = 0; i < 18u; i++) {
        insert_msg(state, 200u + i, USER_ALICE, "alice", "Filler message line", ts + (int64_t)i * 600000ll);
    }
    uint32_t card_row = (uint32_t)state->window.count;
    insert_msg(state, 500u, USER_BOT, "deploybot", card_body, ts + 18ll * 600000ll);
    for (uint64_t i = 0; i < 6u; i++) {
        insert_msg(state, 501u + i, USER_ALICE, "alice", "Trailing line", ts + (19ll + (int64_t)i) * 600000ll);
    }
    state->should_scroll_to_bottom = false;
    harness_layout(h);
    Clay_ScrollContainerData scroll = Clay_GetScrollContainerData(CLAY_ID(CHAT_FEED_ID));
    CHECK(scroll.found && scroll.scrollPosition != NULL);
    scroll.scrollPosition->y = 0.0f;

    Clay_BoundingBox input_box = {0};
    Clay_BoundingBox btn_box = {0};
    Clay_ElementId btn0 = CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_CARD_PRESS, 0, 0, card_row));
    CHECK(harness_find_box(h, CLAY_IDI(INPUT_BAR_FIELD_ID, INPUT_FIELD_COMPOSER), &input_box));

    bool overlapped = false;
    for (int step = 0; step < 30; step++) {
        if (harness_find_box(h, btn0, &btn_box) &&
            btn_box.y + btn_box.height > input_box.y && btn_box.y < input_box.y + input_box.height) {
            overlapped = true;
            break;
        }
        ui_feed_scroll_by(-35.0f);
    }
    CHECK(overlapped);

    float px = btn_box.x + btn_box.width * 0.5f;
    float py = (btn_box.y > input_box.y ? btn_box.y : input_box.y) + 4.0f;
    uint32_t cmds = h->cmd_count;
    UiHit hit = harness_press_point(h, px, py);
    CHECK(hit.kind == UI_HIT_COMPOSER_FIELD && h->cmd_count == cmds);
}

static void check_activity_bar_clicks(ClickHarness *h) {
    AppState *state = h->state;
    state->rail.count = 2u;
    state->rail.active = 0u;
    state->rail.can_add = true;
    str_copy_truncated(state->rail.tiles[0].initials, sizeof(state->rail.tiles[0].initials), str_from_cstr("W1"));
    state->rail.tiles[0].unread = 12u;
    state->rail.tiles[0].status = STATUS_DOT_ONLINE;
    str_copy_truncated(state->rail.tiles[1].initials, sizeof(state->rail.tiles[1].initials), str_from_cstr("W2"));
    state->rail.tiles[1].unread = 5u;
    state->rail.tiles[1].status = STATUS_DOT_ONLINE;

    Clay_ElementId tile1 = CLAY_IDI(ACTIVITY_BAR_TILE_ID, 1u);
    Clay_BoundingBox box = {0};
    CHECK(harness_find_box(h, tile1, &box));
    UiHit hit = harness_press_point(h, box.x + box.width - 2.0f, box.y + 2.0f);
    CHECK(hit.kind == UI_HIT_WORKSPACE_TILE && hit.index == 1u && state->requested_workspace == 2u);
    state->requested_workspace = 0u;
    hit = harness_press_point(h, box.x + box.width - 2.0f, box.y + box.height - 2.0f);
    CHECK(hit.kind == UI_HIT_WORKSPACE_TILE && hit.index == 1u && state->requested_workspace == 2u);
    state->requested_workspace = 0u;

    harness_click_id(h, CLAY_ID(ACTIVITY_BAR_ADD_ID), UI_HIT_WORKSPACE_ADD, 0u);
    CHECK(state->wants_add_workspace);
    state->wants_add_workspace = false;

    CHECK(harness_find_box(h, CLAY_ID(ACTIVITY_BAR_USER_ID), &box));
    hit = harness_press_point(h, box.x + box.width - 2.0f, box.y + box.height - 2.0f);
    CHECK(hit.kind == UI_HIT_USER_MENU_TOGGLE && state->notify.is_user_menu_open);
    harness_click_id(h, CLAY_ID(SIDEBAR_SETTINGS_ID), UI_HIT_SETTINGS_OPEN, 0u);
    CHECK(state->modal == MODAL_PROFILE && !state->notify.is_user_menu_open);
    harness_click_id(h, CLAY_ID(MODAL_CLOSE_ID), UI_HIT_MODAL_CLOSE, 0u);
    CHECK(state->modal == MODAL_NONE);
}

static void harness_drag_sidebar(ClickHarness *h, float x0, float y0, float x1, float y1,
                                 SidebarDropKind expected_drop, uint64_t expected_target) {
    Clay_SetPointerState((Clay_Vector2){x0, y0}, false);
    harness_layout(h);
    (void)app_handle_pointer_press(h->state, x0, y0, 1u, false, &h->frame);
    CHECK(app_sidebar_drag_is_armed(h->state));
    app_handle_pointer_drag(h->state, x1, y1, &h->frame);
    CHECK(app_sidebar_drag_is_active(h->state));
    CHECK(h->state->chan->drag.drop.kind == expected_drop);
    if (expected_target != 0) {
        CHECK(h->state->chan->drag.drop.target_channel_id == expected_target);
    }
    Clay_SetPointerState((Clay_Vector2){x1, y1}, true);
    harness_layout(h);
    app_handle_pointer_release(h->state, x1, y1, &h->frame);
    CHECK(!app_sidebar_drag_is_armed(h->state) && !app_sidebar_drag_is_active(h->state));
    Clay_SetPointerState((Clay_Vector2){-1.0f, -1.0f}, false);
    arena_reset(&h->frame);
}

static Clay_BoundingBox harness_channel_box(ClickHarness *h, uint64_t channel_id) {
    int32_t idx = dir_channel_index(&h->state->dir, channel_id);
    CHECK(idx >= 0);
    Clay_BoundingBox box = {0};
    CHECK(harness_find_box(h, CLAY_IDI(SIDEBAR_ROW_ID, (uint32_t)idx), &box));
    return box;
}

static void check_sidebar_sync_roundtrip(ClickHarness *h, uint64_t expected_first) {
    static uint8_t plain[PROTO_MAX_SIDEBAR_BLOB_BYTES];
    size_t plain_len = 0;
    CHECK(doc_sidebar_open(&h->state->e2ee.identity, h->state->self_user_id, h->last_sidebar_version,
                           bytes_make(h->last_sidebar_blob, h->last_sidebar_blob_len), plain,
                           sizeof(plain), &plain_len) == ERR_OK);
    SidebarLayout decoded;
    CHECK(sidebar_decode(bytes_make(plain, plain_len), &decoded) == ERR_OK);
    CHECK(decoded.sort == SIDEBAR_SORT_CUSTOM && decoded.custom_order_count >= 3u);
    CHECK(decoded.custom_order[0] == expected_first);
}

static void check_sidebar_drag_reorder(ClickHarness *h, uint64_t ch_alpha, uint64_t ch_zebra) {
    AppState *state = h->state;
    Clay_BoundingBox b_alpha = harness_channel_box(h, ch_alpha);
    Clay_BoundingBox b_gen = harness_channel_box(h, CH_GENERAL);
    Clay_BoundingBox b_rand = harness_channel_box(h, CH_RANDOM);
    Clay_BoundingBox b_zebra = harness_channel_box(h, ch_zebra);
    CHECK(b_alpha.y < b_gen.y && b_gen.y < b_rand.y && b_rand.y < b_zebra.y);

    uint32_t syncs = h->sidebar_sync_count;
    Clay_SetPointerState((Clay_Vector2){b_rand.x + 12.0f, b_rand.y + 10.0f}, false);
    harness_layout(h);
    (void)app_handle_pointer_press(state, b_rand.x + 12.0f, b_rand.y + 10.0f, 1u, false, &h->frame);
    app_handle_pointer_drag(state, b_rand.x + 14.0f, b_rand.y + 11.0f, &h->frame);
    CHECK(!app_sidebar_drag_is_active(state));
    app_handle_pointer_release(state, b_rand.x + 14.0f, b_rand.y + 11.0f, &h->frame);
    CHECK(state->chan->layout.sort == SIDEBAR_SORT_ALPHA && h->sidebar_sync_count == syncs);

    harness_drag_sidebar(h, b_zebra.x + 12.0f, b_zebra.y + b_zebra.height * 0.5f,
                         b_gen.x + 12.0f, b_gen.y + 3.0f, SIDEBAR_DROP_BEFORE_ROW, CH_GENERAL);
    CHECK(state->chan->layout.sort == SIDEBAR_SORT_CUSTOM && h->sidebar_sync_count == syncs + 1u);
    check_sidebar_sync_roundtrip(h, ch_alpha);
    b_alpha = harness_channel_box(h, ch_alpha);
    b_zebra = harness_channel_box(h, ch_zebra);
    b_gen = harness_channel_box(h, CH_GENERAL);
    b_rand = harness_channel_box(h, CH_RANDOM);
    CHECK(b_alpha.y < b_zebra.y && b_zebra.y < b_gen.y && b_gen.y < b_rand.y);

    syncs = h->sidebar_sync_count;
    harness_drag_sidebar(h, b_alpha.x + 12.0f, b_alpha.y + b_alpha.height * 0.5f,
                         b_rand.x + 12.0f, b_rand.y + b_rand.height - 3.0f, SIDEBAR_DROP_AFTER_ROW, CH_RANDOM);
    CHECK(h->sidebar_sync_count == syncs + 1u);
    b_zebra = harness_channel_box(h, ch_zebra);
    b_gen = harness_channel_box(h, CH_GENERAL);
    b_rand = harness_channel_box(h, CH_RANDOM);
    b_alpha = harness_channel_box(h, ch_alpha);
    CHECK(b_zebra.y < b_gen.y && b_gen.y < b_rand.y && b_rand.y < b_alpha.y);

    syncs = h->sidebar_sync_count;
    harness_drag_sidebar(h, b_zebra.x + 12.0f, b_zebra.y + b_zebra.height * 0.5f,
                         b_gen.x + 12.0f, b_gen.y + 3.0f, SIDEBAR_DROP_NONE, 0u);
    CHECK(h->sidebar_sync_count == syncs);

    Clay_BoundingBox b_dm = harness_channel_box(h, CH_DM);
    harness_drag_sidebar(h, b_gen.x + 12.0f, b_gen.y + b_gen.height * 0.5f,
                         b_dm.x + 12.0f, b_dm.y + 4.0f, SIDEBAR_DROP_NONE, 0u);
    harness_drag_sidebar(h, b_dm.x + 12.0f, b_dm.y + b_dm.height * 0.5f,
                         b_gen.x + 12.0f, b_gen.y + 4.0f, SIDEBAR_DROP_NONE, 0u);
    CHECK(h->sidebar_sync_count == syncs);
}

static void check_sidebar_drag_sections(ClickHarness *h, uint64_t ch_alpha, uint64_t ch_zebra) {
    AppState *state = h->state;
    uint32_t work_id = 0;
    CHECK(sidebar_section_create(&state->chan->layout, str_from_cstr("Work"), &work_id) == ERR_OK);
    Clay_ElementId work_hdr = CLAY_IDI(CHANNEL_ACTION_ID,
                                       channel_action_index(CH_ACT_GROUP_TOGGLE,
                                                            ((uint32_t)SIDEBAR_GROUP_SECTION << 8) | 0u));
    Clay_BoundingBox b_work = {0};
    CHECK(harness_find_box(h, work_hdr, &b_work));
    Clay_BoundingBox b_rand = harness_channel_box(h, CH_RANDOM);
    harness_drag_sidebar(h, b_rand.x + 12.0f, b_rand.y + b_rand.height * 0.5f,
                         b_work.x + 12.0f, b_work.y + b_work.height * 0.5f, SIDEBAR_DROP_INTO_GROUP, 0u);
    CHECK(sidebar_section_of(&state->chan->layout, CH_RANDOM) == work_id);

    state->chan->layout.sections[0].is_collapsed = true;
    Clay_BoundingBox b_dm = harness_channel_box(h, CH_DM);
    CHECK(harness_find_box(h, work_hdr, &b_work));
    harness_drag_sidebar(h, b_dm.x + 12.0f, b_dm.y + b_dm.height * 0.5f,
                         b_work.x + 12.0f, b_work.y + b_work.height * 0.5f, SIDEBAR_DROP_INTO_GROUP, 0u);
    CHECK(sidebar_section_of(&state->chan->layout, CH_DM) == work_id);
    state->chan->layout.sections[0].is_collapsed = false;

    Clay_ElementId chan_hdr = CLAY_IDI(CHANNEL_ACTION_ID,
                                       channel_action_index(CH_ACT_GROUP_TOGGLE,
                                                            (uint32_t)SIDEBAR_GROUP_CHANNELS << 8));
    Clay_BoundingBox b_ch_hdr = {0};
    CHECK(harness_find_box(h, chan_hdr, &b_ch_hdr));
    b_rand = harness_channel_box(h, CH_RANDOM);
    harness_drag_sidebar(h, b_rand.x + 12.0f, b_rand.y + b_rand.height * 0.5f,
                         b_ch_hdr.x + 12.0f, b_ch_hdr.y + b_ch_hdr.height * 0.5f, SIDEBAR_DROP_INTO_GROUP, 0u);
    CHECK(sidebar_section_of(&state->chan->layout, CH_RANDOM) == 0u);

    CHECK(sidebar_set_starred(&state->chan->layout, ch_alpha, true) == ERR_OK);
    Clay_BoundingBox b_alpha = harness_channel_box(h, ch_alpha);
    Clay_BoundingBox b_zebra = harness_channel_box(h, ch_zebra);
    harness_drag_sidebar(h, b_zebra.x + 12.0f, b_zebra.y + b_zebra.height * 0.5f,
                         b_alpha.x + 12.0f, b_alpha.y + 3.0f, SIDEBAR_DROP_BEFORE_ROW, ch_alpha);
    CHECK(sidebar_is_starred(&state->chan->layout, ch_zebra));
    CHECK(harness_channel_box(h, ch_zebra).y < harness_channel_box(h, ch_alpha).y);

    b_rand = harness_channel_box(h, CH_RANDOM);
    Clay_BoundingBox b_gen = harness_channel_box(h, CH_GENERAL);
    CHECK(b_gen.y < b_rand.y);
    CHECK(harness_find_box(h, chan_hdr, &b_ch_hdr));
    harness_drag_sidebar(h, b_rand.x + 12.0f, b_rand.y + b_rand.height * 0.5f,
                         b_ch_hdr.x + 12.0f, b_ch_hdr.y + b_ch_hdr.height * 0.5f,
                         SIDEBAR_DROP_BEFORE_ROW, CH_GENERAL);
    CHECK(harness_channel_box(h, CH_RANDOM).y < harness_channel_box(h, CH_GENERAL).y);

    b_rand = harness_channel_box(h, CH_RANDOM);
    b_gen = harness_channel_box(h, CH_GENERAL);
    harness_drag_sidebar(h, b_rand.x + 12.0f, b_rand.y + b_rand.height * 0.5f,
                         b_gen.x + 12.0f, b_gen.y + b_gen.height + 24.0f, SIDEBAR_DROP_AFTER_ROW, CH_GENERAL);
    CHECK(harness_channel_box(h, CH_GENERAL).y < harness_channel_box(h, CH_RANDOM).y);
}

static void check_sidebar_drag_cancel_and_sort(ClickHarness *h, uint64_t ch_zebra) {
    AppState *state = h->state;
    uint32_t syncs = h->sidebar_sync_count;
    Clay_BoundingBox b_zebra = harness_channel_box(h, ch_zebra);
    Clay_BoundingBox b_gen = harness_channel_box(h, CH_GENERAL);
    Clay_SetPointerState((Clay_Vector2){b_zebra.x + 12.0f, b_zebra.y + 10.0f}, false);
    harness_layout(h);
    (void)app_handle_pointer_press(state, b_zebra.x + 12.0f, b_zebra.y + 10.0f, 1u, false, &h->frame);
    app_handle_pointer_drag(state, b_gen.x + 12.0f, b_gen.y + b_gen.height - 3.0f, &h->frame);
    CHECK(app_sidebar_drag_is_active(state));
    SDL_Event esc = {.type = SDL_EVENT_KEY_DOWN};
    esc.key.key = SDLK_ESCAPE;
    app_handle_sdl_event(state, &esc);
    CHECK(!app_sidebar_drag_is_armed(state) && !app_sidebar_drag_is_active(state));
    app_handle_pointer_release(state, b_gen.x + 12.0f, b_gen.y + b_gen.height - 3.0f, &h->frame);
    CHECK(h->sidebar_sync_count == syncs);

    harness_drag_sidebar(h, b_zebra.x + 12.0f, b_zebra.y + 10.0f,
                         WIN_W * 0.6f, b_gen.y + 3.0f, SIDEBAR_DROP_NONE, 0u);
    CHECK(h->sidebar_sync_count == syncs);

    dir_find_channel(&state->dir, CH_GENERAL)->unread_count = 2u;
    harness_click_id(h, CLAY_ID(SIDEBAR_UNREADS_ID), UI_HIT_UNREADS_VIEW, 0u);
    uint32_t gen_idx = (uint32_t)dir_channel_index(&state->dir, CH_GENERAL);
    harness_click_id(h, CLAY_IDI(UNREADS_VIEW_ITEM_ID, gen_idx), UI_HIT_CHANNEL, gen_idx);
    CHECK(!app_sidebar_drag_is_armed(state));

    CHECK(state->chan->layout.sort == SIDEBAR_SORT_CUSTOM);
    app_channels_on_action(state, CH_ACT_SECTIONS_OPEN, 0u);
    harness_layout(h);
    Clay_ElementId sort_btn = CLAY_IDI(CHANNEL_ACTION_ID, channel_action_index(CH_ACT_SORT_TOGGLE, 0u));
    harness_click_id(h, sort_btn, UI_HIT_CHANNEL_ACTION, sort_btn.offset);
    CHECK(state->chan->layout.sort == SIDEBAR_SORT_ALPHA);
    harness_click_id(h, sort_btn, UI_HIT_CHANNEL_ACTION, sort_btn.offset);
    CHECK(state->chan->layout.sort == SIDEBAR_SORT_RECENT);
    harness_click_id(h, sort_btn, UI_HIT_CHANNEL_ACTION, sort_btn.offset);
    CHECK(state->chan->layout.sort == SIDEBAR_SORT_CUSTOM);
    harness_click_id(h, CLAY_ID(MODAL_CLOSE_ID), UI_HIT_MODAL_CLOSE, 0u);
}

static void check_sidebar_drag_and_drop(ClickHarness *h) {
    AppState *state = h->state;
    DirChannel *ch = NULL;
    const uint64_t CH_ALPHA = 13u;
    const uint64_t CH_ZEBRA = 14u;
    CHECK(dir_upsert_channel(&state->dir, CH_ALPHA, str_from_cstr("alpha"), &ch) == ERR_OK);
    CHECK(dir_upsert_channel(&state->dir, CH_ZEBRA, str_from_cstr("zebra"), &ch) == ERR_OK);
    CHECK(e2ee_identity_generate(&state->e2ee.identity) == ERR_OK);
    state->e2ee.has_identity = true;

    check_sidebar_drag_reorder(h, CH_ALPHA, CH_ZEBRA);
    check_sidebar_drag_sections(h, CH_ALPHA, CH_ZEBRA);
    check_sidebar_drag_cancel_and_sort(h, CH_ZEBRA);

    sidebar_init(&state->chan->layout);
    dir_remove_channel(&state->dir, CH_ALPHA);
    dir_remove_channel(&state->dir, CH_ZEBRA);
    app_switch_channel(state, CH_GENERAL);
}

static void check_sidebar_and_header_clicks(ClickHarness *h) {
    AppState *state = h->state;
    uint32_t random_idx = (uint32_t)dir_channel_index(&state->dir, CH_RANDOM);
    uint32_t general_idx = (uint32_t)dir_channel_index(&state->dir, CH_GENERAL);
    harness_click_id(h, CLAY_IDI(SIDEBAR_ROW_ID, random_idx), UI_HIT_CHANNEL, random_idx);
    CHECK(state->active_channel_id == CH_RANDOM);
    harness_click_id(h, CLAY_ID(SIDEBAR_UNREADS_ID), UI_HIT_UNREADS_VIEW, 0u);
    CHECK(state->prod.is_unreads_open);
    harness_click_id(h, CLAY_ID(SIDEBAR_THREADS_ID), UI_HIT_THREADS_VIEW, 0u);
    CHECK(state->threads_view.is_active && !state->prod.is_unreads_open);
    harness_click_id(h, CLAY_ID(SIDEBAR_LATER_ID), UI_HIT_LATER_VIEW, 0u);
    CHECK(state->prod.b->is_later_view_open);
    harness_click_id(h, CLAY_ID(SIDEBAR_SCHEDULED_ID), UI_HIT_SCHEDULED_VIEW, 0u);
    CHECK(state->prod.b->is_scheduled_view_open);
    harness_click_id(h, CLAY_IDI(SIDEBAR_ROW_ID, general_idx), UI_HIT_CHANNEL, general_idx);
    CHECK(state->active_channel_id == CH_GENERAL && !app_alt_view_is_open(state));

    harness_click_id(h, CLAY_ID(CHANNEL_HEADER_PINS_ID), UI_HIT_PINS_OPEN, 0u);
    CHECK(state->prod.is_pins_open);
    harness_click_id(h, CLAY_ID(PINS_PANEL_CLOSE_ID), UI_HIT_PINS_CLOSE, 0u);
    CHECK(!state->prod.is_pins_open);
    harness_click_id(h, CLAY_ID(CHANNEL_HEADER_SEARCH_ID), UI_HIT_SEARCH_OPEN, 0u);
    CHECK(state->modal == MODAL_SEARCH);
    harness_click_id(h, CLAY_ID(MODAL_CANCEL_ID), UI_HIT_MODAL_CANCEL, 0u);
    CHECK(state->modal == MODAL_NONE);
}

static void hover_row_and_click(ClickHarness *h, uint32_t row, Clay_ElementId wanted,
                                UiHitKind expected_kind, uint32_t expected_index) {
    Clay_BoundingBox row_box = {0};
    Clay_BoundingBox btn_box = {0};
    CHECK(harness_find_box(h, CLAY_IDI(CHAT_FEED_ROW_ID, row), &row_box));
    Clay_SetPointerState((Clay_Vector2){row_box.x + 10.0f, row_box.y + 10.0f}, false);
    harness_layout(h);
    CHECK(harness_lookup_element(wanted, &btn_box));
    UiHit elem_hit = ui_hit_for_element(wanted);
    CHECK(elem_hit.kind == expected_kind && elem_hit.index == expected_index);
    UiHit hit = app_handle_pointer_press(h->state, btn_box.x + btn_box.width * 0.5f,
                                         btn_box.y + btn_box.height * 0.5f, 1u, false, &h->frame);
    CHECK(hit.kind == expected_kind && hit.index == expected_index);
    Clay_SetPointerState((Clay_Vector2){-1.0f, -1.0f}, false);
    arena_reset(&h->frame);
}

static void check_feed_toolbar_clicks(ClickHarness *h) {
    AppState *state = h->state;
    seed_card_messages(state);
    harness_layout(h);

    hover_row_and_click(h, 0u, CLAY_IDI(CHAT_FEED_REPLY_ID, 0u), UI_HIT_MSG_REPLY, 0u);
    CHECK(state->thread.is_open && state->thread.root_id == MSG_PLAIN);
    harness_click_id(h, CLAY_ID(THREAD_PANEL_BROADCAST_ID), UI_HIT_THREAD_BROADCAST_TOGGLE, 0u);
    CHECK(state->thread.broadcast_to_channel);
    harness_click_id(h, CLAY_ID(THREAD_PANEL_CLOSE_ID), UI_HIT_THREAD_CLOSE, 0u);
    CHECK(!state->thread.is_open);

    hover_row_and_click(h, 0u, CLAY_IDI(CHAT_FEED_MORE_ID, 0u), UI_HIT_MSG_MORE, 0u);
    CHECK(state->prod.b->msg_menu_message_id == MSG_PLAIN);
    uint32_t cmds = h->cmd_count;
    harness_click_id(h, CLAY_IDI(CHAT_FEED_PIN_ID, 0u), UI_HIT_MSG_PIN, 0u);
    CHECK(h->cmd_count == cmds + 1u && h->last_cmd_type == NET_CMD_PIN_SET && h->last_message_id == MSG_PLAIN);
    CHECK(state->prod.b->msg_menu_message_id == 0u);
}

static void check_composer_and_popup_clicks(ClickHarness *h) {
    AppState *state = h->state;
    harness_click_id(h, CLAY_ID(INPUT_BAR_FORMAT_TOGGLE_ID), UI_HIT_FORMAT_TOGGLE, 0u);
    CHECK(state->show_format_toolbar);
    harness_click_id(h, CLAY_IDI(INPUT_BAR_FORMAT_BTN_ID, (uint32_t)INPUT_FMT_BOLD),
                     UI_HIT_FORMAT_APPLY, (uint32_t)INPUT_FMT_BOLD);
    CHECK(str_equals(input_edit_text(&state->input), str_from_cstr("****")));
    reset_composer(state, "");

    harness_click_id(h, CLAY_ID(INPUT_BAR_MENTION_ID), UI_HIT_MENTION_INSERT, 0u);
    Clay_ElementId mention0 = CLAY_IDI(ACCOUNT_ACTION_ID, account_action_index(ACCT_ACT_MENTION_PICK, 0));
    harness_click_id(h, mention0, UI_HIT_ACCOUNT_ACTION, mention0.offset);
    CHECK(input_edit_text(&state->input).len > 1u);

    reset_composer(state, ":smi");
    harness_click_id(h, CLAY_IDI(INPUT_BAR_SUGGESTION_ID, 0u), UI_HIT_AUTOCOMPLETE, 0u);
    CHECK(!str_equals(input_edit_text(&state->input), str_from_cstr(":smi")));

    reset_composer(state, "");
    harness_click_id(h, CLAY_ID(INPUT_BAR_EMOJI_ID), UI_HIT_EMOJI_BUTTON, 0u);
    CHECK(state->is_picker_open);
    Clay_BoundingBox picker = {0};
    CHECK(harness_find_box(h, CLAY_ID(EMOJI_PICKER_ID), &picker));
    UiHit panel_hit = harness_press_point(h, picker.x + 2.0f, picker.y + 2.0f);
    CHECK(panel_hit.kind == UI_HIT_PICKER_PANEL && state->is_picker_open);
    harness_click_id(h, CLAY_IDI(EMOJI_PICKER_TAB_ID, 1u), UI_HIT_PICKER_TAB, 1u);
    CHECK(state->picker_category == 1u);
    harness_click_id(h, CLAY_ID(INPUT_BAR_SEND_LATER_ID), UI_HIT_SEND_LATER_MENU, 0u);
    CHECK(!state->is_picker_open && state->prod.b->is_send_later_menu_open);
    harness_click_id(h, CLAY_IDI(INPUT_BAR_SEND_LATER_PRESET_ID, 3u), UI_HIT_SEND_LATER_PRESET, 3u);
    CHECK(!state->prod.b->is_send_later_menu_open && state->modal == MODAL_SCHEDULE_CUSTOM);
    harness_click_id(h, CLAY_ID(MODAL_CANCEL_ID), UI_HIT_MODAL_CANCEL, 0u);

    reset_composer(state, "/deploy staging");
    uint32_t cmds = h->cmd_count;
    harness_click_id(h, CLAY_ID(INPUT_BAR_SEND_ID), UI_HIT_INPUT_SEND, 0u);
    CHECK(h->cmd_count == cmds + 1u && h->last_cmd_type == NET_CMD_COMMAND_INVOKE);
    CHECK(strcmp(h->last_command_name, "deploy") == 0 && strcmp(h->last_command_args, "staging") == 0);
}

static void check_modal_and_viewer_z_order_clicks(ClickHarness *h) {
    AppState *state = h->state;
    uint32_t random_idx = (uint32_t)dir_channel_index(&state->dir, CH_RANDOM);
    Clay_BoundingBox row_box = {0};
    Clay_BoundingBox panel_box = {0};
    CHECK(harness_find_box(h, CLAY_IDI(SIDEBAR_ROW_ID, random_idx), &row_box));

    state->settings_tab = SETTINGS_TAB_APPEARANCE;
    app_modal_open(state, MODAL_PROFILE);
    UiHit hit = harness_press_point(h, row_box.x + 12.0f, row_box.y + 12.0f);
    CHECK(hit.kind == UI_HIT_MODAL_BACKDROP && state->modal == MODAL_NONE && state->active_channel_id == CH_GENERAL);

    app_modal_open(state, MODAL_PROFILE);
    CHECK(harness_find_box(h, CLAY_ID(MODAL_PANEL_ID), &panel_box));
    hit = harness_press_point(h, panel_box.x + 6.0f, panel_box.y + 6.0f);
    CHECK(hit.kind == UI_HIT_MODAL_PANEL && state->modal == MODAL_PROFILE);

    harness_click_id(h, CLAY_IDI(SETTINGS_TAB_ID, (uint32_t)SETTINGS_TAB_DISPLAY),
                     UI_HIT_SETTINGS_TAB, (uint32_t)SETTINGS_TAB_DISPLAY);
    uint32_t zoom_before = state->prefs.zoom_pct;
    harness_click_id(h, CLAY_ID(SETTINGS_ZOOM_IN_ID), UI_HIT_ZOOM_IN, 0u);
    CHECK(state->prefs.zoom_pct > zoom_before);
    harness_click_id(h, CLAY_ID(SETTINGS_ZOOM_RESET_ID), UI_HIT_ZOOM_RESET, 0u);
    CHECK(state->prefs.zoom_pct == UI_ZOOM_DEFAULT_PCT);
    bool rm_before = state->prefs.reduced_motion;
    harness_click_id(h, CLAY_ID(SETTINGS_REDUCED_MOTION_ID), UI_HIT_REDUCED_MOTION_TOGGLE, 0u);
    CHECK(state->prefs.reduced_motion != rm_before);

    state->viewer.is_open = true;
    state->viewer.attachment.width = 200u;
    state->viewer.attachment.height = 150u;
    Clay_BoundingBox chrome = {0};
    CHECK(harness_find_box(h, CLAY_ID(VIEWER_CHROME_ID), &chrome));
    hit = harness_press_point(h, chrome.x + 8.0f, chrome.y + 8.0f);
    CHECK(hit.kind == UI_HIT_VIEWER_PANEL && state->viewer.is_open);
    hit = harness_press_point(h, WIN_W * 0.5f, WIN_H * 0.5f);
    CHECK(hit.kind == UI_HIT_VIEWER_PICTURE && state->viewer.is_open);
    hit = harness_press_point(h, row_box.x + 12.0f, row_box.y + 12.0f);
    CHECK(hit.kind == UI_HIT_VIEWER_BACKDROP && !state->viewer.is_open && state->modal == MODAL_PROFILE);

    state->viewer.is_open = true;
    harness_click_id(h, CLAY_ID(VIEWER_CLOSE_ID), UI_HIT_VIEWER_CLOSE, 0u);
    CHECK(!state->viewer.is_open && state->modal == MODAL_PROFILE);
    harness_click_id(h, CLAY_ID(MODAL_CANCEL_ID), UI_HIT_MODAL_CANCEL, 0u);
    CHECK(state->modal == MODAL_NONE);
}

static void echo_canvas_ops(ClickHarness *h) {
    while (h->canvas_nonce != 0) {
        NetEvent evt = {.type = NET_EVT_DOC_OP};
        evt.data.doc_op.channel_id = h->state->chan->docs.channel_id;
        evt.data.doc_op.author_id = USER_SELF;
        evt.data.doc_op.client_nonce = h->canvas_nonce;
        h->canvas_nonce = 0;
        app_doc_outbox_on_echo(h->state, &evt);
    }
}

static bool canvas_reads(ClickHarness *h, const char *expect) {
    static char peer[INPUT_EDIT_MAX_BYTES + 1];
    size_t len = 0;
    echo_canvas_ops(h);
    return str_equals(input_edit_text(&h->state->modal_inputs[0]), str_from_cstr(expect)) &&
           canvas_text(&h->canvas_peer, peer, sizeof(peer), &len) == ERR_OK &&
           str_equals(str_make(peer, len), str_from_cstr(expect));
}

static void check_canvas_checklist_refusals(ClickHarness *h, Clay_ElementId first, const char *text) {
    AppState *state = h->state;
    uint32_t ops = h->canvas_op_count;
    app_channels_on_action(state, CH_ACT_CANVAS_TOGGLE, 2u);
    CHECK(state->chan->is_result_error && h->canvas_op_count == ops && canvas_reads(h, text));

    DirChannel *channel = dir_find_channel(&state->dir, CH_GENERAL);
    channel->is_archived = true;
    CHECK(!harness_find_box(h, first, NULL));
    app_channels_on_action(state, CH_ACT_CANVAS_TOGGLE, 0u);
    CHECK(h->canvas_op_count == ops && canvas_reads(h, text));
    channel->is_archived = false;
}

static void check_canvas_checklist_clicks(ClickHarness *h) {
    AppState *state = h->state;
    Clay_ElementId first = CLAY_IDI(CHANNEL_ACTION_ID, channel_action_index(CH_ACT_CANVAS_TOGGLE, 0));
    Clay_ElementId second = CLAY_IDI(CHANNEL_ACTION_ID, channel_action_index(CH_ACT_CANVAS_TOGGLE, 1u));
    uint32_t index = 0;
    CHECK(canvas_init(&h->canvas_peer) == ERR_OK);
    app_switch_channel(state, CH_GENERAL);
    CHECK(app_docs_create(state, PROTO_DOC_CANVAS, str_from_cstr("Plan"), &index) == ERR_OK);
    app_channels_on_action(state, CH_ACT_DOC_OPEN, index);
    CHECK(state->modal == MODAL_CHANNELS && canvas_reads(h, "# Plan\n"));
    CHECK(!harness_find_box(h, first, NULL));

    (void)input_edit_select_range(&state->modal_inputs[0], state->modal_inputs[0].len,
                                  state->modal_inputs[0].len);
    CHECK(input_edit_insert(&state->modal_inputs[0],
                            str_from_cstr("- [ ] Ship\n```\n- [ ] code\n```\n- [x] Test\n")));
    harness_click_id(h, first, UI_HIT_CHANNEL_ACTION, first.offset);
    CHECK(canvas_reads(h, "# Plan\n- [x] Ship\n```\n- [ ] code\n```\n- [x] Test\n"));
    harness_click_id(h, second, UI_HIT_CHANNEL_ACTION, second.offset);
    CHECK(canvas_reads(h, "# Plan\n- [x] Ship\n```\n- [ ] code\n```\n- [ ] Test\n"));
    harness_click_id(h, first, UI_HIT_CHANNEL_ACTION, first.offset);
    const char *text = "# Plan\n- [ ] Ship\n```\n- [ ] code\n```\n- [ ] Test\n";
    CHECK(canvas_reads(h, text) && state->chan->result[0] == '\0');

    check_canvas_checklist_refusals(h, first, text);
    app_modal_close(state);
    canvas_free(&h->canvas_peer);
}

static bool wait_avatar_stage(AppState *state, AvatarEditStage wanted) {
    for (int i = 0; i < 1000 && state->avatar_edit.stage != wanted; i++) {
        app_media_drain(state);
        SDL_Delay(5);
    }
    return state->avatar_edit.stage == wanted;
}

static bool open_avatar_photo(ClickHarness *h) {
    AppState *state = h->state;
    if (state->modal != MODAL_PROFILE) {
        state->settings_tab = SETTINGS_TAB_PROFILE;
        app_modal_open(state, MODAL_PROFILE);
    }
    state->avatar_edit.stage = AVATAR_EDIT_CHOOSING;
    app_profile_on_avatar_file(state, true, CLACK_FIXTURE_DIR "/media/emote_source_photo.jpg");
    return wait_avatar_stage(state, AVATAR_EDIT_CROPPING);
}

static void check_avatar_crop_pan(ClickHarness *h) {
    AppAvatarEdit *edit = &h->state->avatar_edit;
    Clay_BoundingBox box = {0};
    CHECK(harness_find_box(h, CLAY_ID(MODAL_AVATAR_CROP_ID), &box));
    float cx = box.x + box.width * 0.5f;
    float cy = box.y + box.height * 0.5f;
    AvatarCropRect before = avatar_crop_rect(edit->crop, edit->preview_w, edit->preview_h);
    CHECK(harness_press_point(h, cx, cy).kind == UI_HIT_AVATAR_CROP);
    CHECK(app_avatar_drag_is_active(h->state));
    app_handle_pointer_drag(h->state, cx + 20.0f, cy, &h->frame);
    AvatarCropRect moved = avatar_crop_rect(edit->crop, edit->preview_w, edit->preview_h);
    CHECK(SDL_fabsf(before.x - moved.x - 20.0f / box.width * before.side) < 0.5f);
    app_handle_pointer_release(h->state, cx + 5000.0f, cy, &h->frame);
    CHECK(!app_avatar_drag_is_active(h->state) && edit->crop.pan_x == -1.0f);
    app_handle_pointer_drag(h->state, cx - 50.0f, cy, &h->frame);
    CHECK(edit->crop.pan_x == -1.0f);
}

static void check_avatar_crop_zoom(ClickHarness *h) {
    AppAvatarEdit *edit = &h->state->avatar_edit;
    Clay_BoundingBox box = {0};
    harness_click_id(h, CLAY_IDI(MODAL_AVATAR_ZOOM_STEP_ID, 1u), UI_HIT_AVATAR_ZOOM_STEP, 1u);
    CHECK(edit->crop.zoom == 1.25f);
    harness_click_id(h, CLAY_IDI(MODAL_AVATAR_ZOOM_STEP_ID, 0u), UI_HIT_AVATAR_ZOOM_STEP, 0u);
    CHECK(edit->crop.zoom == 1.0f);

    CHECK(harness_find_box(h, CLAY_ID(MODAL_AVATAR_CROP_ID), &box));
    CHECK(app_handle_pointer_wheel(h->state, box.x + 50.0f, box.y + 50.0f, 2.0f) && edit->crop.zoom > 1.1f);
    float zoom = edit->crop.zoom;
    CHECK(!app_handle_pointer_wheel(h->state, box.x - 20.0f, box.y + 50.0f, 2.0f) && edit->crop.zoom == zoom);

    harness_click_id(h, CLAY_ID(MODAL_AVATAR_ZOOM_ID), UI_HIT_AVATAR_ZOOM, 0u);
    CHECK(SDL_fabsf(edit->crop.zoom - 2.5f) < 0.05f);
    CHECK(harness_find_box(h, CLAY_ID(MODAL_AVATAR_ZOOM_ID), &box));
    app_handle_pointer_drag(h->state, box.x + box.width + 40.0f, box.y, &h->frame);
    CHECK(edit->crop.zoom == AVATAR_CROP_MAX_ZOOM);
    app_handle_pointer_release(h->state, box.x + box.width + 40.0f, box.y, &h->frame);
}

static void check_avatar_crop_save(ClickHarness *h) {
    AppState *state = h->state;
    ConnStatus conn_before = state->conn_status;
    state->conn_status = CONN_STATUS_ONLINE;
    uint32_t sent = h->cmd_count;
    harness_click_id(h, CLAY_ID(MODAL_SUBMIT_ID), UI_HIT_MODAL_SUBMIT, 0u);
    CHECK(state->avatar_edit.stage == AVATAR_EDIT_SAVING && state->modal == MODAL_PROFILE);
    CHECK(h->cmd_count == sent);
    CHECK(wait_avatar_stage(state, AVATAR_EDIT_KEEP));
    CHECK(state->modal == MODAL_NONE && h->cmd_count > sent && h->last_cmd_type == NET_CMD_UPLOAD);
    state->conn_status = conn_before;
}

static void check_avatar_crop_abandoned(ClickHarness *h) {
    AppState *state = h->state;
    CHECK(open_avatar_photo(h));
    uint32_t old_token = state->avatar_edit.token;
    state->conn_status = CONN_STATUS_ONLINE;
    harness_click_id(h, CLAY_ID(MODAL_SUBMIT_ID), UI_HIT_MODAL_SUBMIT, 0u);
    CHECK(state->avatar_edit.stage == AVATAR_EDIT_SAVING);
    uint32_t sent = h->cmd_count;
    harness_click_id(h, CLAY_IDI(SETTINGS_TAB_ID, (uint32_t)SETTINGS_TAB_DISPLAY),
                     UI_HIT_SETTINGS_TAB, (uint32_t)SETTINGS_TAB_DISPLAY);
    CHECK(state->avatar_edit.stage == AVATAR_EDIT_KEEP && state->avatar_edit.token != old_token);
    app_modal_close(state);
    CHECK(open_avatar_photo(h));
    CHECK(h->cmd_count == sent && state->modal == MODAL_PROFILE);
    app_modal_close(state);
    CHECK(state->avatar_edit.source == NULL && state->avatar_edit.preview == NULL);
}

static void check_avatar_crop_editor(ClickHarness *h) {
    AppState *state = h->state;
    ConnStatus conn_before = state->conn_status;
    char dir[TEST_TMP_PATH_BYTES];
    if (state->media_cache != NULL || !test_tmp_make_dir("clicks", dir)) {
        CHECK(false);
        return;
    }
    CHECK(media_cache_open(dir, &state->media_cache) == ERR_OK);
    CHECK(open_avatar_photo(h));
    check_avatar_crop_pan(h);
    check_avatar_crop_zoom(h);
    check_avatar_crop_save(h);
    check_avatar_crop_abandoned(h);
    state->conn_status = conn_before;
    media_worker_stop(&state->media_worker);
    media_cache_close(&state->media_cache);
    test_tmp_remove_dir(dir);
}

static void check_controls_survive_a_long_session(ClickHarness *h) {
    harness_layout(h);
    for (uint32_t i = 0; i < CLAY_TEST_MAX_ELEMENTS * 2u; i += 64u) {
        clay_util_drop_stale_elements();
        Clay_BeginLayout();
        for (uint32_t k = 0; k < 64u; k++) {
            CLAY({.id = CLAY_IDI("LongSession", i + k), .layout = {.sizing = {CLAY_SIZING_FIXED(4), CLAY_SIZING_FIXED(4)}}}) {}
        }
        (void)Clay_EndLayout();
        Clay_ElementData newest = Clay_GetElementData(CLAY_IDI("LongSession", i + 63u));
        CHECK(newest.found && newest.boundingBox.width == 4.0f);
    }
    CHECK(harness_find_box(h, CLAY_ID(CHANNEL_HEADER_CALL_ID), NULL));
}

static uint32_t count_strokes(const AppState *state, uint64_t sender_id) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < ANNOTATE_MAX_STROKES; i++) {
        const AnnotateCanvas *canvas = &state->call.annotations;
        count += (canvas->is_used[i] && canvas->strokes[i].sender_id == sender_id) ? 1u : 0u;
    }
    return count;
}

static void check_viewer_draws(ClickHarness *h) {
    AppState *state = h->state;
    AppCall *c = &state->call;
    Clay_BoundingBox box = {0};
    CHECK(harness_find_box(h, CLAY_ID(CALL_BAR_SHARED_SCREEN_ID), &box));
    CHECK(SDL_fabsf(box.width / box.height - 16.0f / 9.0f) < 0.02f && box.width > 240.0f);
    float cx = box.x + box.width * 0.5f;
    float cy = box.y + box.height * 0.5f;
    CHECK(harness_press_point(h, cx, cy).kind == UI_HIT_CALL_SHARED_SCREEN);
    CHECK(!app_call_draw_is_active(state));

    harness_click_id(h, CLAY_ID(CALL_BAR_DRAW_ID), UI_HIT_CALL_DRAW, 0u);
    CHECK(c->is_draw_tool_on);
    CHECK(harness_press_point(h, cx, cy).kind == UI_HIT_CALL_SHARED_SCREEN);
    CHECK(app_call_draw_is_active(state));
    app_handle_pointer_drag(state, box.x + box.width * 0.75f, cy, &h->frame);
    app_handle_pointer_release(state, box.x + box.width + 900.0f, cy, &h->frame);
    CHECK(!app_call_draw_is_active(state) && count_strokes(state, USER_SELF) == 1u);
    const AnnotateStroke *stroke = &c->annotations.strokes[0];
    CHECK(stroke->point_count == 3u && stroke->points[2].x == 65535u);
    CHECK(SDL_abs((int)stroke->points[0].x - 32768) < 200 && SDL_abs((int)stroke->points[1].x - 49151) < 200);

    (void)harness_press_point(h, box.x, box.y);
    for (uint32_t i = 1; i <= 100u; i++) {
        app_handle_pointer_drag(state, box.x + box.width * (float)i / 100.0f, cy, &h->frame);
    }
    app_handle_pointer_release(state, box.x + box.width, cy, &h->frame);
    CHECK(count_strokes(state, USER_SELF) == 5u);

    harness_click_id(h, CLAY_ID(CALL_BAR_CLEAR_DRAWINGS_ID), UI_HIT_CALL_CLEAR_DRAWINGS, 0u);
    CHECK(!app_call_has_drawings(state));
    CHECK(!harness_find_box(h, CLAY_ID(CALL_BAR_CLEAR_DRAWINGS_ID), NULL));

    (void)harness_press_point(h, cx, cy);
    app_handle_pointer_drag(state, cx + 60.0f, cy, &h->frame);
    CHECK(count_strokes(state, USER_SELF) == 1u);
    c->snap.has_remote_screen = false;
    app_call_drawings_tick(state);
    CHECK(!app_call_draw_is_active(state) && !app_call_has_drawings(state));
    CHECK(!harness_find_box(h, CLAY_ID(CALL_BAR_DRAW_ID), NULL));
}

static void check_sharer_sees_drawings(ClickHarness *h) {
    AppState *state = h->state;
    AppCall *c = &state->call;
    AnnotateStroke stroke = {.sender_id = USER_SELF, .stroke_id = 1u, .kind = ANNOTATE_FREEHAND,
                             .color_rgba = 0xFF3B30FFu, .width_px = 4u, .point_count = 2u};
    stroke.points[1] = (AnnotatePoint){65535u, 65535u};
    app_call_receive_drawing(state, &stroke);
    CHECK(!app_call_has_drawings(state));

    c->snap.screen_enabled = true;
    app_call_receive_drawing(state, &stroke);
    CHECK(count_strokes(state, USER_ALICE) == 1u && count_strokes(state, USER_SELF) == 0u);
    CHECK(harness_find_box(h, CLAY_ID(CALL_BAR_OWN_SCREEN_ID), NULL));

    Clay_RenderCommandArray commands = ui_build_layout(state, h->text, &h->frame);
    uint32_t inks = 0;
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *cmd = Clay_RenderCommandArray_Get(&commands, i);
        const UiCustom *custom = (cmd->commandType == CLAY_RENDER_COMMAND_TYPE_CUSTOM)
                                     ? cmd->renderData.custom.customData : NULL;
        if (custom != NULL && custom->kind == UI_CUSTOM_SHARED_SCREEN) {
            inks += custom->data.shared_screen.stroke_count;
            CHECK(SDL_fabsf(cmd->boundingBox.width / cmd->boundingBox.height - 16.0f / 9.0f) < 0.02f);
        }
    }
    CHECK(inks == 1u);
    if (h->text != NULL) {
        (void)ui_render(state->renderer, h->text, commands, true);
    }
    arena_reset(&h->frame);
    c->snap.screen_enabled = false;
    app_call_drawings_tick(state);
    CHECK(!app_call_has_drawings(state));
}

static void check_shared_screen_drawing(ClickHarness *h) {
    AppState *state = h->state;
    AppCall *c = &state->call;
    c->state = CALL_STATE_ACTIVE;
    c->peer_user_id = USER_ALICE;
    c->snap.has_remote_video = true;
    c->snap.has_remote_screen = true;
    c->remote_tex = SDL_CreateTexture(state->renderer, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, 640, 360);
    c->remote_tex_w = 640u;
    c->remote_tex_h = 360u;
    c->local_tex = SDL_CreateTexture(state->renderer, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, 640, 360);
    c->local_tex_w = 640u;
    c->local_tex_h = 360u;
    CHECK(c->remote_tex != NULL && c->local_tex != NULL);
    check_viewer_draws(h);
    check_sharer_sees_drawings(h);
    app_call_hangup(state, PROTO_CALL_END_NORMAL);
    CHECK(c->state == CALL_STATE_IDLE && !c->is_draw_tool_on && c->remote_tex == NULL);
}

static void check_huddle_captions(ClickHarness *h) {
    AppHuddle *huddle = &h->state->huddle;
    Clay_ElementId model = CLAY_ID(HUDDLE_BAR_CAPTIONS_MODEL_ID);
    huddle->captions.enabled = true;
    huddle->caption_status = APP_CAPTIONS_LISTENING;
    CHECK(!harness_find_box(h, model, NULL));
    huddle->caption_status = APP_CAPTIONS_NO_MODEL;
    CHECK(harness_find_box(h, model, NULL));
    for (uint32_t i = 0; i < CAPTIONS_MAX_LINES + 1u; i++) {
        CHECK(captions_push(&huddle->captions, str_from_cstr("alice"), str_from_cstr("Ship it."), 0) == ERR_OK);
    }
    huddle->caption_status = APP_CAPTIONS_LISTENING;
    CHECK(!harness_find_box(h, model, NULL));
    captions_clear(&huddle->captions);
    huddle->captions.enabled = false;
}

static void check_huddle_panel(ClickHarness *h) {
    AppState *state = h->state;
    AppHuddle *huddle = &state->huddle;
    AppHuddleRoom *room = &huddle->rooms[0];
    huddle->is_joined = true;
    huddle->is_media_running = true;
    huddle->huddle_id = 5u;
    huddle->channel_id = state->active_channel_id;
    *room = (AppHuddleRoom){.is_active = true, .huddle_id = 5u, .channel_id = state->active_channel_id, .count = 2u};
    room->members[0].user_id = USER_SELF;
    room->members[1].user_id = USER_ALICE;
    Clay_ElementId screen = CLAY_IDI(HUDDLE_BAR_SHARED_SCREEN_ID, 1);
    CHECK(!harness_find_box(h, screen, NULL));

    AppHuddleVideo *video = &huddle->videos[0];
    *video = (AppHuddleVideo){.user_id = USER_ALICE, .width = 640u, .height = 360u, .has_video = true, .is_screen = true};
    video->texture = SDL_CreateTexture(state->renderer, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, 640, 360);
    Clay_BoundingBox box = {0};
    CHECK(video->texture != NULL && harness_find_box(h, screen, &box) && box.width > 240.0f);
    CHECK(SDL_fabsf(box.width / box.height - 16.0f / 9.0f) < 0.02f);
    CHECK(!harness_find_box(h, CLAY_ID(CALL_BAR_ACCEPT_ID), NULL));

    state->call.state = CALL_STATE_INCOMING;
    state->call.call_id = 9u;
    harness_click_id(h, CLAY_ID(CALL_BAR_DECLINE_ID), UI_HIT_CALL_DECLINE, 0u);
    CHECK(state->call.state == CALL_STATE_IDLE && huddle->is_joined);

    harness_click_id(h, CLAY_ID(HUDDLE_BAR_MUTE_ID), UI_HIT_HUDDLE_MUTE, 0u);
    CHECK((huddle->self_flags & PROTO_HUDDLE_MUTED) != 0);
    check_huddle_captions(h);
    harness_click_id(h, CLAY_ID(HUDDLE_BAR_LEAVE_ID), UI_HIT_HUDDLE_LEAVE, 0u);
    CHECK(!huddle->is_joined && video->texture == NULL);
    memset(room, 0, sizeof(*room));
}

static bool hit_kind_is_non_action_surface(UiHitKind kind) {
    return kind == UI_HIT_NONE || kind == UI_HIT_MODAL_BACKDROP || kind == UI_HIT_MODAL_PANEL ||
           kind == UI_HIT_PICKER_PANEL || kind == UI_HIT_VIEWER_BACKDROP || kind == UI_HIT_VIEWER_PANEL;
}

static void check_hit_classification_table(void) {
    bool seen[UI_HIT_USER_MENU_TOGGLE + 1] = {0};
    for (size_t i = 0; i < sizeof(ACTION_HIT_CASES) / sizeof(ACTION_HIT_CASES[0]); i++) {
        const HitCase *c = &ACTION_HIT_CASES[i];
        Clay_ElementId id = Clay_GetElementIdWithIndex(clay_str(str_from_cstr(c->label)), c->offset);
        UiHit hit = ui_hit_for_element(id);
        CHECK(hit.kind == c->expected && hit.index == c->expected_index);
        seen[(size_t)c->expected] = true;
    }
    for (size_t k = 0; k <= (size_t)UI_HIT_USER_MENU_TOGGLE; k++) {
        CHECK(seen[k] || hit_kind_is_non_action_surface((UiHitKind)k));
    }
}

static bool hit_kind_touches_os_or_hardware(UiHitKind kind) {
    switch (kind) {
    case UI_HIT_ATTACH:
    case UI_HIT_THREAD_ATTACH:
    case UI_HIT_AVATAR_PICK:
    case UI_HIT_THEME_IMPORT:
    case UI_HIT_CAPTIONS_MODEL:
    case UI_HIT_MEDIA_SAVE:
    case UI_HIT_SNIPPET_SAVE:
    case UI_HIT_THREAD_MEDIA_SAVE:
    case UI_HIT_VIEWER_SAVE:
    case UI_HIT_SIGN_OUT:
    case UI_HIT_CALL_VOICE:
    case UI_HIT_CALL_VIDEO:
    case UI_HIT_CALL_ACCEPT:
    case UI_HIT_CALL_ACCEPT_VIDEO:
    case UI_HIT_CALL_DEVICES:
    case UI_HIT_INPUT_VIDEO:
    case UI_HIT_INPUT_MIC:
    case UI_HIT_HUDDLE_TOGGLE:
        return true;
    default:
        return false;
    }
}

static void check_all_hit_kinds_have_handlers(SDL_Renderer *renderer) {
    AppState *fresh = calloc(1, sizeof(*fresh));
    AppConfig config = {0};
    CHECK(fresh != NULL && app_init(fresh, &config, renderer, NULL, NULL) == ERR_OK);
    fresh->modal = MODAL_NONE;
    for (int k = (int)UI_HIT_NONE; k <= (int)UI_HIT_USER_MENU_TOGGLE; k++) {
        UiHitKind kind = (UiHitKind)k;
        if (hit_kind_touches_os_or_hardware(kind)) {
            continue;
        }
        UiHit hit = {.kind = kind, .index = 0xFFFFu};
        CHECK(app_click_dispatch(fresh, &hit));
        fresh->modal = MODAL_NONE;
        fresh->viewer.is_open = false;
        fresh->thread.is_open = false;
    }
    app_shutdown(fresh);
    free(fresh);
}

static void run_checks(SDL_Renderer *renderer) {
    Clay_SetMaxElementCount(CLAY_TEST_MAX_ELEMENTS);
    Clay_SetMaxMeasureTextCacheWordCount(CLAY_TEST_MAX_MEASURE_WORDS);
    size_t clay_bytes = Clay_MinMemorySize();
    void *memory = malloc(clay_bytes);
    AppState *state = calloc(1, sizeof(*state));
    AppConfig config = {0};
    CHECK(memory != NULL && state != NULL);

    ClickHarness h = {.state = state};
    g_active_harness = &h;
    CHECK(arena_init(&h.frame, 512u * 1024u) == ERR_OK);
    Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(clay_bytes, memory),
                    (Clay_Dimensions){WIN_W, WIN_H},
                    (Clay_ErrorHandler){.errorHandlerFunction = on_clay_error});
    if (TTF_Init() && ui_text_create(renderer, NULL, 1.0f, &h.text) == ERR_OK) {
        Clay_SetMeasureTextFunction(ui_text_measure, h.text);
    } else {
        Clay_SetMeasureTextFunction(measure_fixed, NULL);
    }
    CHECK(app_init(state, &config, renderer, NULL, NULL) == ERR_OK);
    i18n_set_active(NULL);
    state->on_send_command = on_send_command;
    state->on_send_command_userdata = &h;
    state->on_open_url = on_open_url;
    state->on_open_url_userdata = &h;
    seed_workspace(state);

    check_hit_classification_table();
    check_command_popup_clicks(&h);
    check_card_button_clicks(&h);
    check_scrolled_off_card_does_not_steal_input_clicks(&h);
    check_activity_bar_clicks(&h);
    check_sidebar_and_header_clicks(&h);
    check_sidebar_drag_and_drop(&h);
    check_feed_toolbar_clicks(&h);
    check_composer_and_popup_clicks(&h);
    check_modal_and_viewer_z_order_clicks(&h);
    check_canvas_checklist_clicks(&h);
    check_avatar_crop_editor(&h);
    check_shared_screen_drawing(&h);
    check_huddle_panel(&h);
    check_controls_survive_a_long_session(&h);
    check_all_hit_kinds_have_handlers(renderer);

    app_shutdown(state);
    ui_text_destroy(&h.text);
    arena_destroy(&h.frame);
    g_active_harness = NULL;
    Clay_SetCurrentContext(NULL);
    free(state);
    free(memory);
    TTF_Quit();
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    SDL_Surface *surface = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *renderer = SDL_CreateSoftwareRenderer(surface);
    CHECK(renderer != NULL);
    if (renderer != NULL) {
        run_checks(renderer);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    return test_finish("clicks");
}
