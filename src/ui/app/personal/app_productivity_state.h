#ifndef CLACK_UI_APP_PRODUCTIVITY_STATE_H
#define CLACK_UI_APP_PRODUCTIVITY_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/str.h"
#include "net/protocol.h"
#include "net/translate.h"
#include "net/transport.h"
#include "ui/model/personal/bookmarks.h"
#include "ui/model/tables/directory.h"
#include "ui/model/navigation/permalink.h"
#include "ui/model/personal/pins.h"
#include "ui/model/personal/receipts.h"
#include "ui/model/personal/reminders.h"
#include "ui/model/text/snippet.h"
#include "ui/model/personal/typing.h"

typedef struct AppState AppState;

#define APP_CURSOR_SEND_INTERVAL_MS 1000
#define APP_PIN_PREVIEW_BYTES 160u
#define APP_MAX_SCHEDULED 64u
#define APP_SNIPPET_CACHE_CAP 16u
#define APP_TRANSLATE_CACHE_CAP 32u

typedef struct {
  uint64_t message_id;
  uint64_t author_id;
  int64_t sent_at_ms;
  char author[PROTO_MAX_NAME_BYTES + 1];
  char preview[APP_PIN_PREVIEW_BYTES];
} AppPinRow;

typedef struct {
  uint64_t scheduled_id;
  uint64_t channel_id;
  int64_t deliver_at_ms;
  bool is_delivered;
  char preview[4096 + 1];
  size_t preview_len;
} AppScheduledEntry;

typedef struct {
  bool is_used;
  uint8_t sha256[ATTACH_SHA256_BYTES];
  bool is_loading;
  bool is_loaded;
  bool has_failed;
  bool is_expanded;
  char *text;
  size_t text_len;
} AppSnippetCacheEntry;

typedef struct {
  bool is_used;
  uint64_t message_id;
  bool is_pending;
  bool is_error;
  char lang[TRANSLATE_MAX_LANG_BYTES];
  char *text;
  size_t text_len;
} AppTranslationEntry;

typedef struct AppProdB {
  BookmarkTable bookmarks;
  BookmarkStatus later_tab;
  bool is_later_view_open;

  ReminderTable reminders;
  uint64_t personal_sync_version;
  uint64_t next_local_reminder_id;
  uint64_t active_due_reminder_id;

  AppScheduledEntry scheduled[APP_MAX_SCHEDULED];
  size_t scheduled_count;
  bool is_scheduled_view_open;
  bool is_send_later_menu_open;
  uint64_t pending_sched_channel_id;
  int64_t pending_sched_deliver_ms;
  char pending_sched_body[4096 + 1];
  size_t pending_sched_body_len;

  uint64_t msg_menu_message_id;

  uint64_t remind_channel_id;
  uint64_t remind_message_id;
  char remind_preview[160];

  uint64_t forward_channel_id;
  uint64_t forward_message_id;
  char forward_author[PROTO_MAX_NAME_BYTES + 1];
  char forward_source_chan[PROTO_MAX_NAME_BYTES + 1];
  char forward_body[PROTO_MAX_TEXT_BYTES + 1];
  size_t forward_body_len;
  bool forward_has_att;
  Attachment forward_att;
  uint64_t forward_pending_target_channel_id;

  SyntaxLang snippet_lang;
  char pending_snippet_caption[256];
  uint64_t pending_snippet_channel_id;
  uint32_t pending_snippet_stage_token;
  AppSnippetCacheEntry snippet_cache[APP_SNIPPET_CACHE_CAP];

  TranslateWorker *translate_worker;
  uint64_t translate_pending_msg_id;
  char translate_pending_text[4096];
  AppTranslationEntry translations[APP_TRANSLATE_CACHE_CAP];
} AppProdB;

typedef struct {
  PinTable pins;
  TypingTable typing;
  ReceiptTable receipts;
  bool is_pins_open;
  bool is_pins_loading;
  bool needs_pins_refresh;
  uint32_t pins_request_id;
  uint32_t pin_row_count;
  AppPinRow pin_rows[PINS_MAX_PER_CHANNEL];
  bool is_unreads_filter;
  bool has_divider;
  uint64_t divider_read_id;
  bool is_holding_unread;
  uint32_t cursor_request_id;
  uint64_t cursor_pending_channel_id;
  int64_t cursor_last_sent_ms;
  int64_t cursor_deadline_ms;
  int64_t connected_wall_ms;
  AppProdB *b;
} AppProductivity;

