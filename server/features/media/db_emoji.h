#ifndef CLACK_SERVER_FEATURES_MEDIA_DB_EMOJI_H
#define CLACK_SERVER_FEATURES_MEDIA_DB_EMOJI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage/server_db.h"

ErrCode sdb_load_emotes(ServerDb *db, SdbEmoteVisitor visit, void *userdata);
ErrCode sdb_insert_emote(ServerDb *db, StrSlice name, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,
                         uint64_t creator_id, int64_t now_ms, uint64_t *out_id);
ErrCode sdb_reaction_is_active(ServerDb *db, uint64_t message_id, uint64_t user_id, StrSlice name,
                               bool *out_active);
ErrCode sdb_reaction_names(ServerDb *db, uint64_t message_id, StrSlice name, uint32_t *out_distinct,
                           bool *out_has_name);
ErrCode sdb_set_reaction(ServerDb *db, uint64_t message_id, uint64_t user_id, StrSlice name,
                         uint64_t channel_id, bool is_active, uint64_t seq);
ErrCode sdb_max_reaction_seq(ServerDb *db, uint64_t *out_seq);
ErrCode sdb_visit_reactions_after(ServerDb *db, uint64_t channel_id, uint64_t after_seq, uint32_t limit,
                                  SdbReactionVisitor visit, void *userdata);
ErrCode sdb_delete_emote(ServerDb *db, uint64_t emote_id);
ErrCode sdb_rename_emote(ServerDb *db, uint64_t emote_id, StrSlice name);

#endif
