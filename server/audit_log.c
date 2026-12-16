#include "audit_log.h"

#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"

_Static_assert(SDB_AUDIT_HASH_BYTES == CRYPTO_SHA256_BYTES, "audit hash is SHA-256");

static const char AUDIT_DOMAIN[] = "clack-audit-v1";
static const char META_AUDIT_HEAD[] = "audit_head";  // u64 BE id || 32-byte hash.
#define AUDIT_HEAD_BYTES (8u + SDB_AUDIT_HASH_BYTES)
#define AUDIT_HASH_INPUT_BYTES (sizeof(AUDIT_DOMAIN) - 1u + SDB_AUDIT_HASH_BYTES + 8u + 8u + 8u + 2u + 1u + 8u + 2u + \
                                SDB_MAX_AUDIT_DETAIL_BYTES)

static size_t audit_put_u64(uint8_t *out, uint64_t v) {
    for (size_t i = 0; i < 8u; i++) {
        out[i] = (uint8_t)(v >> (56u - 8u * i));
    }
    return 8u;
}

static uint64_t audit_get_u64(const uint8_t *in) {
    uint64_t v = 0;
    for (size_t i = 0; i < 8u; i++) {
        v = (v << 8u) | in[i];
    }
    return v;
}

static size_t audit_put_u16(uint8_t *out, uint16_t v) {
    out[0] = (uint8_t)(v >> 8u);
    out[1] = (uint8_t)(v & 0xFFu);
    return 2u;
}

void audit_compute_hash(const uint8_t prev_hash[SDB_AUDIT_HASH_BYTES], const SdbAuditRow *row,
                        uint8_t out_hash[SDB_AUDIT_HASH_BYTES]) {
    uint8_t buf[AUDIT_HASH_INPUT_BYTES];
    size_t detail_len = (row->detail.len <= SDB_MAX_AUDIT_DETAIL_BYTES) ? row->detail.len
                                                                         : SDB_MAX_AUDIT_DETAIL_BYTES;
    size_t n = 0;
    memcpy(buf, AUDIT_DOMAIN, sizeof(AUDIT_DOMAIN) - 1u);
    n += sizeof(AUDIT_DOMAIN) - 1u;
    memcpy(buf + n, prev_hash, SDB_AUDIT_HASH_BYTES);
    n += SDB_AUDIT_HASH_BYTES;
    n += audit_put_u64(buf + n, row->id);
    n += audit_put_u64(buf + n, (uint64_t)row->at_ms);
    n += audit_put_u64(buf + n, row->actor_id);
    n += audit_put_u16(buf + n, row->action);
    buf[n++] = row->target_kind;
    n += audit_put_u64(buf + n, row->target_id);
    n += audit_put_u16(buf + n, (uint16_t)detail_len);
    if (detail_len > 0) {
        memcpy(buf + n, row->detail.ptr, detail_len);
        n += detail_len;
    }
    crypto_sha256(bytes_make(buf, n), out_hash);
}

// Detail text is operator-facing: valid UTF-8, one line, bounded.
static StrSlice audit_clean_detail(StrSlice detail) {
    if (detail.ptr == NULL || !utf8_is_valid(detail.ptr, detail.len) || str_has_control_chars(detail, false)) {
        return str_make("", 0);
    }
    size_t len = utf8_floor_boundary(detail.ptr, detail.len, SDB_MAX_AUDIT_DETAIL_BYTES);
    return str_make(detail.ptr, len);
}

static ErrCode audit_store_head(ServerDb *db, uint64_t id, const uint8_t hash[SDB_AUDIT_HASH_BYTES]) {
    uint8_t head[AUDIT_HEAD_BYTES];
    audit_put_u64(head, id);
    memcpy(head + 8u, hash, SDB_AUDIT_HASH_BYTES);
    return sdb_meta_set(db, META_AUDIT_HEAD, bytes_make(head, sizeof(head)));
}

ErrCode audit_append(ServerDb *db, int64_t now_ms, const AuditEntry *entry, uint64_t *out_id) {
    if (db == NULL || entry == NULL || entry->action < AUDIT_OWNER_BOOTSTRAP || entry->action > AUDIT_ACTION_MAX) {
        return ERR_INVALID_ARG;
    }
    bool found = false;
    uint64_t last_id = 0;
    SdbAuditRow row = {0};
    ErrCode err = sdb_audit_last(db, &found, &last_id, row.prev_hash);
    if (err != ERR_OK) {
        return err;
    }
    if (last_id == UINT64_MAX) {
        return ERR_LIMIT_REACHED;
    }
    row.id = last_id + 1u;
    row.at_ms = now_ms;
    row.actor_id = entry->actor_id;
    row.action = (uint16_t)entry->action;
    row.target_kind = (uint8_t)entry->target_kind;
    row.target_id = entry->target_id;
    row.detail = audit_clean_detail(entry->detail);
    audit_compute_hash(row.prev_hash, &row, row.hash);
    err = sdb_audit_insert(db, &row);
    if (err == ERR_OK) {
        // A crash between the two writes leaves the anchor one entry behind,
        // which audit_verify accepts (it is never ahead of the table).
        err = audit_store_head(db, row.id, row.hash);
    }
    if (err == ERR_OK && out_id != NULL) {
        *out_id = row.id;
    }
    return err;
}

