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
typedef struct {
    uint32_t request_id;
    bool is_reactions_only;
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
ErrCode store_add_member(Store *store, uint64_t channel_id, uint64_t user_id);
ErrCode store_insert_message(Store *store, const DbMessage *msg);
ErrCode store_set_last_read(Store *store, uint64_t channel_id, uint64_t message_id);
ErrCode store_save_session(Store *store, const DbSession *session);
// Part 5.
ErrCode store_set_profile(Store *store, const DbProfile *profile);
ErrCode store_forget_hub_identity(Store *store);
// Part 9: peer E2EE identity & TOFU pin persistence.
ErrCode store_set_peer_identity(Store *store, const DbPeerIdentity *peer);
// self_user_id marks reactions as "mine" in the result.
ErrCode store_request_page(Store *store, uint32_t request_id, uint64_t channel_id, DbPageKind kind,
                           uint64_t anchor_id, uint32_t limit, uint64_t self_user_id);
ErrCode store_request_reactions(Store *store, uint32_t request_id, uint64_t channel_id, uint64_t first_id,
                                uint64_t last_id, uint64_t self_user_id);

// --- Emotes and reactions (Part 4) ---
ErrCode store_upsert_emote(Store *store, const DbEmote *emote);
ErrCode store_apply_reaction(Store *store, uint64_t channel_id, uint64_t message_id, uint64_t user_id,
                             StrSlice name, bool is_active, uint64_t seq);

// UI thread: returns false when no page is ready. The caller owns *out_page.
bool store_poll_page(Store *store, StorePage **out_page);
void store_page_free(StorePage **page);
StrSlice store_page_author(const StorePage *page, uint32_t index);
StrSlice store_page_body(const StorePage *page, uint32_t index);

#endif
