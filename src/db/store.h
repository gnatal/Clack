#ifndef CLACK_DB_STORE_H
#define CLACK_DB_STORE_H

#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"
#include "db/db.h"

// Background thread that owns a DbContext so the UI thread never blocks on
// disk I/O. Writes are batched into one transaction per burst. Reads (message
// pages for the virtualized feed) run on the same thread, in queue order, so
// a page always reflects every write queued before it.
//
// All store_* request functions are non-blocking and copy their inputs.

typedef struct Store Store;

// Called from the store thread when a page result is ready. Thread-safe and
// cheap (e.g. push an SDL event). May be NULL.
typedef void (*StoreWakeFn)(void *userdata);

typedef struct {
    uint64_t id;
    uint64_t channel_id;  // Search & Threads results span channels (Parts 10, 12).
    uint64_t author_id;
    int64_t sent_at_ms;
    uint32_t author_offset;  // Into StorePage.text.
    uint32_t author_len;
    uint32_t body_offset;
    uint32_t body_len;
    bool has_attachment;
    Attachment attachment;
    // Part 12: threads, edit/delete metadata.
    uint64_t parent_id;
    bool broadcast_to_channel;
    uint32_t reply_count;
    int64_t last_reply_at_ms;
    int64_t edited_at_ms;
    bool is_deleted;
} StorePageRow;

// Aggregated reactions on one message of a page (Part 4).
typedef struct {
    uint64_t message_id;
    char name[DB_MAX_NAME_BYTES + 1];
    uint32_t count;
    bool is_mine;
} StoreReactionRow;

// One page of messages, ascending by id, with the reactions on them.
// Heap-owned; free with store_page_free.
//
// A "reactions only" page (store_request_reactions) carries no messages: it
// refreshes the reactions of messages first_id..last_id after a change, so
// the database stays the single source of truth for counts.
//
// A search page (store_request_search, Part 10) holds full-text matches
// across all channels, newest first, without attachments or reactions.
typedef struct {
    uint32_t request_id;
    bool is_reactions_only;
    bool is_search;
    bool is_thread;        // Part 12: replies to `parent_id` in `channel_id`.
    bool is_threads_list;  // Part 12: Threads sidebar view across all channels.
    // Part 14A: the channel's pinned messages (newest pin first), or the
    // answer to store_set_read_cursor (no rows: unread_count only).
    bool is_pins;
    bool is_read_cursor;
    bool is_files_list;    // Part 18: Files Browser list across channels.
    SearchSort search_sort;
    bool search_files_only;
    int8_t file_kind_filter;  // -1 = any; 0..3 = AttachKind.
    uint64_t last_read_id;
    uint32_t unread_count;
    uint64_t parent_id;
    char query[DB_SEARCH_MAX_QUERY + 1];  // Search pages: what was asked.
    size_t query_len;
    uint64_t first_id;  // Reactions-only pages: the id range covered.
    uint64_t last_id;
    uint64_t self_user_id;
    uint64_t channel_id;
    DbPageKind kind;
    uint64_t anchor_id;
    uint32_t limit;
    bool has_failed;
    uint32_t count;
    StorePageRow *rows;
    char *text;  // All author names and bodies, back to back.
    size_t text_len;
    size_t text_cap;
    StoreReactionRow *reactions;  // Ascending by message id.
    uint32_t reaction_count;
    uint32_t reaction_cap;
} StorePage;

// Takes ownership of *db (set to NULL on success).
ErrCode store_start(DbContext **db, StoreWakeFn wake_fn, void *wake_userdata, Store **out_store);
// Writes everything still queued, closes the database and joins the thread.
void store_stop(Store **store);

ErrCode store_upsert_user(Store *store, uint64_t id, StrSlice name);
ErrCode store_upsert_channel(Store *store, uint64_t id, StrSlice name);
ErrCode store_upsert_dm(Store *store, uint64_t channel_id, uint64_t peer_id);
ErrCode store_upsert_group_dm(Store *store, uint64_t channel_id);
ErrCode store_add_member(Store *store, uint64_t channel_id, uint64_t user_id);
ErrCode store_insert_message(Store *store, const DbMessage *msg);
ErrCode store_set_last_read(Store *store, uint64_t channel_id, uint64_t message_id);
ErrCode store_save_session(Store *store, const DbSession *session);
// Part 5.
ErrCode store_set_profile(Store *store, const DbProfile *profile);
// Part 9: peer E2EE identity & TOFU pin persistence.
ErrCode store_set_peer_identity(Store *store, const DbPeerIdentity *peer);
// self_user_id marks reactions as "mine" in the result.
ErrCode store_request_page(Store *store, uint32_t request_id, uint64_t channel_id, DbPageKind kind,
                           uint64_t anchor_id, uint32_t limit, uint64_t self_user_id);
