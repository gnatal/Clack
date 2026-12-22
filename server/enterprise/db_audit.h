#ifndef CLACK_SERVER_ENTERPRISE_DB_AUDIT_H
#define CLACK_SERVER_ENTERPRISE_DB_AUDIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage/server_db.h"

ErrCode sdb_audit_last(ServerDb *db, bool *out_found, uint64_t *out_id, uint8_t out_hash[SDB_AUDIT_HASH_BYTES]);
ErrCode sdb_audit_insert(ServerDb *db, const SdbAuditRow *row);
ErrCode sdb_audit_visit_after(ServerDb *db, uint64_t after_id, uint32_t limit, SdbAuditVisitor visit,
                              void *userdata);
ErrCode sdb_audit_visit_before(ServerDb *db, uint64_t before_id, uint32_t limit, SdbAuditVisitor visit,
                               void *userdata);

#endif
