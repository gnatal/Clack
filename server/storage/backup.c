#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "core/attachment.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "hub/hub.h"
#include "platform/plat_fs.h"
#include "storage/server_db.h"

#define BACKUP_DB_NAME        "clack-server.db"
#define BACKUP_BLOB_DIR       "blobs"
#define BACKUP_SEG_DIR        "segments"
#define BACKUP_MANIFEST       "MANIFEST"
#define BACKUP_MANIFEST_MAGIC "clack-backup v1"
#define BACKUP_SEG_NAME_LEN   32u
#define BACKUP_MAX_LINE       512u
#define BACKUP_COPY_CHUNK     (64u * 1024u)

typedef enum {
    BACKUP_KIND_DB,
    BACKUP_KIND_BLOB,
    BACKUP_KIND_SEGMENT,
} BackupKind;

static bool backup_is_hex(const char *s, size_t len) {
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

static bool backup_is_blob_name(const char *name) {
    return strlen(name) == ATTACH_HEX_CHARS && backup_is_hex(name, ATTACH_HEX_CHARS);
}

static bool backup_is_segment_name(const char *name) {
    return strlen(name) == BACKUP_SEG_NAME_LEN && memcmp(name, "ch-", 3) == 0 && backup_is_hex(name + 3, 16) &&
           name[19] == '-' && backup_is_hex(name + 20, 8) && memcmp(name + 28, ".seg", 4) == 0;
}

static ErrCode backup_join(char out[HUB_MAX_PATH_BYTES], const char *dir, const char *name) {
    int n = snprintf(out, HUB_MAX_PATH_BYTES, "%s/%s", dir, name);
    return (n > 0 && (size_t)n < HUB_MAX_PATH_BYTES) ? ERR_OK : ERR_BUFFER_TOO_SMALL;
}

static ErrCode backup_make_empty_dir(const char *dir) {
    if (plat_mkdir_private(dir) == 0) {
        return ERR_OK;
    }
    if (errno != EEXIST) {
        return ERR_IO;
    }
    PlatDir *d = NULL;
    if (plat_dir_open(dir, &d) != ERR_OK) {
        return ERR_IO;
    }
    ErrCode err = (plat_dir_next(d) != NULL) ? ERR_INVALID_ARG : ERR_OK;
    plat_dir_close(&d);
    return err;
}

typedef struct {
    uint8_t sha256[CRYPTO_SHA256_BYTES];
    uint64_t bytes;
} FileDigest;

static ErrCode backup_write_all(int fd, const uint8_t *buf, size_t len) {
    size_t done = 0;
    while (done < len) {
        ssize_t n = plat_write(fd, buf + done, len - done);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return ERR_IO;
        }
        done += (size_t)n;
    }
    return ERR_OK;
}

static ErrCode backup_stream(int src_fd, int dst_fd, FileDigest *out) {
    PlatStat st = {0};
    if (plat_fstat(src_fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
        return ERR_IO;
    }
    CryptoSha256 *sha = NULL;
    ErrCode err = crypto_sha256_create(&sha);
    if (err != ERR_OK) {
        return err;
    }
    static uint8_t buf[BACKUP_COPY_CHUNK];
    uint64_t remaining = (uint64_t)st.st_size;
    uint64_t total = 0;
    while (remaining > 0 && err == ERR_OK) {
        size_t want = (remaining < sizeof(buf)) ? (size_t)remaining : sizeof(buf);
        ssize_t n = plat_read(src_fd, buf, want);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            err = ERR_IO;
            break;
        }
        crypto_sha256_update(sha, bytes_make(buf, (size_t)n));
        if (dst_fd >= 0) {
            err = backup_write_all(dst_fd, buf, (size_t)n);
        }
        remaining -= (uint64_t)n;
        total += (uint64_t)n;
    }
    crypto_sha256_final(sha, out->sha256);
    crypto_sha256_destroy(&sha);
    out->bytes = total;
    return err;
}

static ErrCode backup_hash_file(const char *path, FileDigest *out) {
    int fd = plat_open(path, O_RDONLY | PLAT_O_CLOEXEC | PLAT_O_NOFOLLOW, 0);
    if (fd < 0) {
        return ERR_IO;
    }
    ErrCode err = backup_stream(fd, -1, out);
    plat_close(fd);
    return err;
}

