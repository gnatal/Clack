#ifndef CLACK_SERVER_FEATURES_APPS_DB_APPS_H
#define CLACK_SERVER_FEATURES_APPS_DB_APPS_H

#include <stdint.h>

#include "storage/server_db.h"

typedef struct {
    uint64_t id;
    uint64_t bot_id;
    StrSlice name;
    StrSlice usage;
    StrSlice description;
} SdbCommand;

typedef struct {
    uint64_t id;
    uint64_t bot_id;
    uint64_t channel_id;
    StrSlice label;
    const uint8_t *secret_hash;
    int64_t created_at_ms;
    int64_t last_used_ms;
    uint32_t delivered;
    uint32_t failed;
} SdbWebhook;

typedef void (*SdbCommandVisitor)(const SdbCommand *command, void *userdata);
typedef void (*SdbWebhookVisitor)(const SdbWebhook *webhook, void *userdata);

ErrCode sdb_load_bots(ServerDb *db, SdbIdPairVisitor visit, void *userdata);
ErrCode sdb_insert_bot(ServerDb *db, StrSlice name, const uint8_t token_hash[SDB_TOKEN_HASH_BYTES], uint32_t scopes,
                       int64_t now_ms, uint64_t *out_id);
ErrCode sdb_set_bot_scopes(ServerDb *db, uint64_t bot_id, uint32_t scopes);

ErrCode sdb_load_commands(ServerDb *db, SdbCommandVisitor visit, void *userdata);
ErrCode sdb_insert_command(ServerDb *db, const SdbCommand *command, uint64_t *out_id);
ErrCode sdb_update_command(ServerDb *db, const SdbCommand *command);
ErrCode sdb_delete_command(ServerDb *db, uint64_t command_id);

ErrCode sdb_load_webhooks(ServerDb *db, SdbWebhookVisitor visit, void *userdata);
ErrCode sdb_insert_webhook(ServerDb *db, const SdbWebhook *webhook, uint64_t *out_id);
ErrCode sdb_note_webhook_use(ServerDb *db, const SdbWebhook *webhook);
ErrCode sdb_delete_webhook(ServerDb *db, uint64_t webhook_id);

#endif
