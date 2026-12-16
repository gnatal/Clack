// Part 21: workspace export from the Admin Console, plus the operator tools
// (--set-role, --audit-jsonl) that work on the database directly.
//
// An export is written to "<name>.zip.part" in the export directory and
// renamed into place only once complete, so a half-written archive is never
// mistaken for a finished one. The file name is built from the scope and
// time only: no user-controlled text reaches the filesystem.

#include <inttypes.h>
#include <string.h>
#include <time.h>

#include "core/log.h"
#include "export.h"
#include "hub_internal.h"
#include "platform/plat_fs.h"
#include "rbac.h"

static ErrCode hub_export_dir(const Hub *hub, char *out, size_t cap) {
    const char *dir = hub->config.export_dir;
    int n = 0;
    if (dir != NULL && dir[0] != '\0') {
        n = snprintf(out, cap, "%s", dir);
    } else if (hub->config.db_path[0] != ':') {
        n = snprintf(out, cap, "%s-exports", hub->config.db_path);
    } else {
        n = snprintf(out, cap, "%s/exports", hub->config.blob_dir);
    }
    if (n <= 0 || (size_t)n >= cap) {
        return ERR_BUFFER_TOO_SMALL;
    }
    if (!plat_path_exists(out) && plat_mkdir_private(out) != 0) {
        LOG_ERROR("export: cannot create the export directory");
        return ERR_IO;
    }
    return ERR_OK;
}

// "clack-export-workspace-20261216-093000.zip" or "...-user-42-...".
static ErrCode hub_export_file_name(uint64_t user_id, int64_t now_ms, char *out, size_t cap) {
    time_t secs = (time_t)(now_ms / 1000);
    struct tm utc = {0};
#if defined(_WIN32)
    bool is_ok = gmtime_s(&utc, &secs) == 0;
#else
    bool is_ok = gmtime_r(&secs, &utc) != NULL;
#endif
    char stamp[32] = "00000000-000000";
    if (is_ok && strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &utc) == 0) {
        return ERR_BUFFER_TOO_SMALL;
    }
    int n = (user_id == 0) ? snprintf(out, cap, "clack-export-workspace-%s.zip", stamp)
                           : snprintf(out, cap, "clack-export-user-%" PRIu64 "-%s.zip", user_id, stamp);
    return (n > 0 && (size_t)n < cap) ? ERR_OK : ERR_BUFFER_TOO_SMALL;
}

static ErrCode hub_export_write(Hub *hub, uint64_t user_id, const char *part_path, ExportReport *report) {
    FILE *out = plat_fopen(part_path, "wb");
    if (out == NULL) {
        return ERR_IO;
    }
    plat_chmod_private_file(part_path);
    ExportJob job = {
        .db = hub->db,
        .seglog = hub->seglog,
        .user_id = user_id,
        .now_ms = hub_wall_clock_ms(),
        .include_deleted = (hub->config.compliance_flags & PROTO_COMPLIANCE_LEGAL_HOLD) != 0,
    };
    ErrCode err = export_write_zip(&job, out, report);
    if (fclose(out) != 0 && err == ERR_OK) {
        err = ERR_IO;
    }
    out = NULL;
    return err;
}

ErrCode hub_export_run(Hub *hub, uint64_t user_id, char *out_name, size_t name_cap, uint64_t *out_bytes) {
    if (hub == NULL || out_name == NULL || name_cap == 0 || out_bytes == NULL) {
        return ERR_INVALID_ARG;
    }
    out_name[0] = '\0';
    char dir[HUB_MAX_PATH_BYTES];
    char name[96];
    char final_path[HUB_MAX_PATH_BYTES + 96];
    char part_path[HUB_MAX_PATH_BYTES + 112];
    ErrCode err = hub_export_dir(hub, dir, sizeof(dir));
    if (err == ERR_OK) {
        err = hub_export_file_name(user_id, hub_wall_clock_ms(), name, sizeof(name));
    }
    int n1 = snprintf(final_path, sizeof(final_path), "%s/%s", dir, name);
    int n2 = snprintf(part_path, sizeof(part_path), "%s/%s.part", dir, name);
    if (err == ERR_OK && (n1 <= 0 || (size_t)n1 >= sizeof(final_path) || n2 <= 0 || (size_t)n2 >= sizeof(part_path))) {
        err = ERR_BUFFER_TOO_SMALL;
    }
    ExportReport report = {0};
    if (err == ERR_OK) {
        err = hub_export_write(hub, user_id, part_path, &report);
    }
    if (err == ERR_OK && plat_rename(part_path, final_path) != 0) {
        err = ERR_IO;
    }
    if (err != ERR_OK) {
        plat_unlink(part_path);
        return err;
    }
    snprintf(out_name, name_cap, "%s", name);
    *out_bytes = report.bytes;
    LOG_INFO("export: %" PRIu64 " messages in %u conversations (%" PRIu64 " bytes)", report.messages,
             report.conversations, report.bytes);
    return ERR_OK;
}

// ===========================================================================
// Operator tools
// ===========================================================================

