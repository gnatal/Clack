// Stored-only ZIP writer and strict checker (Part 21 workspace exports).
// Layout per APPNOTE.TXT: local header + data per entry, then the central
// directory, then the end-of-central-directory record. All integers are
// little-endian.

#include "export_zip.h"

#include <stdlib.h>
#include <string.h>

#include "core/crc32.h"

#define ZIP_LOCAL_SIG      0x04034b50u
#define ZIP_CENTRAL_SIG    0x02014b50u
#define ZIP_END_SIG        0x06054b50u
#define ZIP_LOCAL_BYTES    30u
#define ZIP_CENTRAL_BYTES  46u
#define ZIP_END_BYTES      22u
#define ZIP_VERSION        20u
#define ZIP_FLAG_UTF8      0x0800u
#define ZIP_DOS_DATE       0x0021u  // 1980-01-01: archives are reproducible.
#define ZIP_INITIAL_CAP    64u

typedef struct {
    char name[ZIP_MAX_NAME_BYTES + 1];
    uint16_t name_len;
    uint32_t crc;
    uint32_t size;
    uint32_t offset;
} ZipEntry;

struct ZipWriter {
    FILE *out;
    uint64_t offset;
    ZipEntry *entries;
    uint32_t count;
    uint32_t cap;
    bool has_failed;
};

static void zip_put16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void zip_put32(uint8_t *p, uint32_t v) {
    zip_put16(p, v & 0xFFFFu);
    zip_put16(p + 2, v >> 16);
}

