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
    uint64_t author_id;
    int64_t sent_at_ms;
    uint32_t author_offset;  // Into StorePage.text.
    uint32_t author_len;
    uint32_t body_offset;
    uint32_t body_len;
    bool has_attachment;
    Attachment attachment;
} StorePageRow;

// One page of messages, ascending by id. Heap-owned; free with store_page_free.
typedef struct {
    uint32_t request_id;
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
} StorePage;

// Takes ownership of *db (set to NULL on success).
ErrCode store_start(DbContext **db, StoreWakeFn wake_fn, void *wake_userdata, Store **out_store);
// Writes everything still queued, closes the database and joins the thread.
void store_stop(Store **store);

ErrCode store_upsert_user(Store *store, uint64_t id, StrSlice name);
ErrCode store_upsert_channel(Store *store, uint64_t id, StrSlice name);
ErrCode store_add_member(Store *store, uint64_t channel_id, uint64_t user_id);
ErrCode store_insert_message(Store *store, const DbMessage *msg);
ErrCode store_set_last_read(Store *store, uint64_t channel_id, uint64_t message_id);
ErrCode store_save_session(Store *store, const DbSession *session);
ErrCode store_request_page(Store *store, uint32_t request_id, uint64_t channel_id, DbPageKind kind,
                           uint64_t anchor_id, uint32_t limit);

// UI thread: returns false when no page is ready. The caller owns *out_page.
bool store_poll_page(Store *store, StorePage **out_page);
void store_page_free(StorePage **page);
StrSlice store_page_author(const StorePage *page, uint32_t index);
StrSlice store_page_body(const StorePage *page, uint32_t index);

#endif