static ErrCode hub_offline_set_role(ServerDb *db, uint64_t user_id, ProtoRole role) {
    bool found = false;
    uint8_t old_role = 0;
    bool is_disabled = false;
    ErrCode err = sdb_get_user_role(db, user_id, &found, &old_role, &is_disabled);
    if (err != ERR_OK) {
        return err;
    }
    if (!found) {
        return ERR_NOT_FOUND;
    }
    err = sdb_begin(db);
    if (err != ERR_OK) {
        return err;
    }
    err = sdb_set_user_role(db, user_id, (uint8_t)role);
    char detail[48];
    snprintf(detail, sizeof(detail), "%s->%s (operator)", rbac_role_name((ProtoRole)old_role), rbac_role_name(role));
    AuditEntry entry = {
        .actor_id = 0,
        .action = AUDIT_ROLE_CHANGED,
        .target_kind = AUDIT_TARGET_USER,
        .target_id = user_id,
        .detail = str_from_cstr(detail),
    };
    if (err == ERR_OK) {
        err = audit_append(db, hub_wall_clock_ms(), &entry, NULL);
    }
    if (err == ERR_OK) {
        return sdb_commit(db);
    }
    sdb_rollback(db);
    return err;
}

ErrCode hub_set_role_offline(const char *db_path, StrSlice user_name, ProtoRole role) {
    bool is_settable = role == PROTO_ROLE_MEMBER || role == PROTO_ROLE_ADMIN || role == PROTO_ROLE_OWNER;
    if (db_path == NULL || !is_settable || !proto_user_name_is_valid(user_name)) {
        return ERR_INVALID_ARG;
    }
    ServerDb *db = NULL;
    ErrCode err = sdb_open(db_path, &db);
    bool found = false;
    uint64_t user_id = 0;
    if (err == ERR_OK) {
        err = sdb_find_user_id(db, user_name, &found, &user_id);
    }
    if (err == ERR_OK) {
        err = found ? hub_offline_set_role(db, user_id, role) : ERR_NOT_FOUND;
    }
    sdb_close(&db);
    return err;
}

ErrCode hub_audit_export(const char *db_path, FILE *out, uint64_t *out_entries) {
    if (db_path == NULL) {
        return ERR_INVALID_ARG;
    }
    ServerDb *db = NULL;
    ErrCode err = sdb_open(db_path, &db);
    AuditVerifyReport report = {0};
    if (err == ERR_OK) {
        err = audit_verify(db, &report);
        if (err == ERR_INTEGRITY) {
            LOG_ERROR("audit log: chain broken at entry %" PRIu64, report.first_bad_id);
        }
    }
    uint64_t written = 0;
    if (err == ERR_OK && out != NULL) {
        err = audit_write_jsonl(db, out, 0, &written);
    }
    if (err == ERR_OK && out_entries != NULL) {
        *out_entries = report.entries;
    }
    sdb_close(&db);
    return err;
}

// ===========================================================================
// Offline export (clack_export / clack_server --export): run with the hub
// stopped, since opening the segment log may trim a torn tail.
// ===========================================================================

static ErrCode hub_offline_user_id(ServerDb *db, const char *user_name, uint64_t *out_id) {
    *out_id = 0;
    if (user_name == NULL) {
        return ERR_OK;
    }
    if (!proto_user_name_is_valid(str_from_cstr(user_name))) {
        return ERR_INVALID_ARG;
    }
    bool found = false;
    ErrCode err = sdb_find_user_id(db, str_from_cstr(user_name), &found, out_id);
    return (err == ERR_OK && !found) ? ERR_NOT_FOUND : err;
}

ErrCode hub_export_offline(const char *db_path, const char *seg_dir, const char *user_name, const char *out_path,
                           uint64_t *out_messages, uint64_t *out_bytes) {
    if (db_path == NULL || seg_dir == NULL || out_path == NULL) {
        return ERR_INVALID_ARG;
    }
    ServerDb *db = NULL;
    SegmentLog *seglog = NULL;
    ExportReport report = {0};
    uint64_t user_id = 0;
    SegLogConfig scfg = {.dir = seg_dir};
    ErrCode err = sdb_open(db_path, &db);
    if (err == ERR_OK) {
        err = hub_offline_user_id(db, user_name, &user_id);
    }
    if (err == ERR_OK) {
        err = seglog_open(&scfg, NULL, NULL, &seglog);
    }
    FILE *out = (err == ERR_OK) ? plat_fopen(out_path, "wb") : NULL;
    if (err == ERR_OK && out == NULL) {
        err = ERR_IO;
    }
    if (err == ERR_OK) {
        plat_chmod_private_file(out_path);
        ExportJob job = {.db = db, .seglog = seglog, .user_id = user_id, .now_ms = hub_wall_clock_ms()};
        err = export_write_zip(&job, out, &report);
        if (fclose(out) != 0 && err == ERR_OK) {
            err = ERR_IO;
        }
        out = NULL;
    }
    seglog_close(&seglog);
    sdb_close(&db);
    if (err == ERR_OK) {
        *out_messages = report.messages;
        *out_bytes = report.bytes;
    }
    return err;
}

ErrCode hub_export_verify_file(const char *path, uint64_t *out_messages, uint32_t *out_files) {
    if (path == NULL) {
        return ERR_INVALID_ARG;
    }
    FILE *in = plat_fopen(path, "rb");
    if (in == NULL) {
        return ERR_IO;
    }
    ExportReport report = {0};
    ErrCode err = export_verify_zip(in, &report);
    fclose(in);
    in = NULL;
    if (err == ERR_OK) {
        *out_messages = report.messages;
        *out_files = report.files;
    }
    return err;
}
