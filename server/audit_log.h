#ifndef CLACK_SERVER_AUDIT_LOG_H
#define CLACK_SERVER_AUDIT_LOG_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "core/err.h"
#include "core/str.h"
#include "server_db.h"

// Part 21: the append-only, tamper-evident audit log (table audit_logs).
//
// Each entry's hash is SHA-256 over a domain tag, the previous entry's hash
// (32 zero bytes for the first) and every field of the entry in a fixed
// big-endian layout (see audit_compute_hash). Changing, inserting or
// removing any entry breaks every later hash. The newest (id, hash) is also
// anchored in hub_meta, so cutting entries off the end is detected too.
// SQLite triggers refuse UPDATE and DELETE on the table; the chain is what
// catches someone who edits the file directly.
//
// Details are short operator-readable text (never secrets: no codes, tokens
// or message content). Exported as JSON Lines for SIEM ingestion.

typedef enum {
    AUDIT_OWNER_BOOTSTRAP = 1,  // The hub made its first account the owner.
    AUDIT_ROLE_CHANGED,         // detail: "member->admin".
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
    AUDIT_AUTHZ_DENIED,         // detail: the operation that was refused.
    AUDIT_SSO_SIGN_IN,
    AUDIT_SSO_PROVISIONED,
    AUDIT_SCIM_CHANGE,
    AUDIT_ACTION_MAX = AUDIT_SCIM_CHANGE,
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
    uint64_t actor_id;     // 0 = the operator (CLI), SCIM or the hub itself.
    AuditAction action;
    AuditTarget target_kind;
    uint64_t target_id;
    StrSlice detail;       // Cut to SDB_MAX_AUDIT_DETAIL_BYTES at a UTF-8 boundary.
} AuditEntry;

typedef struct {
    uint64_t entries;
    uint64_t first_bad_id;  // 0 when the chain is intact.
    uint64_t head_id;       // The anchored newest id (0 = none yet).
} AuditVerifyReport;

// Appends one entry; *out_id (optional) receives its id.
ErrCode audit_append(ServerDb *db, int64_t now_ms, const AuditEntry *entry, uint64_t *out_id);
// The chain hash of `row` given its predecessor's hash (row->prev_hash is ignored).
void audit_compute_hash(const uint8_t prev_hash[SDB_AUDIT_HASH_BYTES], const SdbAuditRow *row,
                        uint8_t out_hash[SDB_AUDIT_HASH_BYTES]);
// Walks the whole chain. ERR_INTEGRITY (with first_bad_id) when any entry
// or the anchor does not match.
ErrCode audit_verify(ServerDb *db, AuditVerifyReport *out_report);
// One JSON object per line, oldest first, after after_id.
ErrCode audit_write_jsonl(ServerDb *db, FILE *out, uint64_t after_id, uint64_t *out_count);
const char *audit_action_name(uint16_t action);
const char *audit_target_name(uint8_t target_kind);

#endif
