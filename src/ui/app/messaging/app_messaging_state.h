#ifndef CLACK_UI_APP_MESSAGING_STATE_H
#define CLACK_UI_APP_MESSAGING_STATE_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/str.h"
#include "net/protocol.h"
#include "net/unfurl.h"
#include "ui/app/messaging/app_media_state.h"
#include "ui/model/text/input_edit.h"
#include "ui/model/tables/message_window.h"
#include "ui/model/settings/prefs.h"

typedef struct AppState AppState;

#define APP_PAGE_SIZE 200u
#define APP_PAGE_TRIGGER 40u

typedef struct {
  bool is_set;
  uint64_t message_id;
  float offset;
} FeedAnchor;

typedef struct FeedLayoutInfo {
  size_t first;
  size_t end;
  const float *measured;
  float width;
  bool was_at_bottom;
  FeedAnchor anchor;
} FeedLayoutInfo;

#define APP_SEARCH_MAX_HITS 50u
#define APP_SEARCH_SNIPPET_BYTES 160u

typedef struct {
  uint64_t message_id;
  uint64_t channel_id;
  uint64_t author_id;
  int64_t sent_at_ms;
  char author[PROTO_MAX_NAME_BYTES + 2];
  char snippet[APP_SEARCH_SNIPPET_BYTES];
  bool has_file;
  AttachKind file_kind;
  char file_name[ATTACH_MAX_NAME_BYTES + 1];
} AppSearchHit;

typedef enum {
  APP_SEARCH_TAB_MESSAGES = 0,
  APP_SEARCH_TAB_FILES = 1,
  APP_SEARCH_TAB_CHANNELS = 2,
  APP_SEARCH_TAB_PEOPLE = 3,
} AppSearchTab;

typedef enum {
  APP_SEARCH_SORT_RELEVANCE = 0,
  APP_SEARCH_SORT_RECENT = 1,
} AppSearchSort;

typedef struct {
  uint32_t request_id;
  bool is_pending;
  bool has_failed;
  AppSearchTab tab;
  AppSearchSort sort;
  uint32_t hit_count;
  AppSearchHit hits[APP_SEARCH_MAX_HITS];
  uint32_t selected;
  char last_query[256 + 1];
  size_t last_query_len;
  bool backfill_active;
  uint32_t backfill_channels_done;
  uint32_t backfill_total_channels;
  uint64_t quota_used_bytes;
  uint64_t quota_limit_bytes;
} AppSearch;

#define APP_THREADS_MAX_ITEMS 128u
#define APP_MAX_DRAFTS 128u
#define APP_MAX_OUTBOX 128u
#define APP_UNFURL_CACHE_CAP 64u

typedef struct {
  bool is_open;
  bool has_focus;
  uint64_t channel_id;
  uint64_t root_id;
  uint64_t root_author_id;
  int64_t root_sent_at_ms;
  int64_t root_edited_at_ms;
  bool root_is_deleted;
  uint32_t root_reply_count;
  char root_author[PROTO_MAX_NAME_BYTES + 1];
  char root_body[PROTO_MAX_TEXT_BYTES + 1];
  size_t root_body_len;
  bool root_has_attachment;
  Attachment root_attachment;
  MessageWindow window;
  uint32_t page_request_id;
  bool is_loading;
  InputEdit input;
  bool broadcast_to_channel;
  bool show_format_toolbar;
  AppAttachmentTray attachments;
} AppThread;

typedef struct {
  uint64_t message_id;
  uint64_t channel_id;
  uint64_t author_id;
  int64_t sent_at_ms;
  int64_t last_reply_at_ms;
  uint32_t reply_count;
  char author[PROTO_MAX_NAME_BYTES + 1];
  char preview[160];
} AppThreadSummary;

typedef struct {
  bool is_active;
  uint32_t request_id;
  bool is_loading;
  uint32_t count;
  AppThreadSummary items[APP_THREADS_MAX_ITEMS];
} AppThreadsView;

typedef struct {
  uint64_t channel_id;
  uint64_t thread_root_id;
  char body[INPUT_EDIT_MAX_BYTES + 1];
  size_t body_len;
} AppDraft;

typedef struct {
  uint64_t client_nonce;
  uint64_t channel_id;
  uint64_t parent_id;
  uint64_t target_message_id;
  uint8_t msg_kind;
  bool broadcast_to_channel;
  int64_t created_at_ms;
  char body[PROTO_MAX_TEXT_BYTES + 1];
  size_t body_len;
} AppOutboxItem;

typedef enum {
  UNFURL_ENTRY_EMPTY = 0,
  UNFURL_ENTRY_PENDING = 1,
  UNFURL_ENTRY_READY = 2,
  UNFURL_ENTRY_FAILED = 3,
} AppUnfurlStatus;

typedef struct {
  AppUnfurlStatus status;
  char url[UNFURL_MAX_URL_BYTES];
  UnfurlMetadata meta;
} AppUnfurlEntry;

void app_search_open(AppState *state);
void app_search_on_query_changed(AppState *state);
void app_search_activate(AppState *state, uint32_t hit);
bool app_search_handle_key(AppState *state, SDL_Keycode key);

void app_prefs_init(AppState *state);
void app_prefs_select_preset(AppState *state, size_t preset_index);
void app_prefs_select_custom(AppState *state, size_t custom_index);
void app_prefs_import_theme_file(AppState *state, const char *path);
void app_prefs_set_zoom(AppState *state, uint32_t zoom_pct);
void app_prefs_step_zoom(AppState *state, int32_t delta_pct);
void app_prefs_set_density(AppState *state, UiDensity density);
void app_prefs_toggle_reduced_motion(AppState *state);
void app_prefs_toggle_link_unfurling(AppState *state);
void app_prefs_toggle_translate(AppState *state);
void app_prefs_set_translate_config(AppState *state, StrSlice url,
                                    StrSlice lang, bool consented);
void app_prefs_toggle_read_receipts(AppState *state);
void app_prefs_save(const AppState *state);

void app_thread_open(AppState *state, uint64_t channel_id, uint64_t root_id);
void app_thread_close(AppState *state);
void app_threads_view_open(AppState *state);
void app_edit_begin(AppState *state, uint64_t message_id);
void app_edit_begin_last_own(AppState *state);
void app_edit_cancel(AppState *state);
void app_delete_message(AppState *state, uint64_t message_id);
void app_draft_save_active(AppState *state);
bool app_channel_has_draft_or_outbox(const AppState *state,
                                     uint64_t channel_id);
void app_outbox_flush(AppState *state);
const AppUnfurlEntry *app_unfurl_lookup(const AppState *state, StrSlice url);
void app_unfurl_request(AppState *state, StrSlice url);
void app_open_link(AppState *state, StrSlice url);
void app_copy_code_block(AppState *state, StrSlice code);
void app_send_thread_input(AppState *state);

#endif
