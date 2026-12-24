#include "features/apps/db_apps.h"

#include <sqlite3.h>

#include "features/account/db_users.h"
#include "storage/server_db_internal.h"

static const SdbStmtSql SDB_APPS_SQL[] = {
    {SDB_STMT_LOAD_BOTS,
     "SELECT id, bot_scopes FROM users WHERE is_bot = 1 ORDER BY id;"},
    {SDB_STMT_MARK_BOT,
     "UPDATE users SET is_bot = 1, bot_scopes = ?2 WHERE id = ?1;"},
    {SDB_STMT_LOAD_COMMANDS,
     "SELECT id, bot_id, name, usage, description FROM bot_commands ORDER BY id;"},
    {SDB_STMT_INSERT_COMMAND,
     "INSERT INTO bot_commands (bot_id, name, usage, description) VALUES (?1, ?2, ?3, ?4);"},
    {SDB_STMT_UPDATE_COMMAND,
     "UPDATE bot_commands SET usage = ?2, description = ?3 WHERE id = ?1;"},
    {SDB_STMT_DELETE_COMMAND,
     "DELETE FROM bot_commands WHERE id = ?1;"},
    {SDB_STMT_LOAD_WEBHOOKS,
     "SELECT id, bot_id, channel_id, label, secret_hash, created_at_ms, last_used_ms, delivered, failed"
     " FROM webhooks ORDER BY id;"},
    {SDB_STMT_INSERT_WEBHOOK,
     "INSERT INTO webhooks (bot_id, channel_id, label, secret_hash, created_at_ms) VALUES (?1, ?2, ?3, ?4, ?5);"},
    {SDB_STMT_NOTE_WEBHOOK_USE,
     "UPDATE webhooks SET last_used_ms = ?2, delivered = ?3, failed = ?4 WHERE id = ?1;"},
    {SDB_STMT_DELETE_WEBHOOK,
     "DELETE FROM webhooks WHERE id = ?1;"},
};

const SdbStmtTable SDB_TABLE_APPS = {SDB_APPS_SQL, sizeof(SDB_APPS_SQL) / sizeof(SDB_APPS_SQL[0])};

ErrCode sdb_load_bots(ServerDb *db, SdbIdPairVisitor visit, void *userdata) {
    return sdb_visit_pairs(db, SDB_STMT_LOAD_BOTS, visit, userdata);
}

ErrCode sdb_set_bot_scopes(ServerDb *db, uint64_t bot_id, uint32_t scopes) {
    return sdb_write_ids(db, SDB_STMT_MARK_BOT, bot_id, scopes);
}

ErrCode sdb_insert_bot(ServerDb *db, StrSlice name, const uint8_t token_hash[SDB_TOKEN_HASH_BYTES], uint32_t scopes,
                       int64_t now_ms, uint64_t *out_id) {
    ErrCode err = sdb_begin(db);
    if (err != ERR_OK) {
        return err;
    }
    err = sdb_insert_user(db, name, token_hash, NULL, now_ms, out_id);
    if (err == ERR_OK) {
        err = sdb_set_bot_scopes(db, *out_id, scopes);
    }
    if (err == ERR_OK) {
        err = sdb_commit(db);
    }
    if (err != ERR_OK) {
        sdb_rollback(db);
    }
    return err;
}

ErrCode sdb_load_commands(ServerDb *db, SdbCommandVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_COMMANDS);
    int rc = SQLITE_DONE;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbCommand row = {
            .id = sdb_column_id(stmt, 0),
            .bot_id = sdb_column_id(stmt, 1),
            .name = sdb_column_text(stmt, 2),
            .usage = sdb_column_text(stmt, 3),
            .description = sdb_column_text(stmt, 4),
        };
        visit(&row, userdata);
    }
    return sdb_finish_rows(db, stmt, rc);
}

static int sdb_bind_command_text(sqlite3_stmt *stmt, int first, const SdbCommand *command) {
    int rc = sdb_bind_text(stmt, first, command->usage);
    return (rc == SQLITE_OK) ? sdb_bind_text(stmt, first + 1, command->description) : rc;
}

ErrCode sdb_insert_command(ServerDb *db, const SdbCommand *command, uint64_t *out_id) {
    if (db == NULL || command == NULL || out_id == NULL || !sdb_id_fits(command->bot_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_COMMAND);
    int rc = sdb_bind_id(stmt, 1, command->bot_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_text(stmt, 2, command->name);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_command_text(stmt, 3, command);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

ErrCode sdb_update_command(ServerDb *db, const SdbCommand *command) {
    if (db == NULL || command == NULL || !sdb_id_fits(command->id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_UPDATE_COMMAND);
    int rc = sdb_bind_id(stmt, 1, command->id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_command_text(stmt, 2, command);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_delete_command(ServerDb *db, uint64_t command_id) {
    return sdb_write_user(db, SDB_STMT_DELETE_COMMAND, command_id);
}

ErrCode sdb_load_webhooks(ServerDb *db, SdbWebhookVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_WEBHOOKS);
    int rc = SQLITE_DONE;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        if (sqlite3_column_bytes(stmt, 4) != (int)SDB_SECRET_HASH_BYTES) {
            continue;
        }
        SdbWebhook row = {
            .id = sdb_column_id(stmt, 0),
            .bot_id = sdb_column_id(stmt, 1),
            .channel_id = sdb_column_id(stmt, 2),
            .label = sdb_column_text(stmt, 3),
            .secret_hash = sqlite3_column_blob(stmt, 4),
            .created_at_ms = (int64_t)sdb_column_u64(stmt, 5),
            .last_used_ms = (int64_t)sdb_column_u64(stmt, 6),
            .delivered = sdb_column_u32(stmt, 7),
            .failed = sdb_column_u32(stmt, 8),
        };
        visit(&row, userdata);
    }
    return sdb_finish_rows(db, stmt, rc);
}

ErrCode sdb_insert_webhook(ServerDb *db, const SdbWebhook *webhook, uint64_t *out_id) {
    if (db == NULL || webhook == NULL || webhook->secret_hash == NULL || out_id == NULL ||
        !sdb_id_fits(webhook->bot_id) || !sdb_id_fits(webhook->channel_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_WEBHOOK);
    int rc = sdb_bind_pair(stmt, webhook->bot_id, webhook->channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_text(stmt, 3, webhook->label);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 4, webhook->secret_hash, (int)SDB_SECRET_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 5, (sqlite3_int64)webhook->created_at_ms);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

ErrCode sdb_note_webhook_use(ServerDb *db, const SdbWebhook *webhook) {
    if (db == NULL || webhook == NULL || !sdb_id_fits(webhook->id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_NOTE_WEBHOOK_USE);
    int rc = sdb_bind_id(stmt, 1, webhook->id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)webhook->last_used_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)webhook->delivered);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, (sqlite3_int64)webhook->failed);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_delete_webhook(ServerDb *db, uint64_t webhook_id) {
    return sdb_write_user(db, SDB_STMT_DELETE_WEBHOOK, webhook_id);
}
