#ifndef CLACK_DB_STORE_H
#define CLACK_DB_STORE_H

#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"
#include "db/db.h"

typedef struct Store Store;

typedef void (*StoreWakeFn)(void *userdata);

typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t author_id;
    int64_t sent_at_ms;
    uint32_t author_offset;
    uint32_t author_len;
    uint32_t body_offset;
    uint32_t body_len;
    bool has_attachment;
    Attachment attachment;
    uint64_t parent_id;
    bool broadcast_to_channel;
    uint32_t reply_count;
    int64_t last_reply_at_ms;
    int64_t edited_at_ms;
    bool is_deleted;
} StorePageRow;

typedef struct {
    uint64_t message_id;
    char name[DB_MAX_NAME_BYTES + 1];
    uint32_t count;
    bool is_mine;
} StoreReactionRow;

typedef struct {
    uint32_t request_id;
    bool is_reactions_only;
    bool is_search;
    bool is_thread;
    bool is_threads_list;
    bool is_pins;
    bool is_read_cursor;
    bool is_files_list;
    SearchSort search_sort;
    bool search_files_only;
    int8_t file_kind_filter;
    uint64_t last_read_id;
    uint32_t unread_count;
    uint64_t parent_id;
    char query[DB_SEARCH_MAX_QUERY + 1];
    size_t query_len;
    uint64_t first_id;
    uint64_t last_id;
    uint64_t self_user_id;
    uint64_t channel_id;
    DbPageKind kind;
    uint64_t anchor_id;
    uint32_t limit;
    bool has_failed;
    uint32_t count;
    StorePageRow *rows;
    char *text;
    size_t text_len;
    size_t text_cap;
    StoreReactionRow *reactions;
    uint32_t reaction_count;
    uint32_t reaction_cap;
} StorePage;

ErrCode store_start(DbContext **db, StoreWakeFn wake_fn, void *wake_userdata, Store **out_store);
void store_stop(Store **store);
void store_stop_and_take_db(Store **store, DbContext **out_db);

ErrCode store_upsert_user(Store *store, uint64_t id, StrSlice name);
ErrCode store_upsert_channel(Store *store, uint64_t id, StrSlice name);
ErrCode store_upsert_dm(Store *store, uint64_t channel_id, uint64_t peer_id);
ErrCode store_upsert_group_dm(Store *store, uint64_t channel_id);
ErrCode store_add_member(Store *store, uint64_t channel_id, uint64_t user_id);
ErrCode store_insert_message(Store *store, const DbMessage *msg);
ErrCode store_replace_message(Store *store, const DbMessage *msg);
ErrCode store_set_last_read(Store *store, uint64_t channel_id, uint64_t message_id);
ErrCode store_save_session(Store *store, const DbSession *session);
ErrCode store_set_profile(Store *store, const DbProfile *profile);
ErrCode store_set_peer_identity(Store *store, const DbPeerIdentity *peer);
ErrCode store_request_page(Store *store, uint32_t request_id, uint64_t channel_id, DbPageKind kind,
                           uint64_t anchor_id, uint32_t limit, uint64_t self_user_id);
ErrCode store_request_reactions(Store *store, uint32_t request_id, uint64_t channel_id, uint64_t first_id,
                                uint64_t last_id, uint64_t self_user_id);

ErrCode store_delete_channel(Store *store, uint64_t channel_id);
ErrCode store_delete_member(Store *store, uint64_t channel_id, uint64_t user_id);
ErrCode store_dismiss_key_notice(Store *store, uint64_t channel_id);
ErrCode store_save_sender_key(Store *store, const DbSenderKey *key);
ErrCode store_save_dm_replay(Store *store, uint64_t replay_key, uint64_t message_id);
ErrCode store_request_search_ex(Store *store, uint32_t request_id, StrSlice query,
                                SearchSort sort, bool files_only, int8_t file_kind_filter,
                                uint32_t limit);
ErrCode store_request_files(Store *store, uint32_t request_id, StrSlice filter_query,
                            int8_t file_kind_filter, uint32_t limit);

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

ErrCode store_upsert_emote(Store *store, const DbEmote *emote);
ErrCode store_delete_emote(Store *store, uint64_t emote_id);
ErrCode store_moderate_message(Store *store, uint64_t message_id);
ErrCode store_apply_reaction(Store *store, uint64_t channel_id, uint64_t message_id, uint64_t user_id,
                             StrSlice name, bool is_active, uint64_t seq);

ErrCode store_set_pin(Store *store, const DbPin *pin, bool is_pinned);
ErrCode store_clear_pins(Store *store);
ErrCode store_request_pins(Store *store, uint32_t request_id, uint64_t channel_id, uint32_t limit);
ErrCode store_set_read_cursor(Store *store, uint32_t request_id, uint64_t channel_id, uint64_t last_read_id,
                              uint64_t self_user_id);

ErrCode store_upsert_bookmark(Store *store, const DbBookmark *bookmark);
ErrCode store_delete_bookmark(Store *store, uint64_t message_id);
ErrCode store_clear_bookmarks(Store *store);
ErrCode store_upsert_reminder(Store *store, const DbReminder *reminder);
ErrCode store_delete_reminder(Store *store, uint64_t id);
ErrCode store_clear_reminders(Store *store);
ErrCode store_upsert_scheduled_draft(Store *store, const DbScheduledDraft *draft);
ErrCode store_delete_scheduled_draft(Store *store, uint64_t scheduled_id);
ErrCode store_set_personal_sync_version(Store *store, uint64_t version);

ErrCode store_set_channel_prefs(Store *store, const DbChannelPrefs *prefs);
ErrCode store_add_activity(Store *store, const DbActivity *activity);
ErrCode store_mark_activity_read(Store *store, uint64_t message_id);
ErrCode store_add_moderation_warning(Store *store, const DbModWarning *warning);
ErrCode store_delete_moderation_warning(Store *store, uint64_t id);

bool store_poll_page(Store *store, StorePage **out_page);
void store_page_free(StorePage **page);
StrSlice store_page_author(const StorePage *page, uint32_t index);
StrSlice store_page_body(const StorePage *page, uint32_t index);

#endif
