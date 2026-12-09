#include "db/crypt_vfs.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Why a VFS shim and not SQLCipher / SEE: neither ships with the platform
// SQLite we link, and the shim keeps crypto out of db/ (see crypt_vfs.h).
//
// Invariants this file relies on:
//   * Pages are DB_CIPHER_PAGE_BYTES and SQLite leaves the reserved tail
//     alone, so sealing a page never changes the bytes SQLite cares about.
//   * Reads hand SQLite the reserved tail as zeros. Pages SQLite creates are
//     zero-filled too, so the WAL checksums SQLite computes over a page match
//     what it recomputes after a decrypting read.
//   * We advertise SQLITE_IOCAP_POWERSAFE_OVERWRITE: the pager then pads
//     journal headers to 512 bytes and never pads WAL frames, so offsets
//     alone identify page images unambiguously.
//   * io_methods version 2: no xFetch, so SQLite never memory-maps the
//     ciphertext and reads every page through crypt_*_read.

#define CRYPT_PAGE        ((sqlite3_int64)DB_CIPHER_PAGE_BYTES)
#define CRYPT_WAL_HDR     ((sqlite3_int64)32)
#define CRYPT_FRAME_HDR   ((sqlite3_int64)24)
#define CRYPT_FRAME       (CRYPT_FRAME_HDR + CRYPT_PAGE)
#define CRYPT_AAD_BYTES   9u
#define CRYPT_MEM_MAX     ((sqlite3_int64)512 * 1024 * 1024)  // Heap temp-file cap.
#define CRYPT_NAME_BYTES  64u

typedef enum {
    CRYPT_KIND_MAIN = 'D',
    CRYPT_KIND_WAL = 'W',
    CRYPT_KIND_JOURNAL = 'J',
} CryptKind;

struct CryptVfs {
    sqlite3_vfs base;  // First member: SQLite hands us &base.
    sqlite3_vfs *real;
    DbCipher cipher;
    char name[CRYPT_NAME_BYTES];
    bool is_registered;
};

typedef struct {
    sqlite3_file base;  // First member: SQLite hands us &base.
    CryptVfs *vfs;
    CryptKind kind;
    sqlite3_file *real;  // The underlying VFS's file, stored right after us.
    uint8_t page[DB_CIPHER_PAGE_BYTES];    // Decrypted page being patched.
    uint8_t sealed[DB_CIPHER_PAGE_BYTES];  // Ciphertext on its way out.
} CryptFile;

// Temp databases, temp journals and sort spills: heap only, never on disk.
typedef struct {
    sqlite3_file base;
    uint8_t *data;
    sqlite3_int64 size;
    sqlite3_int64 cap;
} MemFile;

// Where the underlying file lives inside the block SQLite allocates for us.
#define CRYPT_REAL_OFFSET ((sizeof(CryptFile) + 15u) & ~(size_t)15u)

// ===========================================================================
// Page sealing
// ===========================================================================

static bool crypt_is_zero(const uint8_t *bytes, size_t len) {
    uint8_t acc = 0;
    for (size_t i = 0; i < len; i++) {
        acc |= bytes[i];
    }
    return acc == 0;
}

// Binds a page to its file and position: a page copied or moved elsewhere
// fails to open.
static void crypt_aad(CryptKind kind, sqlite3_int64 offset, uint8_t out[CRYPT_AAD_BYTES]) {
    uint64_t value = (uint64_t)offset;
    out[0] = (uint8_t)kind;
    for (size_t i = 0; i < 8u; i++) {
        out[1u + i] = (uint8_t)(value >> (8u * i));
    }
}

// An all-zero page is a hole (file extended, never written): it reads as
// zeros. Everything we write is ciphertext, which is never all zeros.
static bool crypt_open_page(const CryptFile *file, sqlite3_int64 offset, uint8_t *page) {
    if (crypt_is_zero(page, DB_CIPHER_PAGE_BYTES)) {
        return true;
    }
    uint8_t aad[CRYPT_AAD_BYTES];
    crypt_aad(file->kind, offset, aad);
    const DbCipher *cipher = &file->vfs->cipher;
    return cipher->open(cipher->ctx, aad, sizeof(aad), page, DB_CIPHER_PAGE_BYTES);
}

