#ifndef CLACK_DB_DB_H
#define CLACK_DB_DB_H

#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Synchronous SQLite access. Every query is a prepared statement with bound
// parameters; SQL text is never assembled at runtime.
//
// Threading: a DbContext must only be used by one thread at a time. In the
// app it is used by the main thread during startup (history load) and then
// handed to the Store writer thread for the rest of the run.

#define DB_MAX_AUTHOR_BYTES 64u

typedef struct DbContext DbContext;

typedef struct {
    bool is_outgoing;
    StrSlice author;
    StrSlice body;
    int64_t sent_at_ms;
    int64_t received_at_ms;
} DbMessage;

// Slices in *msg are only valid for the duration of the callback.
typedef void (*DbMessageVisitor)(const DbMessage *msg, void *userdata);

// Opens (or creates) the database file and applies schema migrations.
ErrCode db_open(const char *path, DbContext **out_db);
void db_close(DbContext **db);

ErrCode db_begin(DbContext *db);
ErrCode db_commit(DbContext *db);
ErrCode db_insert_message(DbContext *db, const DbMessage *msg);

// Visits the newest `limit` messages in chronological order. Rows that fail
// UTF-8 validation (e.g. a tampered file) are skipped, never rendered.
ErrCode db_load_recent_messages(DbContext *db, uint32_t limit, DbMessageVisitor visit,
                                void *userdata);

#endif
