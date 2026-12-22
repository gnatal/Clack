#ifndef CLACK_SERVER_FEATURES_DOCS_DB_DOCS_H
#define CLACK_SERVER_FEATURES_DOCS_DB_DOCS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage/server_db.h"

ErrCode sdb_doc_info(ServerDb *db, uint64_t channel_id, uint64_t doc_id, bool *out_found, uint8_t *out_kind,
                     uint32_t *out_op_count);
ErrCode sdb_append_doc_op(ServerDb *db, const SdbDocOp *op, bool is_new_doc);
ErrCode sdb_visit_doc_ops_after(ServerDb *db, uint64_t channel_id, uint64_t after_seq, uint32_t limit,
                                SdbDocOpVisitor visit, void *userdata);
ErrCode sdb_load_channel_docs(ServerDb *db, SdbChannelDocsVisitor visit, void *userdata);
ErrCode sdb_get_user_sidebar(ServerDb *db, uint64_t user_id, uint64_t *out_version, int64_t *out_updated_at_ms,
                             uint8_t *out_blob, size_t blob_cap, size_t *out_len, bool *out_found);
ErrCode sdb_set_user_sidebar(ServerDb *db, uint64_t user_id, uint64_t version, int64_t updated_at_ms,
                             ByteSlice blob);

#endif