typedef struct {
    uint8_t prev_hash[SDB_AUDIT_HASH_BYTES];
    uint64_t expected_id;
    uint64_t entries;
    uint64_t first_bad_id;
    uint64_t head_id;
    uint8_t head_hash[SDB_AUDIT_HASH_BYTES];
    bool is_head_seen;
} AuditWalk;

static bool audit_verify_row(const SdbAuditRow *row, void *userdata) {
    AuditWalk *walk = userdata;
    uint8_t expected[SDB_AUDIT_HASH_BYTES];
    audit_compute_hash(walk->prev_hash, row, expected);
    bool is_linked = row->id == walk->expected_id &&
                     crypto_bytes_equal(row->prev_hash, walk->prev_hash, SDB_AUDIT_HASH_BYTES) &&
                     crypto_bytes_equal(row->hash, expected, SDB_AUDIT_HASH_BYTES);
    if (!is_linked) {
        walk->first_bad_id = (row->id != 0) ? row->id : walk->expected_id;
        return false;
    }
    if (row->id == walk->head_id) {
        walk->is_head_seen = crypto_bytes_equal(row->hash, walk->head_hash, SDB_AUDIT_HASH_BYTES);
        if (!walk->is_head_seen) {
            walk->first_bad_id = row->id;
            return false;
        }
    }
    memcpy(walk->prev_hash, row->hash, SDB_AUDIT_HASH_BYTES);
    walk->expected_id = row->id + 1u;
    walk->entries++;
    return true;
}

static ErrCode audit_load_head(ServerDb *db, AuditWalk *walk) {
    uint8_t head[AUDIT_HEAD_BYTES];
    bool found = false;
    ErrCode err = sdb_meta_get(db, META_AUDIT_HEAD, head, sizeof(head), &found);
    if (err == ERR_OK && found) {
        walk->head_id = audit_get_u64(head);
        memcpy(walk->head_hash, head + 8u, SDB_AUDIT_HASH_BYTES);
    }
    return err;
}

ErrCode audit_verify(ServerDb *db, AuditVerifyReport *out_report) {
    if (db == NULL || out_report == NULL) {
        return ERR_INVALID_ARG;
    }
    memset(out_report, 0, sizeof(*out_report));
    AuditWalk walk = {.expected_id = 1u};
    ErrCode err = audit_load_head(db, &walk);
    uint64_t before = 0;
    while (err == ERR_OK && walk.first_bad_id == 0) {
        before = walk.entries;
        err = sdb_audit_visit_after(db, walk.expected_id - 1u, 512u, audit_verify_row, &walk);
        if (walk.entries == before) {
            break;  // No more rows (or the first one did not link).
        }
    }
    if (err == ERR_OK && walk.first_bad_id == 0 && walk.head_id != 0 && !walk.is_head_seen) {
        // The anchor names an entry that is no longer there: the log was cut.
        walk.first_bad_id = walk.head_id;
    }
    out_report->entries = walk.entries;
    out_report->first_bad_id = walk.first_bad_id;
    out_report->head_id = walk.head_id;
    if (err != ERR_OK) {
        return err;
    }
    return (walk.first_bad_id != 0) ? ERR_INTEGRITY : ERR_OK;
}

// ===========================================================================
// JSON Lines
// ===========================================================================

static void audit_write_json_string(FILE *out, StrSlice s) {
    fputc('"', out);
    for (size_t i = 0; i < s.len; i++) {
        unsigned char c = (unsigned char)s.ptr[i];
        if (c == '"' || c == '\\') {
            fputc('\\', out);
            fputc((int)c, out);
        } else if (c < 0x20u || c == 0x7Fu) {
            fprintf(out, "\\u%04x", (unsigned)c);
        } else {
            fputc((int)c, out);
        }
    }
    fputc('"', out);
}

static void audit_write_hex(FILE *out, const uint8_t *bytes, size_t len) {
    for (size_t i = 0; i < len; i++) {
        fprintf(out, "%02x", (unsigned)bytes[i]);
    }
}

typedef struct {
    FILE *out;
    uint64_t count;
    bool has_write_error;
} AuditJsonl;

