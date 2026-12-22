#ifndef CLACK_SERVER_FEATURES_AUTH_DB_INVITES_H
#define CLACK_SERVER_FEATURES_AUTH_DB_INVITES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage/server_db.h"

bool sdb_invite_is_usable(const SdbInvite *invite, int64_t now_ms);
ErrCode sdb_insert_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint64_t creator_id,
                          int64_t now_ms, int64_t expires_at_ms, uint32_t max_uses, uint64_t *out_id);
ErrCode sdb_find_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], bool *out_found,
                        SdbInvite *out_invite);
ErrCode sdb_redeem_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint64_t user_id,
                          int64_t now_ms, bool *out_redeemed);
ErrCode sdb_revoke_invite(ServerDb *db, uint64_t invite_id, uint64_t creator_id, bool *out_found);
ErrCode sdb_revoke_invite_by_hash(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], bool *out_found);
ErrCode sdb_visit_invites(ServerDb *db, uint64_t creator_id, uint64_t after_id, uint32_t limit,
                          SdbInviteVisitor visit, void *userdata);
ErrCode sdb_set_invite_guest(ServerDb *db, uint64_t invite_id, uint8_t guest_kind, ByteSlice channel_ids);
ErrCode sdb_invite_guest(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint8_t *out_kind,
                         uint64_t *out_ids, size_t cap, size_t *out_count);

#endif
