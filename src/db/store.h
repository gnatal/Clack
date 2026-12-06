#ifndef CLACK_DB_STORE_H
#define CLACK_DB_STORE_H

#include "core/err.h"
#include "db/db.h"

// Background writer that owns a DbContext so the UI thread never blocks on
// disk I/O. Bursts of messages are written in a single transaction.

typedef struct Store Store;

// Takes ownership of *db (set to NULL on success).
ErrCode store_start(DbContext **db, Store **out_store);
// Writes everything still queued, closes the database and joins the thread.
void store_stop(Store **store);

// Non-blocking. Copies the message, so the caller's slices may be reused.
ErrCode store_insert_message(Store *store, const DbMessage *msg);

#endif