static int crypt_write_page(CryptFile *file, const void *plain, sqlite3_int64 offset) {
    uint8_t aad[CRYPT_AAD_BYTES];
    crypt_aad(file->kind, offset, aad);
    memcpy(file->sealed, plain, DB_CIPHER_PAGE_BYTES);
    const DbCipher *cipher = &file->vfs->cipher;
    if (!cipher->seal(cipher->ctx, aad, sizeof(aad), file->sealed, DB_CIPHER_PAGE_BYTES)) {
        return SQLITE_IOERR_WRITE;
    }
    return file->real->pMethods->xWrite(file->real, file->sealed, (int)CRYPT_PAGE, offset);
}

// Page 1 must describe the layout the cipher needs; anything else is a file
// we did not write (or a configuration bug) and must not be trusted.
static bool crypt_header_is_valid(const uint8_t *page) {
    static const char magic[16] = "SQLite format 3";
    uint32_t page_size = ((uint32_t)page[16] << 8) | (uint32_t)page[17];
    return memcmp(page, magic, sizeof(magic)) == 0 && page_size == DB_CIPHER_PAGE_BYTES &&
           page[20] == DB_CIPHER_RESERVE_BYTES;
}

// ===========================================================================
// Main database file
// ===========================================================================

// Loads the page at page_off into file->page, decrypted. A page past the end
// of the file reads as zeros and sets *io_is_short.
static int crypt_main_load(CryptFile *file, sqlite3_int64 page_off, bool *io_is_short) {
    int rc = file->real->pMethods->xRead(file->real, file->page, (int)CRYPT_PAGE, page_off);
    bool is_short = rc == SQLITE_IOERR_SHORT_READ;
    if (rc != SQLITE_OK && !is_short) {
        return rc;
    }
    if (crypt_is_zero(file->page, DB_CIPHER_PAGE_BYTES)) {
        *io_is_short = *io_is_short || is_short;
        return SQLITE_OK;
    }
    if (is_short) {
        return SQLITE_IOERR_READ;  // A torn ciphertext page cannot be opened.
    }
    if (!crypt_open_page(file, page_off, file->page)) {
        return SQLITE_NOTADB;  // Wrong key or tampered page.
    }
    if (page_off == 0 && !crypt_header_is_valid(file->page)) {
        return SQLITE_NOTADB;
    }
    return SQLITE_OK;
}

static int crypt_main_read(CryptFile *file, uint8_t *out, int amount, sqlite3_int64 offset) {
    sqlite3_int64 end = offset + amount;
    bool is_short = false;
    for (sqlite3_int64 page_off = offset - offset % CRYPT_PAGE; page_off < end; page_off += CRYPT_PAGE) {
        int rc = crypt_main_load(file, page_off, &is_short);
        if (rc != SQLITE_OK) {
            return rc;
        }
        sqlite3_int64 from = (offset > page_off) ? offset : page_off;
        sqlite3_int64 to = (end < page_off + CRYPT_PAGE) ? end : page_off + CRYPT_PAGE;
        memcpy(out + (from - offset), file->page + (from - page_off), (size_t)(to - from));
    }
    return is_short ? SQLITE_IOERR_SHORT_READ : SQLITE_OK;
}

// SQLite writes whole pages; anything else is patched into the decrypted
// enclosing page and re-sealed, so no plaintext byte ever reaches the disk.
static int crypt_main_write(CryptFile *file, const uint8_t *in, int amount, sqlite3_int64 offset) {
    if (offset % CRYPT_PAGE == 0 && amount == (int)CRYPT_PAGE) {
        return crypt_write_page(file, in, offset);
    }
    sqlite3_int64 end = offset + amount;
    for (sqlite3_int64 page_off = offset - offset % CRYPT_PAGE; page_off < end; page_off += CRYPT_PAGE) {
        bool is_short = false;
        int rc = crypt_main_load(file, page_off, &is_short);
        if (rc != SQLITE_OK) {
            return rc;
        }
        sqlite3_int64 from = (offset > page_off) ? offset : page_off;
        sqlite3_int64 to = (end < page_off + CRYPT_PAGE) ? end : page_off + CRYPT_PAGE;
        memcpy(file->page + (from - page_off), in + (from - offset), (size_t)(to - from));
        rc = crypt_write_page(file, file->page, page_off);
        if (rc != SQLITE_OK) {
            return rc;
        }
    }
    return SQLITE_OK;
}