ErrCode store_request_reactions(Store *store, uint32_t request_id, uint64_t channel_id, uint64_t first_id,
                                uint64_t last_id, uint64_t self_user_id);

// --- Group channels and search (Part 10) ---
ErrCode store_delete_channel(Store *store, uint64_t channel_id);
ErrCode store_delete_member(Store *store, uint64_t channel_id, uint64_t user_id);
// The key is copied into the queue and wiped once written.
ErrCode store_save_sender_key(Store *store, const DbSenderKey *key);
// Delivered through store_poll_page as a page with is_search set.
ErrCode store_request_search(Store *store, uint32_t request_id, StrSlice query, uint32_t limit);
// Part 18: structured Power Search with sort order & optional files-only filter.
ErrCode store_request_search_ex(Store *store, uint32_t request_id, StrSlice query,
                                SearchSort sort, bool files_only, int8_t file_kind_filter,
                                uint32_t limit);
// Part 18: list shared files across channels (delivered with is_files_list set).
ErrCode store_request_files(Store *store, uint32_t request_id, StrSlice filter_query,
                            int8_t file_kind_filter, uint32_t limit);

// --- Threads, edit/delete, drafts, and offline outbox (Part 12) ---
ErrCode store_edit_message(Store *store, uint64_t message_id, uint64_t author_id, StrSlice new_body,
                           int64_t edited_at_ms);
ErrCode store_delete_message(Store *store, uint64_t message_id, uint64_t author_id);
ErrCode store_request_thread(Store *store, uint32_t request_id, uint64_t channel_id,
                             uint64_t parent_id, uint32_t limit, uint64_t self_user_id);
ErrCode store_request_threads_list(Store *store, uint32_t request_id, uint64_t self_user_id,
                                   uint32_t limit);
ErrCode store_follow_thread(Store *store, uint64_t channel_id, uint64_t parent_id, bool follow);
ErrCode store_save_draft(Store *store, uint64_t channel_id, uint64_t parent_id, StrSlice body);
ErrCode store_outbox_enqueue(Store *store, const DbOutboxItem *item);
ErrCode store_outbox_remove(Store *store, uint64_t client_nonce);

// --- Emotes and reactions (Part 4) ---
ErrCode store_upsert_emote(Store *store, const DbEmote *emote);
ErrCode store_delete_emote(Store *store, uint64_t emote_id);
// Part 21: blanks a message an admin removed (whoever wrote it).
ErrCode store_moderate_message(Store *store, uint64_t message_id);  // Part 21: an admin removed it.
ErrCode store_apply_reaction(Store *store, uint64_t channel_id, uint64_t message_id, uint64_t user_id,
                             StrSlice name, bool is_active, uint64_t seq);

// --- Pins and read cursors (Part 14A) ---
ErrCode store_set_pin(Store *store, const DbPin *pin, bool is_pinned);
ErrCode store_clear_pins(Store *store);
// Delivered as a page with is_pins set.
ErrCode store_request_pins(Store *store, uint32_t request_id, uint64_t channel_id, uint32_t limit);
// Sets the cursor exactly, then delivers a page with is_read_cursor set and
// the channel's recounted unread_count.
ErrCode store_set_read_cursor(Store *store, uint32_t request_id, uint64_t channel_id, uint64_t last_read_id,
                              uint64_t self_user_id);

// --- Bookmarks, reminders, scheduled drafts, personal sync (Part 14B) ---
ErrCode store_upsert_bookmark(Store *store, const DbBookmark *bookmark);
ErrCode store_delete_bookmark(Store *store, uint64_t message_id);
ErrCode store_clear_bookmarks(Store *store);
ErrCode store_upsert_reminder(Store *store, const DbReminder *reminder);
ErrCode store_delete_reminder(Store *store, uint64_t id);
ErrCode store_clear_reminders(Store *store);
ErrCode store_upsert_scheduled_draft(Store *store, const DbScheduledDraft *draft);
ErrCode store_delete_scheduled_draft(Store *store, uint64_t scheduled_id);
ErrCode store_set_personal_sync_version(Store *store, uint64_t version);

// --- Notification settings and the Activity feed (Part 15) ---
ErrCode store_set_channel_prefs(Store *store, const DbChannelPrefs *prefs);
ErrCode store_add_activity(Store *store, const DbActivity *activity);
// message_id 0 marks everything read.
ErrCode store_mark_activity_read(Store *store, uint64_t message_id);

// UI thread: returns false when no page is ready. The caller owns *out_page.
bool store_poll_page(Store *store, StorePage **out_page);
void store_page_free(StorePage **page);
StrSlice store_page_author(const StorePage *page, uint32_t index);
StrSlice store_page_body(const StorePage *page, uint32_t index);

#endif