static uint32_t zip_get16(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t zip_get32(const uint8_t *p) {
    return zip_get16(p) | (zip_get16(p + 2) << 16);
}

static int zip_seek(FILE *f, uint64_t offset) {
#if defined(_WIN32)
    return _fseeki64(f, (long long)offset, SEEK_SET);
#else
    return fseeko(f, (off_t)offset, SEEK_SET);
#endif
}

static bool zip_file_size(FILE *f, uint64_t *out) {
#if defined(_WIN32)
    if (_fseeki64(f, 0, SEEK_END) != 0) {
        return false;
    }
    long long pos = _ftelli64(f);
#else
    if (fseeko(f, 0, SEEK_END) != 0) {
        return false;
    }
    off_t pos = ftello(f);
#endif
    if (pos < 0) {
        return false;
    }
    *out = (uint64_t)pos;
    return true;
}

bool zip_name_is_safe(StrSlice name) {
    if (name.ptr == NULL || name.len == 0 || name.len > ZIP_MAX_NAME_BYTES || name.ptr[0] == '/') {
        return false;
    }
    if (!utf8_is_valid(name.ptr, name.len)) {
        return false;
    }
    size_t seg_start = 0;
    for (size_t i = 0; i <= name.len; i++) {
        bool is_end = (i == name.len) || name.ptr[i] == '/';
        if (i < name.len && (name.ptr[i] == '\\' || name.ptr[i] == ':' || (unsigned char)name.ptr[i] < 0x20u)) {
            return false;
        }
        if (!is_end) {
            continue;
        }
        size_t seg_len = i - seg_start;
        bool is_dot_dot = seg_len == 2 && name.ptr[seg_start] == '.' && name.ptr[seg_start + 1] == '.';
        if (seg_len == 0 || is_dot_dot || (seg_len == 1 && name.ptr[seg_start] == '.')) {
            return false;
        }
        seg_start = i + 1;
    }
    return true;
}

ErrCode zip_writer_create(FILE *out, ZipWriter **out_writer) {
    if (out == NULL || out_writer == NULL) {
        return ERR_INVALID_ARG;
    }
    ZipWriter *w = calloc(1, sizeof(*w));
    if (w == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    w->entries = calloc(ZIP_INITIAL_CAP, sizeof(ZipEntry));
    if (w->entries == NULL) {
        free(w);
        return ERR_OUT_OF_MEMORY;
    }
    w->out = out;
    w->cap = ZIP_INITIAL_CAP;
    *out_writer = w;
    return ERR_OK;
}

void zip_writer_destroy(ZipWriter **writer) {
    if (writer == NULL || *writer == NULL) {
        return;
    }
    free((*writer)->entries);
    (*writer)->entries = NULL;
    free(*writer);
    *writer = NULL;
}

static ErrCode zip_reserve(ZipWriter *w) {
    if (w->count < w->cap) {
        return ERR_OK;
    }
    if (w->cap >= ZIP_MAX_ENTRIES) {
        return ERR_TOO_LARGE;
    }
    uint32_t new_cap = w->cap * 2u;
    if (new_cap > ZIP_MAX_ENTRIES) {
        new_cap = ZIP_MAX_ENTRIES;
    }
    ZipEntry *grown = realloc(w->entries, (size_t)new_cap * sizeof(ZipEntry));
    if (grown == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    w->entries = grown;
    w->cap = new_cap;
    return ERR_OK;
}

static bool zip_emit(ZipWriter *w, const void *bytes, size_t len) {
    if (len > 0 && fwrite(bytes, 1, len, w->out) != len) {
        w->has_failed = true;
        return false;
    }
    w->offset += len;
    return true;
}

static void zip_fill_local(uint8_t hdr[ZIP_LOCAL_BYTES], const ZipEntry *e) {
    memset(hdr, 0, ZIP_LOCAL_BYTES);
    zip_put32(hdr, ZIP_LOCAL_SIG);
    zip_put16(hdr + 4, ZIP_VERSION);
    zip_put16(hdr + 6, ZIP_FLAG_UTF8);
    zip_put16(hdr + 12, ZIP_DOS_DATE);
    zip_put32(hdr + 14, e->crc);
    zip_put32(hdr + 18, e->size);
    zip_put32(hdr + 22, e->size);
    zip_put16(hdr + 26, e->name_len);
}

ErrCode zip_writer_add(ZipWriter *writer, StrSlice name, ByteSlice data) {
    if (writer == NULL || writer->has_failed || !zip_name_is_safe(name) || (data.ptr == NULL && data.len > 0)) {
        return ERR_INVALID_ARG;
    }
    uint64_t needed = (uint64_t)ZIP_LOCAL_BYTES + name.len + data.len;
    if (data.len > ZIP_MAX_ARCHIVE || writer->offset + needed > ZIP_MAX_ARCHIVE) {
        return ERR_TOO_LARGE;
    }
    ErrCode err = zip_reserve(writer);
    if (err != ERR_OK) {
        return err;
    }
    ZipEntry *e = &writer->entries[writer->count];
    memset(e, 0, sizeof(*e));
    memcpy(e->name, name.ptr, name.len);
    e->name_len = (uint16_t)name.len;
    e->crc = (data.len > 0) ? crc32_compute(data.ptr, data.len) : 0u;
    e->size = (uint32_t)data.len;
    e->offset = (uint32_t)writer->offset;
    uint8_t hdr[ZIP_LOCAL_BYTES];
    zip_fill_local(hdr, e);
    if (!zip_emit(writer, hdr, sizeof(hdr)) || !zip_emit(writer, name.ptr, name.len) ||
        !zip_emit(writer, data.ptr, data.len)) {
        return ERR_IO;
    }
    writer->count++;
    return ERR_OK;
}

static bool zip_emit_central(ZipWriter *w, const ZipEntry *e) {
    uint8_t hdr[ZIP_CENTRAL_BYTES] = {0};
    zip_put32(hdr, ZIP_CENTRAL_SIG);
    zip_put16(hdr + 4, ZIP_VERSION);
    zip_put16(hdr + 6, ZIP_VERSION);
    zip_put16(hdr + 8, ZIP_FLAG_UTF8);
    zip_put16(hdr + 14, ZIP_DOS_DATE);
    zip_put32(hdr + 16, e->crc);
    zip_put32(hdr + 20, e->size);
    zip_put32(hdr + 24, e->size);
    zip_put16(hdr + 28, e->name_len);
    zip_put32(hdr + 42, e->offset);
    return zip_emit(w, hdr, sizeof(hdr)) && zip_emit(w, e->name, e->name_len);
}

ErrCode zip_writer_finish(ZipWriter *writer, uint64_t *out_bytes) {
    if (writer == NULL || writer->has_failed) {
        return ERR_INVALID_ARG;
    }
    uint64_t cd_start = writer->offset;
    for (uint32_t i = 0; i < writer->count; i++) {
        if (!zip_emit_central(writer, &writer->entries[i])) {
            return ERR_IO;
        }
    }
    uint64_t cd_size = writer->offset - cd_start;
    if (writer->offset + ZIP_END_BYTES > 0xFFFFFFFFull) {
        return ERR_TOO_LARGE;
    }
    uint8_t end[ZIP_END_BYTES] = {0};
    zip_put32(end, ZIP_END_SIG);
    zip_put16(end + 8, writer->count);
    zip_put16(end + 10, writer->count);
    zip_put32(end + 12, (uint32_t)cd_size);
    zip_put32(end + 16, (uint32_t)cd_start);
    if (!zip_emit(writer, end, sizeof(end)) || fflush(writer->out) != 0) {
        return ERR_IO;
    }
    if (out_bytes != NULL) {
        *out_bytes = writer->offset;
    }
    return ERR_OK;
}

// ===========================================================================
// Checker
// ===========================================================================

typedef struct {
    FILE *in;
    uint64_t file_size;
    uint64_t cd_offset;
    uint64_t cd_size;
    uint32_t count;
    uint8_t *cd;
} ZipReader;

static ErrCode zip_read_at(FILE *in, uint64_t offset, void *buf, size_t len) {
    if (zip_seek(in, offset) != 0) {
        return ERR_IO;
    }
    if (len > 0 && fread(buf, 1, len, in) != len) {
        return ERR_MALFORMED_PACKET;
    }
    return ERR_OK;
}

static ErrCode zip_read_end(ZipReader *r) {
    if (!zip_file_size(r->in, &r->file_size)) {
        return ERR_IO;
    }
    if (r->file_size < ZIP_END_BYTES || r->file_size > 0xFFFFFFFFull) {
        return ERR_MALFORMED_PACKET;
    }
    uint8_t end[ZIP_END_BYTES];
    ErrCode err = zip_read_at(r->in, r->file_size - ZIP_END_BYTES, end, sizeof(end));
    if (err != ERR_OK) {
        return err;
    }
    // Our archives carry no comment, so the record sits exactly at the end.
    bool is_single_disk = zip_get16(end + 4) == 0 && zip_get16(end + 6) == 0 &&
                          zip_get16(end + 8) == zip_get16(end + 10);
    if (zip_get32(end) != ZIP_END_SIG || !is_single_disk || zip_get16(end + 20) != 0) {
        return ERR_MALFORMED_PACKET;
    }
    r->count = zip_get16(end + 10);
    r->cd_size = zip_get32(end + 12);
    r->cd_offset = zip_get32(end + 16);
    if (r->cd_offset + r->cd_size != r->file_size - ZIP_END_BYTES ||
        r->cd_size > (uint64_t)r->count * (ZIP_CENTRAL_BYTES + ZIP_MAX_NAME_BYTES)) {
        return ERR_MALFORMED_PACKET;
    }
    return ERR_OK;
}

// Parses central entry i at *pos into e; checks it is well formed.
static ErrCode zip_parse_central(const ZipReader *r, size_t *pos, ZipEntry *e) {
    if (*pos + ZIP_CENTRAL_BYTES > r->cd_size) {
        return ERR_MALFORMED_PACKET;
    }
    const uint8_t *h = r->cd + *pos;
    uint32_t name_len = zip_get16(h + 28);
    uint32_t extra_len = zip_get16(h + 30);
    uint32_t comment_len = zip_get16(h + 32);
    bool is_stored = zip_get16(h + 10) == 0 && zip_get32(h + 20) == zip_get32(h + 24);
    if (zip_get32(h) != ZIP_CENTRAL_SIG || !is_stored || (zip_get16(h + 8) & 0x0001u) != 0 ||
        name_len == 0 || name_len > ZIP_MAX_NAME_BYTES || extra_len != 0 || comment_len != 0 ||
        *pos + ZIP_CENTRAL_BYTES + name_len > r->cd_size) {
        return ERR_MALFORMED_PACKET;
    }
    memset(e, 0, sizeof(*e));
    memcpy(e->name, h + ZIP_CENTRAL_BYTES, name_len);
    e->name_len = (uint16_t)name_len;
    e->crc = zip_get32(h + 16);
    e->size = zip_get32(h + 24);
    e->offset = zip_get32(h + 42);
    *pos += ZIP_CENTRAL_BYTES + name_len;
    if (!zip_name_is_safe(str_make(e->name, e->name_len))) {
        return ERR_MALFORMED_PACKET;
    }
    return ERR_OK;
}

// The local header must repeat the central entry exactly.
static ErrCode zip_check_local(const ZipReader *r, const ZipEntry *e, uint64_t *out_data_at) {
    uint8_t hdr[ZIP_LOCAL_BYTES + ZIP_MAX_NAME_BYTES];
    uint64_t total = (uint64_t)ZIP_LOCAL_BYTES + e->name_len;
    if ((uint64_t)e->offset + total + e->size > r->cd_offset) {
        return ERR_MALFORMED_PACKET;
    }
    ErrCode err = zip_read_at(r->in, e->offset, hdr, (size_t)total);
    if (err != ERR_OK) {
        return err;
    }
    bool is_same = zip_get32(hdr) == ZIP_LOCAL_SIG && zip_get16(hdr + 8) == 0 && zip_get32(hdr + 14) == e->crc &&
                   zip_get32(hdr + 18) == e->size && zip_get32(hdr + 22) == e->size &&
                   zip_get16(hdr + 26) == e->name_len && zip_get16(hdr + 28) == 0 &&
                   memcmp(hdr + ZIP_LOCAL_BYTES, e->name, e->name_len) == 0;
    if (!is_same) {
        return ERR_MALFORMED_PACKET;
    }
    *out_data_at = e->offset + total;
    return ERR_OK;
}

static ErrCode zip_check_entry(const ZipReader *r, const ZipEntry *e, uint64_t max_entry_bytes,
                               ZipEntryVisitor visit, void *userdata, bool *out_stop) {
    if (e->size > max_entry_bytes) {
        return ERR_TOO_LARGE;
    }
    uint64_t data_at = 0;
    ErrCode err = zip_check_local(r, e, &data_at);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t *data = malloc((e->size > 0) ? e->size : 1u);
    if (data == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    err = zip_read_at(r->in, data_at, data, e->size);
    uint32_t crc = (err == ERR_OK && e->size > 0) ? crc32_compute(data, e->size) : 0u;
    if (err == ERR_OK && crc != e->crc) {
        err = ERR_INTEGRITY;
    }
    if (err == ERR_OK && visit != NULL) {
        *out_stop = !visit(str_make(e->name, e->name_len), bytes_make(data, e->size), userdata);
    }
    free(data);
    data = NULL;
    return err;
}

ErrCode zip_check(FILE *in, uint64_t max_entry_bytes, ZipEntryVisitor visit, void *userdata,
                  uint32_t *out_entries) {
    if (in == NULL) {
        return ERR_INVALID_ARG;
    }
    ZipReader r = {.in = in};
    ErrCode err = zip_read_end(&r);
    if (err != ERR_OK) {
        return err;
    }
    r.cd = malloc((r.cd_size > 0) ? (size_t)r.cd_size : 1u);
    if (r.cd == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    err = zip_read_at(in, r.cd_offset, r.cd, (size_t)r.cd_size);
    size_t pos = 0;
    uint64_t next_free = 0;  // Entries must be in order and not overlap.
    uint32_t done = 0;
    bool should_stop = false;
    for (uint32_t i = 0; err == ERR_OK && i < r.count && !should_stop; i++) {
        ZipEntry e = {0};
        err = zip_parse_central(&r, &pos, &e);
        if (err == ERR_OK && e.offset < next_free) {
            err = ERR_MALFORMED_PACKET;
        }
        if (err == ERR_OK) {
            next_free = (uint64_t)e.offset + ZIP_LOCAL_BYTES + e.name_len + e.size;
            err = zip_check_entry(&r, &e, max_entry_bytes, visit, userdata, &should_stop);
            done++;
        }
    }
    if (err == ERR_OK && !should_stop && pos != r.cd_size) {
        err = ERR_MALFORMED_PACKET;
    }
    free(r.cd);
    r.cd = NULL;
    if (out_entries != NULL) {
        *out_entries = done;
    }
    return err;
}
