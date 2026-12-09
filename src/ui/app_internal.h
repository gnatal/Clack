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
// Part 10: a search page from the store thread (app_search.c).
void app_search_on_page(AppState *state, StorePage *page);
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

#endif