void app_prod_on_net_event(AppState *state, const NetEvent *evt);
void app_prod_on_welcome(AppState *state);
void app_prod_on_disconnected(AppState *state);
void app_prod_on_message(AppState *state, uint64_t channel_id,
                         uint64_t author_id);
void app_prod_on_composer_edit(AppState *state);
void app_prod_on_own_send(AppState *state);
void app_prod_on_channel_switch(AppState *state, const DirChannel *channel);
void app_prod_queue_cursor(AppState *state, uint64_t channel_id);
int64_t app_prod_next_deadline_ms(const AppState *state);
void app_prod_tick(AppState *state, int64_t now_ms);
void app_prod_toggle_pin(AppState *state, uint32_t row);
void app_prod_mark_unread(AppState *state, uint32_t row);
void app_prod_copy_link(AppState *state, uint32_t row);
void app_prod_toggle_pins_panel(AppState *state);
void app_prod_pin_jump(AppState *state, uint32_t pin_row);
void app_prod_pin_unpin(AppState *state, uint32_t pin_row);
void app_prod_toggle_unreads_filter(AppState *state);
void app_prod_jump_to_unread(AppState *state);
void app_prod_cycle_unread(AppState *state, bool is_forward);
bool app_open_permalink(AppState *state, const Permalink *link);
bool app_permalink_is_ours(const AppState *state, const Permalink *link);

void app_prod_save_later(AppState *state, uint32_t row);
void app_prod_bookmark_set_status(AppState *state, uint32_t index,
                                  BookmarkStatus status);
void app_prod_bookmark_remove(AppState *state, uint32_t index);
void app_prod_bookmark_jump(AppState *state, uint32_t index);
void app_prod_open_later_view(AppState *state);
void app_prod_set_later_tab(AppState *state, BookmarkStatus status);

bool app_prod_try_remind_command(AppState *state, StrSlice text);
void app_prod_open_remind_modal(AppState *state, uint32_t row);
void app_prod_remind_preset(AppState *state, uint32_t preset_index);
void app_prod_remind_submit_custom(AppState *state);
void app_prod_reminder_snooze(AppState *state, uint32_t snooze_mins);
void app_prod_reminder_complete(AppState *state, uint32_t index_or_active);
void app_prod_reminder_remove(AppState *state, uint32_t index);
void app_prod_reminder_jump(AppState *state);

void app_prod_toggle_send_later_menu(AppState *state);
void app_prod_schedule_preset(AppState *state, uint32_t preset_index);
void app_prod_open_schedule_custom(AppState *state);
void app_prod_schedule_submit_custom(AppState *state);
void app_prod_open_scheduled_view(AppState *state);
void app_prod_scheduled_cancel(AppState *state, uint32_t index);
void app_prod_scheduled_edit(AppState *state, uint32_t index);
void app_prod_scheduled_send_now(AppState *state, uint32_t index);

void app_prod_quote_message(AppState *state, uint32_t row);
void app_prod_open_forward_modal(AppState *state, uint32_t row);
void app_prod_forward_to_channel(AppState *state, uint32_t channel_index);

void app_prod_open_snippet_modal(AppState *state);
void app_prod_snippet_cycle_lang(AppState *state, int32_t delta);
void app_prod_snippet_submit(AppState *state);
const AppSnippetCacheEntry *app_prod_snippet_lookup(const AppState *state,
                                                    const uint8_t *sha256);
void app_prod_snippet_request_load(AppState *state, const uint8_t *sha256,
                                   uint64_t size);
void app_prod_snippet_toggle_expand(AppState *state, uint32_t row);
void app_prod_snippet_copy(AppState *state, uint32_t row);

void app_prod_translate_message(AppState *state, uint32_t row);
void app_prod_open_translate_config(AppState *state);
void app_prod_translate_notice_confirm(AppState *state);
void app_prod_translate_dismiss(AppState *state, uint32_t row);
const AppTranslationEntry *app_prod_translation_lookup(const AppState *state,
                                                       uint64_t message_id);

void app_prod_toggle_msg_menu(AppState *state, uint32_t row);

#endif