// ===========================================================================
// Write-ahead log
// ===========================================================================

// Decrypts frame `index`'s page data where it overlaps the read [offset, end).
// `out` already holds the raw bytes of the read.
static int crypt_wal_fix_frame(CryptFile *file, uint8_t *out, sqlite3_int64 offset, sqlite3_int64 end,
                               sqlite3_int64 index) {
    sqlite3_int64 frame_off = CRYPT_WAL_HDR + index * CRYPT_FRAME;
    sqlite3_int64 data_off = frame_off + CRYPT_FRAME_HDR;
    if (data_off >= offset && data_off + CRYPT_PAGE <= end) {
        uint8_t *data = out + (data_off - offset);
        if (crypt_open_page(file, data_off, data)) {
            return SQLITE_OK;
        }
        // Crash recovery reads whole frames, header included: a torn or
        // stale frame reads as zeros so its checksum fails and SQLite stops
        // replaying there, exactly as with a plaintext WAL.
        if (frame_off >= offset) {
            memset(data, 0, DB_CIPHER_PAGE_BYTES);
            return SQLITE_OK;
        }
        return SQLITE_IOERR_READ;
    }
    // Partial overlap: decrypt the whole page aside, copy the overlap.
    int rc = file->real->pMethods->xRead(file->real, file->page, (int)CRYPT_PAGE, data_off);
    if ((rc != SQLITE_OK && rc != SQLITE_IOERR_SHORT_READ) || !crypt_open_page(file, data_off, file->page)) {
        return SQLITE_IOERR_READ;
    }
    sqlite3_int64 from = (offset > data_off) ? offset : data_off;
    sqlite3_int64 to = (end < data_off + CRYPT_PAGE) ? end : data_off + CRYPT_PAGE;
    memcpy(out + (from - offset), file->page + (from - data_off), (size_t)(to - from));
    return SQLITE_OK;
}

static int crypt_wal_read(CryptFile *file, uint8_t *out, int amount, sqlite3_int64 offset) {
    int rc = file->real->pMethods->xRead(file->real, out, amount, offset);
    if (rc != SQLITE_OK && rc != SQLITE_IOERR_SHORT_READ) {
        return rc;
    }
    sqlite3_int64 end = offset + amount;
    sqlite3_int64 index = (offset > CRYPT_WAL_HDR) ? (offset - CRYPT_WAL_HDR) / CRYPT_FRAME : 0;
    for (;; index++) {
        sqlite3_int64 data_off = CRYPT_WAL_HDR + index * CRYPT_FRAME + CRYPT_FRAME_HDR;
        if (data_off >= end) {
            break;
        }
        if (data_off + CRYPT_PAGE <= offset) {
            continue;
        }
        int fix = crypt_wal_fix_frame(file, out, offset, end, index);
        if (fix != SQLITE_OK) {
            return fix;
        }
    }
    return rc;
}

// The WAL region containing byte `at`: the file header, a frame header
// (both plaintext) or a frame's page data (sealed).
static void crypt_wal_region(sqlite3_int64 at, sqlite3_int64 *out_start, sqlite3_int64 *out_end, bool *out_is_data) {
    if (at < CRYPT_WAL_HDR) {
        *out_start = 0;
        *out_end = CRYPT_WAL_HDR;
        *out_is_data = false;
        return;
    }
    sqlite3_int64 frame_off = at - (at - CRYPT_WAL_HDR) % CRYPT_FRAME;
    *out_is_data = at >= frame_off + CRYPT_FRAME_HDR;
    *out_start = *out_is_data ? frame_off + CRYPT_FRAME_HDR : frame_off;
    *out_end = *out_is_data ? frame_off + CRYPT_FRAME : frame_off + CRYPT_FRAME_HDR;
}