static ErrCode backup_copy_file(const char *src, const char *dst, FileDigest *out) {
    int in = plat_open(src, O_RDONLY | PLAT_O_CLOEXEC | PLAT_O_NOFOLLOW, 0);
    if (in < 0) {
        return ERR_IO;
    }
    int outfd = plat_open(dst, O_WRONLY | O_CREAT | O_EXCL | PLAT_O_CLOEXEC | PLAT_O_NOFOLLOW,
                          PLAT_MODE_PRIVATE_FILE);
    if (outfd < 0) {
        plat_close(in);
        return ERR_IO;
    }
    ErrCode err = backup_stream(in, outfd, out);
    if (err == ERR_OK && plat_fsync(outfd) != 0) {
        err = ERR_IO;
    }
    plat_close(outfd);
    plat_close(in);
    return err;
}

static ErrCode backup_manifest_add(FILE *manifest, const char *rel_path, const FileDigest *d) {
    char hex[ATTACH_HEX_CHARS + 1];
    attachment_hex(d->sha256, hex);
    int n = fprintf(manifest, "%s %llu %s\n", hex, (unsigned long long)d->bytes, rel_path);
    return (n > 0) ? ERR_OK : ERR_IO;
}

static void backup_tally(HubBackupReport *r, BackupKind kind, uint64_t bytes) {
    switch (kind) {
    case BACKUP_KIND_DB: r->db_bytes = bytes; break;
    case BACKUP_KIND_BLOB:
        r->blob_files++;
        r->blob_bytes += bytes;
        break;
    case BACKUP_KIND_SEGMENT:
        r->segment_files++;
        r->segment_bytes += bytes;
        break;
    }
}

typedef struct {
    FILE *manifest;
    const char *out_dir;
    HubBackupReport *report;
} BackupRun;

static ErrCode backup_one(BackupRun *run, BackupKind kind, const char *src_dir, const char *sub, const char *name) {
    char src[HUB_MAX_PATH_BYTES];
    char rel[HUB_MAX_PATH_BYTES];
    char dst[HUB_MAX_PATH_BYTES];
    ErrCode err = backup_join(src, src_dir, name);
    if (err == ERR_OK) {
        err = backup_join(rel, sub, name);
    }
    if (err == ERR_OK) {
        err = backup_join(dst, run->out_dir, rel);
    }
    FileDigest d = {0};
    if (err == ERR_OK) {
        err = backup_copy_file(src, dst, &d);
    }
    if (err == ERR_OK && kind == BACKUP_KIND_BLOB) {
        char hex[ATTACH_HEX_CHARS + 1];
        attachment_hex(d.sha256, hex);
        if (strcmp(hex, name) != 0) {
            LOG_WARN("backup: blob %.16s... does not match its digest; skipped", name);
            plat_unlink(dst);
            return ERR_OK;
        }
    }
    if (err == ERR_OK) {
        err = backup_manifest_add(run->manifest, rel, &d);
    }
    if (err == ERR_OK) {
        backup_tally(run->report, kind, d.bytes);
    }
    return err;
}

static ErrCode backup_dir(BackupRun *run, BackupKind kind, const char *src_dir, const char *sub) {
    char dst_dir[HUB_MAX_PATH_BYTES];
    ErrCode err = backup_join(dst_dir, run->out_dir, sub);
    if (err != ERR_OK || plat_mkdir_private(dst_dir) != 0) {
        return (err != ERR_OK) ? err : ERR_IO;
    }
    PlatDir *d = NULL;
    if (plat_dir_open(src_dir, &d) != ERR_OK) {
        return plat_path_exists(src_dir) ? ERR_IO : ERR_OK;
    }
    const char *name = NULL;
    while (err == ERR_OK && (name = plat_dir_next(d)) != NULL) {
        bool wanted = (kind == BACKUP_KIND_BLOB) ? backup_is_blob_name(name) : backup_is_segment_name(name);
        if (wanted) {
            err = backup_one(run, kind, src_dir, sub, name);
        }
    }
    plat_dir_close(&d);
    return err;
}

