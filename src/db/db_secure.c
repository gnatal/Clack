#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/log.h"
#include "db/db.h"
#include "db/db_internal.h"

// Opening the local cache encrypted at rest (Part 10). See crypt_vfs.h for
// the on-disk format and documentation/sender_keys.md for the threat model.

#define DB_SECURE_TMP_SUFFIX ".enc-tmp"
#define DB_SECURE_MAX_PATH   4096u

static const char DB_SQLITE_MAGIC[16] = "SQLite format 3";

// A pre-Part-10 file starts with the plaintext SQLite header; an encrypted
// one starts with ciphertext. Missing or empty files are neither.
static bool db_secure_is_plaintext(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }
    char header[sizeof(DB_SQLITE_MAGIC)] = {0};
    size_t got = fread(header, 1, sizeof(header), file);
    fclose(file);
    return got == sizeof(header) && memcmp(header, DB_SQLITE_MAGIC, sizeof(header)) == 0;
}

static bool db_secure_uri_char_is_plain(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' ||
           c == '.' || c == '_' || c == '-' || c == '~';
}

// "file:<percent-encoded path>?vfs=<name>". Heap-owned; NULL on failure.
// Every byte outside a small safe set is escaped, so '?', '#' or '%' in a
// path can never be read as URI syntax.
static char *db_secure_make_uri(const char *path, const char *vfs_name) {
    static const char hex[] = "0123456789ABCDEF";
    size_t path_len = strnlen(path, DB_SECURE_MAX_PATH + 1u);
    size_t name_len = strlen(vfs_name);
    if (path_len > DB_SECURE_MAX_PATH || name_len > 128u) {
        return NULL;
    }
    size_t cap = 5u + 3u * path_len + 5u + name_len + 1u;
    char *uri = malloc(cap);
    if (uri == NULL) {
        return NULL;
    }
    size_t at = 0;
    memcpy(uri, "file:", 5u);
    at += 5u;
    for (size_t i = 0; i < path_len; i++) {
        char c = path[i];
        if (db_secure_uri_char_is_plain(c)) {
            uri[at++] = c;
            continue;
        }
        uint8_t byte = (uint8_t)c;
        uri[at++] = '%';
        uri[at++] = hex[byte >> 4];
        uri[at++] = hex[byte & 0x0Fu];
    }
    snprintf(uri + at, cap - at, "?vfs=%s", vfs_name);
    return uri;
}

static bool db_secure_suffixed(char *out, size_t cap, const char *path, const char *suffix) {
    int n = snprintf(out, cap, "%s%s", path, suffix);
    return n > 0 && (size_t)n < cap;
}

static void db_secure_unlink_quietly(const char *path) {
    if (unlink(path) != 0 && errno != ENOENT) {
        LOG_WARN("could not remove a stale database file");
    }
}

// Copies the plaintext file into the encrypted format with VACUUM INTO,
// whose destination is opened through our VFS. SQLite builds the copy with
// the source's page size and the reserve requested below.
static ErrCode db_secure_copy_encrypted(const char *path, const char *uri) {
    sqlite3 *src = NULL;
    sqlite3_stmt *stmt = NULL;
    ErrCode err = ERR_DB;
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_URI | SQLITE_OPEN_NOMUTEX;
    if (sqlite3_open_v2(path, &src, flags, NULL) != SQLITE_OK) {
        goto cleanup;
    }
    int reserve = (int)DB_CIPHER_RESERVE_BYTES;
    if (sqlite3_exec(src, "PRAGMA temp_store = MEMORY;", NULL, NULL, NULL) != SQLITE_OK ||
        sqlite3_file_control(src, "main", SQLITE_FCNTL_RESERVE_BYTES, &reserve) != SQLITE_OK ||
        sqlite3_prepare_v2(src, "VACUUM INTO ?1;", -1, &stmt, NULL) != SQLITE_OK ||
        sqlite3_bind_text(stmt, 1, uri, -1, SQLITE_TRANSIENT) != SQLITE_OK) {
        goto cleanup;
    }
    if (sqlite3_step(stmt) != SQLITE_DONE) {
        LOG_ERROR("database encryption failed: %s", sqlite3_errmsg(src));
        goto cleanup;
    }
    err = ERR_OK;

cleanup:
    sqlite3_finalize(stmt);
    sqlite3_close(src);  // Checkpoints and removes the plaintext -wal.
    return err;
}