// SQLite writes the WAL header, then whole frames (header + page, as one
// call or two). Headers pass through; page data must be written whole, since
// a partial page could not be sealed: any other shape is refused, never guessed.
static int crypt_wal_write(CryptFile *file, const uint8_t *in, int amount, sqlite3_int64 offset) {
    sqlite3_int64 end = offset + amount;
    sqlite3_int64 at = offset;
    while (at < end) {
        sqlite3_int64 start = 0;
        sqlite3_int64 region_end = 0;
        bool is_data = false;
        crypt_wal_region(at, &start, &region_end, &is_data);
        sqlite3_int64 stop = (end < region_end) ? end : region_end;
        int rc = SQLITE_OK;
        if (!is_data) {
            rc = file->real->pMethods->xWrite(file->real, in + (at - offset), (int)(stop - at), at);
        } else if (at == start && stop == region_end) {
            rc = crypt_write_page(file, in + (at - offset), at);
        } else {
            rc = SQLITE_IOERR_WRITE;
        }
        if (rc != SQLITE_OK) {
            return rc;
        }
        at = stop;
    }
    return SQLITE_OK;
}

// ===========================================================================
// Rollback journal: page images are exactly one page; headers, page numbers
// and checksums are small writes (headers are 512 bytes, see top of file).
// (Only used before WAL mode is switched on, when a file is created.)
// ===========================================================================

static int crypt_journal_read(CryptFile *file, uint8_t *out, int amount, sqlite3_int64 offset) {
    int rc = file->real->pMethods->xRead(file->real, out, amount, offset);
    if (amount != (int)CRYPT_PAGE || (rc != SQLITE_OK && rc != SQLITE_IOERR_SHORT_READ)) {
        return rc;
    }
    return crypt_open_page(file, offset, out) ? rc : SQLITE_IOERR_READ;
}

static int crypt_journal_write(CryptFile *file, const uint8_t *in, int amount, sqlite3_int64 offset) {
    if (amount == (int)CRYPT_PAGE) {
        return crypt_write_page(file, in, offset);
    }
    return file->real->pMethods->xWrite(file->real, in, amount, offset);
}

// ===========================================================================
// io_methods for encrypted files
// ===========================================================================

static int crypt_io_close(sqlite3_file *base) {
    CryptFile *file = (CryptFile *)base;
    int rc = file->real->pMethods != NULL ? file->real->pMethods->xClose(file->real) : SQLITE_OK;
    memset(file->page, 0, sizeof(file->page));  // Last decrypted page.
    return rc;
}

static int crypt_io_read(sqlite3_file *base, void *out, int amount, sqlite3_int64 offset) {
    CryptFile *file = (CryptFile *)base;
    if (amount <= 0 || offset < 0) {
        return SQLITE_IOERR_READ;
    }
    switch (file->kind) {
    case CRYPT_KIND_MAIN:
        return crypt_main_read(file, out, amount, offset);
    case CRYPT_KIND_WAL:
        return crypt_wal_read(file, out, amount, offset);
    case CRYPT_KIND_JOURNAL:
        return crypt_journal_read(file, out, amount, offset);
    }
    return SQLITE_IOERR_READ;
}

static int crypt_io_write(sqlite3_file *base, const void *in, int amount, sqlite3_int64 offset) {
    CryptFile *file = (CryptFile *)base;
    if (amount <= 0 || offset < 0) {
        return SQLITE_IOERR_WRITE;
    }
    switch (file->kind) {
    case CRYPT_KIND_MAIN:
        return crypt_main_write(file, in, amount, offset);
    case CRYPT_KIND_WAL:
        return crypt_wal_write(file, in, amount, offset);
    case CRYPT_KIND_JOURNAL:
        return crypt_journal_write(file, in, amount, offset);
    }
    return SQLITE_IOERR_WRITE;
}

static sqlite3_file *crypt_real(sqlite3_file *base) {
    return ((CryptFile *)base)->real;
}

static int crypt_io_truncate(sqlite3_file *base, sqlite3_int64 size) {
    return crypt_real(base)->pMethods->xTruncate(crypt_real(base), size);
}

static int crypt_io_sync(sqlite3_file *base, int flags) {
    return crypt_real(base)->pMethods->xSync(crypt_real(base), flags);
}

