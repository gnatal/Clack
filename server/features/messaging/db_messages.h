#ifndef CLACK_SERVER_FEATURES_MESSAGING_DB_MESSAGES_H
#define CLACK_SERVER_FEATURES_MESSAGING_DB_MESSAGES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage/server_db.h"

ErrCode sdb_visit_messages_after(ServerDb *db, uint64_t channel_id, uint64_t after_id,
                                 uint32_t limit, SdbMessageVisitor visit, void *userdata);
ErrCode sdb_max_message_id(ServerDb *db, uint64_t *out_id);
ErrCode sdb_record_message_meta(ServerDb *db, const SdbMessageMeta *meta);
ErrCode sdb_get_message_meta(ServerDb *db, uint64_t message_id, bool *out_found,
                             SdbMessageMeta *out_meta);
ErrCode sdb_bump_thread_reply(ServerDb *db, uint64_t parent_id, int64_t reply_at_ms);
ErrCode sdb_mark_message_edited(ServerDb *db, uint64_t target_message_id, int64_t edited_at_ms);
ErrCode sdb_mark_message_deleted(ServerDb *db, uint64_t target_message_id);
ErrCode sdb_record_is_redacted(ServerDb *db, uint64_t message_id, bool *out_redacted);
ErrCode sdb_redact_message(ServerDb *db, uint64_t channel_id, uint64_t message_id, uint64_t author_id);

#endif