static ErrCode backup_database(BackupRun *run, const char *db_path) {
    char dst[HUB_MAX_PATH_BYTES];
    ErrCode err = backup_join(dst, run->out_dir, BACKUP_DB_NAME);
    ServerDb *db = NULL;
    if (err == ERR_OK) {
        err = sdb_open(db_path, &db);
    }
    if (err == ERR_OK) {
        err = sdb_backup_to(db, dst);
    }
    sdb_close(&db);
    FileDigest d = {0};
    if (err == ERR_OK) {
        err = backup_hash_file(dst, &d);
    }
    if (err == ERR_OK) {
        err = backup_manifest_add(run->manifest, BACKUP_DB_NAME, &d);
    }
    if (err == ERR_OK) {
        backup_tally(run->report, BACKUP_KIND_DB, d.bytes);
    }
    return err;
}

static ErrCode backup_default_seg_dir(const char *db_path, char out[HUB_MAX_PATH_BYTES]) {
    int n = snprintf(out, HUB_MAX_PATH_BYTES, "%s-segments", db_path);
    return (n > 0 && (size_t)n < HUB_MAX_PATH_BYTES) ? ERR_OK : ERR_BUFFER_TOO_SMALL;
}

static ErrCode backup_finish_manifest(FILE **manifest, const char *tmp_path, const char *out_dir) {
    ErrCode err = (fflush(*manifest) == 0 && plat_fsync(fileno(*manifest)) == 0) ? ERR_OK : ERR_IO;
    if (fclose(*manifest) != 0) {
        err = ERR_IO;
    }
    *manifest = NULL;
    char final_path[HUB_MAX_PATH_BYTES];
    if (err == ERR_OK) {
        err = backup_join(final_path, out_dir, BACKUP_MANIFEST);
    }
    if (err == ERR_OK && plat_rename(tmp_path, final_path) != 0) {
        err = ERR_IO;
    }
    return err;
}

static bool backup_reports_match(const HubBackupReport *a, const HubBackupReport *b) {
    return a->db_bytes == b->db_bytes && a->segment_files == b->segment_files &&
           a->segment_bytes == b->segment_bytes && a->blob_files == b->blob_files && a->blob_bytes == b->blob_bytes;
}

static void backup_record_timestamp(const char *db_path) {
    time_t now = time(NULL);
    if (now <= 0) {
        return;
    }
    ServerDb *db = NULL;
    if (sdb_open(db_path, &db) != ERR_OK) {
        LOG_WARN("backup: could not open database to record last backup timestamp");
        return;
    }
    uint64_t ts = (uint64_t)now;
    uint8_t buf[8];
    for (size_t i = 0; i < 8u; i++) {
        buf[i] = (uint8_t)(ts >> (56u - 8u * i));
    }
    if (sdb_meta_set(db, "last_backup_at_s", bytes_make(buf, sizeof(buf))) != ERR_OK) {
        LOG_WARN("backup: could not record last backup timestamp");
    }
    sdb_close(&db);
}

ErrCode hub_backup(const char *db_path, const char *blob_dir, const char *seg_dir, const char *out_dir,
                   HubBackupReport *out_report) {
    if (db_path == NULL || db_path[0] == ':' || blob_dir == NULL || out_dir == NULL || out_report == NULL) {
        return ERR_INVALID_ARG;
    }
    HubBackupReport report = {0};
    char derived_seg[HUB_MAX_PATH_BYTES];
    char tmp_manifest[HUB_MAX_PATH_BYTES];
    ErrCode err = ERR_OK;
    if (seg_dir == NULL || seg_dir[0] == '\0') {
        err = backup_default_seg_dir(db_path, derived_seg);
        seg_dir = derived_seg;
    }
    if (err == ERR_OK) {
        err = backup_make_empty_dir(out_dir);
    }
    if (err == ERR_OK) {
        err = backup_join(tmp_manifest, out_dir, BACKUP_MANIFEST ".tmp");
    }
    if (err != ERR_OK) {
        return err;
    }
    BackupRun run = {.manifest = plat_fopen(tmp_manifest, "wx"), .out_dir = out_dir, .report = &report};
    if (run.manifest == NULL) {
        return ERR_IO;
    }
    err = (fprintf(run.manifest, "%s\n", BACKUP_MANIFEST_MAGIC) > 0) ? ERR_OK : ERR_IO;
    if (err == ERR_OK) {
        err = backup_database(&run, db_path);
    }
    if (err == ERR_OK) {
        err = backup_dir(&run, BACKUP_KIND_BLOB, blob_dir, BACKUP_BLOB_DIR);
    }
    if (err == ERR_OK) {
        err = backup_dir(&run, BACKUP_KIND_SEGMENT, seg_dir, BACKUP_SEG_DIR);
    }
    ErrCode close_err = backup_finish_manifest(&run.manifest, tmp_manifest, out_dir);
    err = (err == ERR_OK) ? close_err : err;
    HubBackupReport verified = {0};
    if (err == ERR_OK) {
        err = hub_verify_backup(out_dir, &verified);
    }
    if (err == ERR_OK && !backup_reports_match(&verified, &report)) {
        err = ERR_IO;
    }
    if (err == ERR_OK) {
        backup_record_timestamp(db_path);
    }
    *out_report = report;
    return err;
}