static int crypt_io_file_size(sqlite3_file *base, sqlite3_int64 *out_size) {
    return crypt_real(base)->pMethods->xFileSize(crypt_real(base), out_size);
}

static int crypt_io_lock(sqlite3_file *base, int level) {
    return crypt_real(base)->pMethods->xLock(crypt_real(base), level);
}

static int crypt_io_unlock(sqlite3_file *base, int level) {
    return crypt_real(base)->pMethods->xUnlock(crypt_real(base), level);
}

static int crypt_io_check_reserved(sqlite3_file *base, int *out_is_reserved) {
    return crypt_real(base)->pMethods->xCheckReservedLock(crypt_real(base), out_is_reserved);
}

static int crypt_io_file_control(sqlite3_file *base, int op, void *arg) {
    return crypt_real(base)->pMethods->xFileControl(crypt_real(base), op, arg);
}

static int crypt_io_sector_size(sqlite3_file *base) {
    return crypt_real(base)->pMethods->xSectorSize(crypt_real(base));
}

// Atomic-write capabilities would let the pager skip the journal or batch
// writes in shapes this shim does not model; POWERSAFE_OVERWRITE keeps
// journal headers small and WAL frames unpadded (see top of file).
static int crypt_io_device_characteristics(sqlite3_file *base) {
    int caps = crypt_real(base)->pMethods->xDeviceCharacteristics(crypt_real(base));
    int atomic = SQLITE_IOCAP_ATOMIC | SQLITE_IOCAP_ATOMIC512 | SQLITE_IOCAP_ATOMIC1K | SQLITE_IOCAP_ATOMIC2K |
                 SQLITE_IOCAP_ATOMIC4K | SQLITE_IOCAP_ATOMIC8K | SQLITE_IOCAP_ATOMIC16K |
                 SQLITE_IOCAP_ATOMIC32K | SQLITE_IOCAP_ATOMIC64K | SQLITE_IOCAP_BATCH_ATOMIC;
    return (caps & ~atomic) | SQLITE_IOCAP_POWERSAFE_OVERWRITE;
}

// The shared-memory wal-index holds frame numbers and page numbers, never
// page contents: it is passed through unencrypted.
static int crypt_io_shm_map(sqlite3_file *base, int region, int size, int extend, void volatile **out) {
    return crypt_real(base)->pMethods->xShmMap(crypt_real(base), region, size, extend, out);
}

static int crypt_io_shm_lock(sqlite3_file *base, int offset, int count, int flags) {
    return crypt_real(base)->pMethods->xShmLock(crypt_real(base), offset, count, flags);
}

static void crypt_io_shm_barrier(sqlite3_file *base) {
    crypt_real(base)->pMethods->xShmBarrier(crypt_real(base));
}

static int crypt_io_shm_unmap(sqlite3_file *base, int delete_flag) {
    return crypt_real(base)->pMethods->xShmUnmap(crypt_real(base), delete_flag);
}

static const sqlite3_io_methods CRYPT_IO_METHODS = {
    .iVersion = 2,  // No xFetch/xUnfetch: never mmap ciphertext.
    .xClose = crypt_io_close,
    .xRead = crypt_io_read,
    .xWrite = crypt_io_write,
    .xTruncate = crypt_io_truncate,
    .xSync = crypt_io_sync,
    .xFileSize = crypt_io_file_size,
    .xLock = crypt_io_lock,
    .xUnlock = crypt_io_unlock,
    .xCheckReservedLock = crypt_io_check_reserved,
    .xFileControl = crypt_io_file_control,
    .xSectorSize = crypt_io_sector_size,
    .xDeviceCharacteristics = crypt_io_device_characteristics,
    .xShmMap = crypt_io_shm_map,
    .xShmLock = crypt_io_shm_lock,
    .xShmBarrier = crypt_io_shm_barrier,
    .xShmUnmap = crypt_io_shm_unmap,
};

// ===========================================================================
// Heap-backed temp files
// ===========================================================================

static void mem_wipe(uint8_t *bytes, sqlite3_int64 len) {
    volatile uint8_t *p = bytes;  // volatile: the wipe must not be optimised out.
    for (sqlite3_int64 i = 0; i < len; i++) {
        p[i] = 0;
    }
}

