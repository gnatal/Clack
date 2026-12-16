#ifndef CLACK_UI_APP_INTERNAL_H
#define CLACK_UI_APP_INTERNAL_H

// Declarations shared only by the wiring layer (app.c, app_input.c,
// app_media.c, app_emoji.c). Components never include this header, which is
// what keeps the database headers out of them (CLAUDE.md §2).

#include "db/store.h"
#include "ui/app.h"

// Reactions carried by a message page or a reactions-only refresh.
void app_emoji_apply_reactions(AppState *state, const StorePage *page);
// Text as it is shown: bidi controls removed, combining marks capped.
StrSlice app_display_text(StrSlice text, char *buf, size_t cap);
// Part 9: initialize/unlock device E2EE identity from OS keychain or DB backup.
ErrCode app_e2ee_init(AppState *state, const DbSession *session);
// Part 10: visitor for db_load_sender_keys at startup (app_group.c).
void app_group_on_stored_key(const DbSenderKey *key, void *userdata);
// Part 10 (app_storage.c): opens the account's database encrypted at rest,
// with its master key from the OS keychain (an in-memory key without one).
ErrCode app_storage_open(AppState *state, DbContext **out_db);
// Part 10 / Part 18: search, tabs, sort, and full-history backfill (app_search.c).
void app_search_on_page(AppState *state, StorePage *page);
void app_search_set_tab(AppState *state, AppSearchTab tab);
void app_search_toggle_sort(AppState *state);
void app_search_start_backfill(AppState *state);
void app_search_on_backfill_done(AppState *state, const NetEvent *evt);
// Part 18: Quick Switcher, Back/Forward history, Pop-Out, Files Browser, Clipboard paste.
void app_quick_switcher_open(AppState *state);
void app_quick_switcher_rebuild(AppState *state);
void app_quick_switcher_activate(AppState *state, uint32_t index);
bool app_quick_switcher_handle_key(AppState *state, SDL_Keycode key);
void app_nav_back(AppState *state);
void app_nav_forward(AppState *state);
void app_popout_current(AppState *state);
void app_files_browser_open(AppState *state, int8_t kind_filter);
void app_files_browser_on_page(AppState *state, StorePage *page);
bool app_media_paste_clipboard(AppState *state);
void app_media_stage_path(AppState *state, bool in_thread, const char *path);
void app_modal_open(AppState *state, ModalKind kind);
void app_modal_close(AppState *state);
// Part 12 (app_messaging.c): drafts, offline outbox, threads, unfurl worker.
void app_draft_on_loaded(const DbDraft *draft, void *userdata);
void app_outbox_on_loaded(const DbOutboxItem *entry, void *userdata);
void app_draft_restore_channel(AppState *state, uint64_t channel_id);
void app_outbox_enqueue_local(AppState *state, const AppOutboxItem *item);
void app_outbox_repopulate_window(AppState *state, uint64_t channel_id, uint64_t parent_id);
bool app_messaging_on_page(AppState *state, const StorePage *page);
void app_unfurl_drain(AppState *state);
void app_unfurl_scan_window(AppState *state);
// Part 14A (app_productivity.c).
// Marks everything in a channel read (unless "Mark unread" holds the open
// channel), in memory and on disk, and syncs the cursor to the hub.
void app_mark_read(AppState *state, DirChannel *channel);
bool app_prod_on_page(AppState *state, const StorePage *page);
void app_prod_on_stored_pin(const DbPin *pin, void *userdata);

// Part 21 (app_admin.c, app_admin_actions.c).
void app_admin_after_success(AppState *state, ProtoAdminOp op, const NetEvent *evt);
void app_report_submit(AppState *state);

// Part 15 (app_notify.c): DB visitors at startup.
void app_notify_on_stored_prefs(const DbChannelPrefs *prefs, void *userdata);
void app_notify_on_stored_activity(const DbActivity *activity, void *userdata);

// Part 15 (app_account.c): "ana, bo, @cy" -> ascending, de-duplicated ids
// of known users; on an unknown name, false and the name in `bad`.
bool app_group_parse_members(const AppState *state, StrSlice csv, uint64_t *out, size_t cap, size_t *out_count,
                             char *bad, size_t bad_cap);

// Part 14B (app_productivity_b.c).
ErrCode app_prod_b_init(AppState *state);
void app_prod_b_shutdown(AppState *state);
void app_prod_b_on_stored_bookmark(const DbBookmark *b, void *userdata);
void app_prod_b_on_stored_reminder(const DbReminder *r, void *userdata);
void app_prod_b_on_stored_scheduled(const DbScheduledDraft *d, void *userdata);
void app_prod_b_on_net_event(AppState *state, const NetEvent *evt);
void app_prod_b_on_welcome(AppState *state);
void app_prod_b_on_disconnected(AppState *state);
void app_prod_b_on_channel_switch(AppState *state);
void app_prod_b_drain_translate(AppState *state);
int64_t app_prod_b_next_reminder_deadline_ms(const AppState *state, int64_t now_mono_ms);
void app_prod_b_check_reminders(AppState *state);
bool app_prod_b_on_media_prepared(AppState *state, MediaResult *result);
bool app_prod_b_on_media_read(AppState *state, MediaResult *result);

#endif