// Replaces a legacy plaintext file with an encrypted copy. On failure the
// original is left untouched. The old plaintext blocks are unlinked, not
// shredded: SSD wear levelling makes in-place overwrites meaningless.
static ErrCode db_secure_migrate(const char *path, const CryptVfs *vfs) {
    char tmp[DB_SECURE_MAX_PATH + 32u];
    char wal[DB_SECURE_MAX_PATH + 32u];
    char shm[DB_SECURE_MAX_PATH + 32u];
    if (!db_secure_suffixed(tmp, sizeof(tmp), path, DB_SECURE_TMP_SUFFIX) ||
        !db_secure_suffixed(wal, sizeof(wal), path, "-wal") || !db_secure_suffixed(shm, sizeof(shm), path, "-shm")) {
        return ERR_INVALID_ARG;
    }
    char *uri = db_secure_make_uri(tmp, crypt_vfs_name(vfs));
    if (uri == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    db_secure_unlink_quietly(tmp);  // VACUUM INTO needs a fresh target.
    ErrCode err = db_secure_copy_encrypted(path, uri);
    free(uri);
    uri = NULL;
    if (err == ERR_OK) {
        chmod(tmp, S_IRUSR | S_IWUSR);
        db_secure_unlink_quietly(wal);
        db_secure_unlink_quietly(shm);
        err = (rename(tmp, path) == 0) ? ERR_OK : ERR_IO;
    }
    if (err != ERR_OK) {
        db_secure_unlink_quietly(tmp);
        return err;
    }
    LOG_INFO("local cache migrated to encrypted storage");
    return ERR_OK;
}

// Must run before anything writes page 1: the page size and reserve are
// fixed when the file is created. On an existing file both are no-ops (and
// page 1 is checked by the VFS on every read).
static ErrCode db_secure_set_layout(DbContext *db) {
    ErrCode err = db_exec(db, "PRAGMA page_size = 4096;");
    int reserve = (int)DB_CIPHER_RESERVE_BYTES;
    if (err == ERR_OK &&
        sqlite3_file_control(db->handle, "main", SQLITE_FCNTL_RESERVE_BYTES, &reserve) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err == ERR_OK) {
        // Sort spills and temp tables stay in memory (the VFS also serves
        // any temp file from the heap, as a second line of defence).
        err = db_exec(db, "PRAGMA temp_store = MEMORY;");
    }
    return err;
}

static ErrCode db_secure_check_page_size(DbContext *db) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db->handle, "PRAGMA page_size;", -1, &stmt, NULL) != SQLITE_OK) {
        return ERR_DB;
    }
    ErrCode err = ERR_DB;
    if (sqlite3_step(stmt) == SQLITE_ROW && sqlite3_column_int(stmt, 0) == (int)DB_CIPHER_PAGE_BYTES) {
        err = ERR_OK;
    }
    sqlite3_finalize(stmt);
    return err;
}

static ErrCode db_secure_open_handle(DbContext *db, const char *path) {
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX;
    if (sqlite3_open_v2(path, &db->handle, flags, crypt_vfs_name(db->vfs)) != SQLITE_OK) {
        // The VFS reports an undecryptable page 1 as "not a database".
        bool is_wrong_key = sqlite3_errcode(db->handle) == SQLITE_NOTADB;
        LOG_WARN("could not open encrypted database: %s", sqlite3_errmsg(db->handle));
        return is_wrong_key ? ERR_CRYPTO : ERR_DB;
    }
    chmod(path, S_IRUSR | S_IWUSR);  // Defence in depth on top of encryption.
    ErrCode err = db_secure_set_layout(db);
    if (err == ERR_OK) {
        err = db_configure(db);  // First read of page 1: a wrong key fails here.
    }
    if (err == ERR_OK) {
        err = db_migrate(db);
    }
    if (err == ERR_OK) {
        err = db_secure_check_page_size(db);
    }
    if (err == ERR_OK) {
        err = db_prepare_statements(db);
    }
    if (err != ERR_OK && sqlite3_errcode(db->handle) == SQLITE_NOTADB) {
        err = ERR_CRYPTO;
    }
    return err;
}

ErrCode db_open_encrypted(const char *path, const DbCipher *cipher, DbContext **out_db) {
    if (path == NULL || path[0] == '\0' || path[0] == ':' || cipher == NULL || out_db == NULL) {
        return ERR_INVALID_ARG;
    }
    DbContext *db = calloc(1, sizeof(*db));
    if (db == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = crypt_vfs_create(cipher, &db->vfs);
    if (err == ERR_OK && db_secure_is_plaintext(path)) {
        err = db_secure_migrate(path, db->vfs);
    }
    if (err == ERR_OK) {
        err = db_secure_open_handle(db, path);
    }
    if (err != ERR_OK) {
        db_close(&db);
        return err;
    }
    *out_db = db;
    return ERR_OK;
}

ErrCode db_delete_files(const char *path) {
    if (path == NULL || path[0] == '\0' || path[0] == ':') {
        return ERR_INVALID_ARG;
    }
    char wal[DB_SECURE_MAX_PATH + 32u];
    char shm[DB_SECURE_MAX_PATH + 32u];
    if (!db_secure_suffixed(wal, sizeof(wal), path, "-wal") || !db_secure_suffixed(shm, sizeof(shm), path, "-shm")) {
        return ERR_INVALID_ARG;
    }
    db_secure_unlink_quietly(path);
    db_secure_unlink_quietly(wal);
    db_secure_unlink_quietly(shm);
    return ERR_OK;
}