static int mem_close(sqlite3_file *base) {
    MemFile *file = (MemFile *)base;
    if (file->data != NULL) {
        mem_wipe(file->data, file->cap);
    }
    free(file->data);
    file->data = NULL;
    file->size = 0;
    file->cap = 0;
    return SQLITE_OK;
}

static int mem_read(sqlite3_file *base, void *out, int amount, sqlite3_int64 offset) {
    MemFile *file = (MemFile *)base;
    if (amount < 0 || offset < 0) {
        return SQLITE_IOERR_READ;
    }
    sqlite3_int64 available = (offset < file->size) ? file->size - offset : 0;
    sqlite3_int64 copied = (available < amount) ? available : amount;
    if (copied > 0) {
        memcpy(out, file->data + offset, (size_t)copied);
    }
    if (copied < amount) {
        memset((uint8_t *)out + copied, 0, (size_t)(amount - copied));
        return SQLITE_IOERR_SHORT_READ;
    }
    return SQLITE_OK;
}

static int mem_reserve(MemFile *file, sqlite3_int64 needed) {
    if (needed <= file->cap) {
        return SQLITE_OK;
    }
    if (needed > CRYPT_MEM_MAX) {
        return SQLITE_FULL;
    }
    sqlite3_int64 cap = (file->cap > 0) ? file->cap : 65536;
    while (cap < needed) {
        cap *= 2;
    }
    cap = (cap > CRYPT_MEM_MAX) ? CRYPT_MEM_MAX : cap;
    uint8_t *grown = calloc(1, (size_t)cap);
    if (grown == NULL) {
        return SQLITE_NOMEM;
    }
    if (file->data != NULL) {
        memcpy(grown, file->data, (size_t)file->size);
        mem_wipe(file->data, file->cap);
        free(file->data);
    }
    file->data = grown;
    file->cap = cap;
    return SQLITE_OK;
}

static int mem_write(sqlite3_file *base, const void *in, int amount, sqlite3_int64 offset) {
    MemFile *file = (MemFile *)base;
    if (amount < 0 || offset < 0 || offset > CRYPT_MEM_MAX) {
        return SQLITE_IOERR_WRITE;
    }
    int rc = mem_reserve(file, offset + amount);
    if (rc != SQLITE_OK) {
        return rc;
    }
    if (offset > file->size) {
        memset(file->data + file->size, 0, (size_t)(offset - file->size));
    }
    memcpy(file->data + offset, in, (size_t)amount);
    if (offset + amount > file->size) {
        file->size = offset + amount;
    }
    return SQLITE_OK;
}

static int mem_truncate(sqlite3_file *base, sqlite3_int64 size) {
    MemFile *file = (MemFile *)base;
    if (size < 0) {
        return SQLITE_IOERR_TRUNCATE;
    }
    if (size < file->size) {
        file->size = size;
    }
    return SQLITE_OK;
}

static int mem_sync(sqlite3_file *base, int flags) {
    (void)base;
    (void)flags;
    return SQLITE_OK;
}

static int mem_file_size(sqlite3_file *base, sqlite3_int64 *out_size) {
    *out_size = ((MemFile *)base)->size;
    return SQLITE_OK;
}

static int mem_lock(sqlite3_file *base, int level) {
    (void)base;
    (void)level;
    return SQLITE_OK;
}

static int mem_check_reserved(sqlite3_file *base, int *out_is_reserved) {
    (void)base;
    *out_is_reserved = 0;
    return SQLITE_OK;
}

static int mem_file_control(sqlite3_file *base, int op, void *arg) {
    (void)base;
    (void)op;
    (void)arg;
    return SQLITE_NOTFOUND;
}

static int mem_sector_size(sqlite3_file *base) {
    (void)base;
    return 512;
}

static int mem_device_characteristics(sqlite3_file *base) {
    (void)base;
    return SQLITE_IOCAP_POWERSAFE_OVERWRITE;
}

