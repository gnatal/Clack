#ifndef CLACK_SERVER_AUDIT_LOG_H
#define CLACK_SERVER_AUDIT_LOG_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "core/err.h"
#include "core/str.h"
#include "storage/server_db.h"

typedef enum {
    AUDIT_OWNER_BOOTSTRAP = 1,
    AUDIT_ROLE_CHANGED,
    AUDIT_USER_DEACTIVATED,
    AUDIT_USER_REACTIVATED,
    AUDIT_RESET_CODE_ISSUED,
    AUDIT_SESSIONS_REVOKED,
    AUDIT_CHANNEL_POSTING,
    AUDIT_CHANNEL_MANAGER,
    AUDIT_CHANNEL_ARCHIVED,
    AUDIT_CHANNEL_DELETED,
    AUDIT_EMOTE_DELETED,
    AUDIT_EMOTE_RENAMED,
    AUDIT_EMOJI_POLICY,
    AUDIT_RETENTION_SET,
    AUDIT_RETENTION_RUN,
    AUDIT_REPORT_FILED,
    AUDIT_REPORT_RESOLVED,
    AUDIT_MESSAGE_REMOVED,
    AUDIT_USER_WARNED,
    AUDIT_USER_KICKED,
    AUDIT_EXPORT,
    AUDIT_QUOTA_SET,
    AUDIT_BARRIER_SET,
    AUDIT_AUTHZ_DENIED,
    AUDIT_SSO_SIGN_IN,
    AUDIT_SSO_PROVISIONED,
    AUDIT_SCIM_CHANGE,
    AUDIT_APP_CHANGE,
    AUDIT_ACTION_MAX = AUDIT_APP_CHANGE,
} AuditAction;

typedef enum {
    AUDIT_TARGET_NONE = 0,
    AUDIT_TARGET_USER,
    AUDIT_TARGET_CHANNEL,
    AUDIT_TARGET_EMOTE,
    AUDIT_TARGET_REPORT,
    AUDIT_TARGET_GROUP,
    AUDIT_TARGET_WORKSPACE,
    AUDIT_TARGET_MESSAGE,
} AuditTarget;

typedef struct {
    uint64_t actor_id;
    AuditAction action;
    AuditTarget target_kind;
    uint64_t target_id;
    StrSlice detail;
} AuditEntry;

typedef struct {
    uint64_t entries;
    uint64_t first_bad_id;
    uint64_t head_id;
} AuditVerifyReport;

ErrCode audit_append(ServerDb *db, int64_t now_ms, const AuditEntry *entry, uint64_t *out_id);
void audit_compute_hash(const uint8_t prev_hash[SDB_AUDIT_HASH_BYTES], const SdbAuditRow *row,
                        uint8_t out_hash[SDB_AUDIT_HASH_BYTES]);
ErrCode audit_verify(ServerDb *db, AuditVerifyReport *out_report);
ErrCode audit_write_jsonl(ServerDb *db, FILE *out, uint64_t after_id, uint64_t *out_count);
const char *audit_action_name(uint16_t action);
const char *audit_target_name(uint8_t target_kind);

#endif