static bool audit_jsonl_row(const SdbAuditRow *row, void *userdata) {
    AuditJsonl *ctx = userdata;
    StrSlice detail = audit_clean_detail(row->detail);
    fprintf(ctx->out, "{\"id\":%llu,\"at_ms\":%lld,\"actor_id\":%llu,\"action\":\"%s\",\"target\":\"%s\","
                      "\"target_id\":%llu,\"detail\":",
            (unsigned long long)row->id, (long long)row->at_ms, (unsigned long long)row->actor_id,
            audit_action_name(row->action), audit_target_name(row->target_kind),
            (unsigned long long)row->target_id);
    audit_write_json_string(ctx->out, detail);
    fputs(",\"prev_hash\":\"", ctx->out);
    audit_write_hex(ctx->out, row->prev_hash, SDB_AUDIT_HASH_BYTES);
    fputs("\",\"hash\":\"", ctx->out);
    audit_write_hex(ctx->out, row->hash, SDB_AUDIT_HASH_BYTES);
    fputs("\"}\n", ctx->out);
    ctx->count++;
    ctx->has_write_error = ferror(ctx->out) != 0;
    return !ctx->has_write_error;
}

ErrCode audit_write_jsonl(ServerDb *db, FILE *out, uint64_t after_id, uint64_t *out_count) {
    if (db == NULL || out == NULL) {
        return ERR_INVALID_ARG;
    }
    AuditJsonl ctx = {.out = out};
    uint64_t cursor = after_id;
    ErrCode err = ERR_OK;
    for (;;) {
        uint64_t before = ctx.count;
        err = sdb_audit_visit_after(db, cursor, 512u, audit_jsonl_row, &ctx);
        if (err != ERR_OK || ctx.has_write_error || ctx.count == before) {
            break;
        }
        cursor += ctx.count - before;  // Ids are dense (1, 2, 3, ...).
    }
    if (out_count != NULL) {
        *out_count = ctx.count;
    }
    if (err == ERR_OK && ctx.has_write_error) {
        err = ERR_IO;
    }
    return err;
}

const char *audit_action_name(uint16_t action) {
    static const char *const NAMES[] = {
        [AUDIT_OWNER_BOOTSTRAP] = "owner_bootstrap",
        [AUDIT_ROLE_CHANGED] = "role_changed",
        [AUDIT_USER_DEACTIVATED] = "user_deactivated",
        [AUDIT_USER_REACTIVATED] = "user_reactivated",
        [AUDIT_RESET_CODE_ISSUED] = "reset_code_issued",
        [AUDIT_SESSIONS_REVOKED] = "sessions_revoked",
        [AUDIT_CHANNEL_POSTING] = "channel_posting_policy",
        [AUDIT_CHANNEL_MANAGER] = "channel_manager",
        [AUDIT_CHANNEL_ARCHIVED] = "channel_archived",
        [AUDIT_CHANNEL_DELETED] = "channel_deleted",
        [AUDIT_EMOTE_DELETED] = "emote_deleted",
        [AUDIT_EMOTE_RENAMED] = "emote_renamed",
        [AUDIT_EMOJI_POLICY] = "emoji_policy",
        [AUDIT_RETENTION_SET] = "retention_set",
        [AUDIT_RETENTION_RUN] = "retention_run",
        [AUDIT_REPORT_FILED] = "report_filed",
        [AUDIT_REPORT_RESOLVED] = "report_resolved",
        [AUDIT_MESSAGE_REMOVED] = "message_removed",
        [AUDIT_USER_WARNED] = "user_warned",
        [AUDIT_USER_KICKED] = "user_kicked",
        [AUDIT_EXPORT] = "export",
        [AUDIT_QUOTA_SET] = "quota_set",
        [AUDIT_BARRIER_SET] = "barrier_set",
        [AUDIT_AUTHZ_DENIED] = "authorization_denied",
        [AUDIT_SSO_SIGN_IN] = "sso_sign_in",
        [AUDIT_SSO_PROVISIONED] = "sso_provisioned",
        [AUDIT_SCIM_CHANGE] = "scim_change",
    };
    if (action == 0 || action > AUDIT_ACTION_MAX || NAMES[action] == NULL) {
        return "unknown";
    }
    return NAMES[action];
}

const char *audit_target_name(uint8_t target_kind) {
    switch ((AuditTarget)target_kind) {
    case AUDIT_TARGET_NONE:      return "none";
    case AUDIT_TARGET_USER:      return "user";
    case AUDIT_TARGET_CHANNEL:   return "channel";
    case AUDIT_TARGET_EMOTE:     return "emote";
    case AUDIT_TARGET_REPORT:    return "report";
    case AUDIT_TARGET_GROUP:     return "group";
    case AUDIT_TARGET_WORKSPACE: return "workspace";
    case AUDIT_TARGET_MESSAGE:   return "message";
    }
    return "unknown";
}