static const sqlite3_io_methods MEM_IO_METHODS = {
    .iVersion = 1,
    .xClose = mem_close,
    .xRead = mem_read,
    .xWrite = mem_write,
    .xTruncate = mem_truncate,
    .xSync = mem_sync,
    .xFileSize = mem_file_size,
    .xLock = mem_lock,
    .xUnlock = mem_lock,
    .xCheckReservedLock = mem_check_reserved,
    .xFileControl = mem_file_control,
    .xSectorSize = mem_sector_size,
    .xDeviceCharacteristics = mem_device_characteristics,
};

// ===========================================================================
// VFS methods
// ===========================================================================

static sqlite3_vfs *crypt_real_vfs(sqlite3_vfs *base) {
    return ((CryptVfs *)base)->real;
}

static bool crypt_kind_for(int flags, CryptKind *out_kind) {
    if ((flags & SQLITE_OPEN_MAIN_DB) != 0) {
        *out_kind = CRYPT_KIND_MAIN;
    } else if ((flags & SQLITE_OPEN_WAL) != 0) {
        *out_kind = CRYPT_KIND_WAL;
    } else if ((flags & SQLITE_OPEN_MAIN_JOURNAL) != 0) {
        *out_kind = CRYPT_KIND_JOURNAL;
    } else {
        return false;
    }
    return true;
}

static int crypt_open(sqlite3_vfs *base, sqlite3_filename name, sqlite3_file *out_file, int flags,
                      int *out_flags) {
    const int temp_kinds = SQLITE_OPEN_TEMP_DB | SQLITE_OPEN_TEMP_JOURNAL | SQLITE_OPEN_SUBJOURNAL |
                           SQLITE_OPEN_TRANSIENT_DB;
    if ((flags & temp_kinds) != 0) {
        MemFile *mem = (MemFile *)out_file;
        memset(mem, 0, sizeof(*mem));
        mem->base.pMethods = &MEM_IO_METHODS;
        if (out_flags != NULL) {
            *out_flags = flags;
        }
        return SQLITE_OK;
    }
    CryptKind kind = CRYPT_KIND_MAIN;
    if (!crypt_kind_for(flags, &kind)) {
        out_file->pMethods = NULL;
        return SQLITE_CANTOPEN;  // e.g. super-journals: multi-file commits are unused.
    }
    CryptFile *file = (CryptFile *)out_file;
    memset(file, 0, sizeof(*file));
    file->vfs = (CryptVfs *)base;
    file->kind = kind;
    file->real = (sqlite3_file *)((uint8_t *)out_file + CRYPT_REAL_OFFSET);
    sqlite3_vfs *real = crypt_real_vfs(base);
    int rc = real->xOpen(real, name, file->real, flags, out_flags);
    if (rc != SQLITE_OK) {
        if (file->real->pMethods != NULL) {
            file->real->pMethods->xClose(file->real);
        }
        file->base.pMethods = NULL;
        return rc;
    }
    file->base.pMethods = &CRYPT_IO_METHODS;
    return SQLITE_OK;
}

static int crypt_delete(sqlite3_vfs *base, const char *name, int sync_dir) {
    return crypt_real_vfs(base)->xDelete(crypt_real_vfs(base), name, sync_dir);
}

static int crypt_access(sqlite3_vfs *base, const char *name, int flags, int *out_result) {
    return crypt_real_vfs(base)->xAccess(crypt_real_vfs(base), name, flags, out_result);
}

static int crypt_full_pathname(sqlite3_vfs *base, const char *name, int out_cap, char *out) {
    return crypt_real_vfs(base)->xFullPathname(crypt_real_vfs(base), name, out_cap, out);
}

// Loading extensions through this VFS is never needed.
static void *crypt_dl_open(sqlite3_vfs *base, const char *name) {
    (void)base;
    (void)name;
    return NULL;
}

static void crypt_dl_error(sqlite3_vfs *base, int cap, char *out) {
    (void)base;
    if (cap > 0) {
        snprintf(out, (size_t)cap, "%s", "extensions disabled");
    }
}

static void (*crypt_dl_sym(sqlite3_vfs *base, void *handle, const char *symbol))(void) {
    (void)base;
    (void)handle;
    (void)symbol;
    return NULL;
}