static bool backup_parse_line(char *line, char **out_hex, uint64_t *out_bytes, char **out_path, BackupKind *kind) {
    size_t len = strlen(line);
    if (len == 0 || line[len - 1] != '\n') {
        return false;
    }
    line[len - 1] = '\0';
    if (len < ATTACH_HEX_CHARS + 4u || !backup_is_hex(line, ATTACH_HEX_CHARS) || line[ATTACH_HEX_CHARS] != ' ') {
        return false;
    }
    line[ATTACH_HEX_CHARS] = '\0';
    char *p = line + ATTACH_HEX_CHARS + 1;
    uint64_t bytes = 0;
    size_t digits = 0;
    while (*p >= '0' && *p <= '9' && digits < 19u) {
        bytes = bytes * 10u + (uint64_t)(*p - '0');
        p++;
        digits++;
    }
    if (digits == 0 || *p != ' ') {
        return false;
    }
    p++;
    if (strcmp(p, BACKUP_DB_NAME) == 0) {
        *kind = BACKUP_KIND_DB;
    } else if (strncmp(p, BACKUP_BLOB_DIR "/", 6) == 0 && backup_is_blob_name(p + 6)) {
        *kind = BACKUP_KIND_BLOB;
    } else if (strncmp(p, BACKUP_SEG_DIR "/", 9) == 0 && backup_is_segment_name(p + 9)) {
        *kind = BACKUP_KIND_SEGMENT;
    } else {
        return false;
    }
    *out_hex = line;
    *out_bytes = bytes;
    *out_path = p;
    return true;
}

static ErrCode backup_verify_entry(const char *dir, char *line, HubBackupReport *report) {
    char *hex = NULL;
    char *rel = NULL;
    uint64_t bytes = 0;
    BackupKind kind = BACKUP_KIND_DB;
    if (!backup_parse_line(line, &hex, &bytes, &rel, &kind)) {
        return ERR_IO;
    }
    char path[HUB_MAX_PATH_BYTES];
    FileDigest d = {0};
    ErrCode err = backup_join(path, dir, rel);
    if (err == ERR_OK) {
        err = backup_hash_file(path, &d);
    }
    char actual[ATTACH_HEX_CHARS + 1];
    attachment_hex(d.sha256, actual);
    if (err == ERR_OK && (d.bytes != bytes || strcmp(actual, hex) != 0)) {
        LOG_ERROR("backup verify: %s does not match MANIFEST", rel);
        err = ERR_IO;
    }
    if (err == ERR_OK && kind == BACKUP_KIND_DB) {
        err = (report->db_bytes == 0) ? sdb_check_integrity(path) : ERR_IO;
    }
    if (err == ERR_OK) {
        backup_tally(report, kind, bytes);
    }
    return err;
}

ErrCode hub_verify_backup(const char *backup_dir, HubBackupReport *out_report) {
    if (backup_dir == NULL || out_report == NULL) {
        return ERR_INVALID_ARG;
    }
    char path[HUB_MAX_PATH_BYTES];
    ErrCode err = backup_join(path, backup_dir, BACKUP_MANIFEST);
    FILE *f = (err == ERR_OK) ? plat_fopen(path, "r") : NULL;
    if (f == NULL) {
        return ERR_IO;
    }
    HubBackupReport report = {0};
    char line[BACKUP_MAX_LINE];
    bool has_magic = fgets(line, sizeof(line), f) != NULL && strcmp(line, BACKUP_MANIFEST_MAGIC "\n") == 0;
    err = has_magic ? ERR_OK : ERR_IO;
    while (err == ERR_OK && fgets(line, sizeof(line), f) != NULL) {
        err = backup_verify_entry(backup_dir, line, &report);
    }
    if (err == ERR_OK && (ferror(f) || report.db_bytes == 0)) {
        err = ERR_IO;
    }
    fclose(f);
    *out_report = report;
    return err;
}
