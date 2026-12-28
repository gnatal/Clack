#ifndef CLACK_SERVER_ENTERPRISE_DB_REPORTS_H
#define CLACK_SERVER_ENTERPRISE_DB_REPORTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage/server_db.h"

ErrCode sdb_insert_report(ServerDb *db, const SdbReport *report, int64_t now_ms, uint64_t *out_id);
ErrCode sdb_report_brief(ServerDb *db, uint64_t report_id, bool *out_found, SdbReport *out);
ErrCode sdb_visit_reports(ServerDb *db, bool include_resolved, uint64_t after_id, uint32_t limit,
                          SdbReportVisitor visit, void *userdata);
ErrCode sdb_resolve_report(ServerDb *db, uint64_t report_id, uint8_t action, uint64_t by_user_id, int64_t now_ms);
ErrCode sdb_count_open_reports(ServerDb *db, uint32_t *out_count);
ErrCode sdb_insert_warning(ServerDb *db, const SdbWarning *warning, int64_t now_ms, uint64_t *out_id);
ErrCode sdb_visit_warnings(ServerDb *db, uint64_t user_id, uint64_t after_id, uint32_t limit,
                           SdbWarningVisitor visit, void *userdata);
ErrCode sdb_delete_warnings_up_to(ServerDb *db, uint64_t user_id, uint64_t max_id);

#endif