static void crypt_dl_close(sqlite3_vfs *base, void *handle) {
    (void)base;
    (void)handle;
}

static int crypt_randomness(sqlite3_vfs *base, int len, char *out) {
    return crypt_real_vfs(base)->xRandomness(crypt_real_vfs(base), len, out);
}

static int crypt_sleep(sqlite3_vfs *base, int micros) {
    return crypt_real_vfs(base)->xSleep(crypt_real_vfs(base), micros);
}

static int crypt_current_time(sqlite3_vfs *base, double *out_days) {
    return crypt_real_vfs(base)->xCurrentTime(crypt_real_vfs(base), out_days);
}

static int crypt_get_last_error(sqlite3_vfs *base, int cap, char *out) {
    return crypt_real_vfs(base)->xGetLastError(crypt_real_vfs(base), cap, out);
}

static int crypt_current_time_int64(sqlite3_vfs *base, sqlite3_int64 *out_ms) {
    sqlite3_vfs *real = crypt_real_vfs(base);
    if (real->iVersion >= 2 && real->xCurrentTimeInt64 != NULL) {
        return real->xCurrentTimeInt64(real, out_ms);
    }
    double days = 0.0;
    int rc = real->xCurrentTime(real, &days);
    *out_ms = (sqlite3_int64)(days * 86400000.0);
    return rc;
}

// ===========================================================================
// Public API
// ===========================================================================

static void crypt_vfs_fill(CryptVfs *vfs) {
    size_t real_size = (size_t)vfs->real->szOsFile;
    size_t crypt_size = CRYPT_REAL_OFFSET + real_size;
    size_t os_size = (crypt_size > sizeof(MemFile)) ? crypt_size : sizeof(MemFile);
    vfs->base.iVersion = 2;
    vfs->base.szOsFile = (int)os_size;
    vfs->base.mxPathname = vfs->real->mxPathname;
    vfs->base.zName = vfs->name;
    vfs->base.xOpen = crypt_open;
    vfs->base.xDelete = crypt_delete;
    vfs->base.xAccess = crypt_access;
    vfs->base.xFullPathname = crypt_full_pathname;
    vfs->base.xDlOpen = crypt_dl_open;
    vfs->base.xDlError = crypt_dl_error;
    vfs->base.xDlSym = crypt_dl_sym;
    vfs->base.xDlClose = crypt_dl_close;
    vfs->base.xRandomness = crypt_randomness;
    vfs->base.xSleep = crypt_sleep;
    vfs->base.xCurrentTime = crypt_current_time;
    vfs->base.xGetLastError = crypt_get_last_error;
    vfs->base.xCurrentTimeInt64 = crypt_current_time_int64;
}

ErrCode crypt_vfs_create(const DbCipher *cipher, CryptVfs **out_vfs) {
    if (cipher == NULL || cipher->seal == NULL || cipher->open == NULL || out_vfs == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_vfs *real = sqlite3_vfs_find(NULL);
    if (real == NULL || real->szOsFile <= 0) {
        return ERR_DB;
    }
    CryptVfs *vfs = calloc(1, sizeof(*vfs));
    if (vfs == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    vfs->real = real;
    vfs->cipher = *cipher;
    // The address is unique among live instances; names are only lookup keys.
    snprintf(vfs->name, sizeof(vfs->name), "clack-crypt-%p", (void *)vfs);
    crypt_vfs_fill(vfs);
    if (sqlite3_vfs_register(&vfs->base, 0) != SQLITE_OK) {
        free(vfs);
        return ERR_DB;
    }
    vfs->is_registered = true;
    *out_vfs = vfs;
    return ERR_OK;
}

const char *crypt_vfs_name(const CryptVfs *vfs) {
    return (vfs != NULL) ? vfs->name : "";
}

void crypt_vfs_destroy(CryptVfs **vfs) {
    if (vfs == NULL || *vfs == NULL) {
        return;
    }
    CryptVfs *ctx = *vfs;
    if (ctx->is_registered) {
        sqlite3_vfs_unregister(&ctx->base);
    }
    memset(&ctx->cipher, 0, sizeof(ctx->cipher));
    free(ctx);
    *vfs = NULL;
}
