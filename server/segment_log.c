#include "segment_log.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/crc32.h"
#include "core/endian.h"
#include "core/log.h"
#include "net/protocol.h"
#include "platform/plat_fs.h"

#define SEGLOG_PATH_BYTES    1024u
#define SEGLOG_NAME_LEN      32u  // "ch-" (3) + 16 hex + "-" (1) + 8 hex + ".seg" (4)
#define SEGLOG_FILE_VERSION  1u
#define SEGLOG_RECORD_MAGIC  0x52454331u  // "1CER" / "REC1" in little-endian.
#define SEGLOG_MAP_CHUNK     (64u * 1024u)
#define SEGLOG_WRITE_BUF_CAP (SEGLOG_RECORD_OVERHEAD + CLACK_MAX_FRAME_SIZE)

static const uint8_t SEGLOG_FILE_MAGIC[4] = {'C', 'S', 'E', 'G'};

typedef struct {
    uint64_t message_id;
    uint64_t file_offset;
} SegIndexEntry;

typedef struct {
    uint32_t seq;
    int fd;
    PlatFileMap mapping;  // Read-only view of the first mapped_bytes.
    const uint8_t *map;   // == mapping.ptr
    size_t mapped_bytes;
    uint64_t valid_bytes;
    uint64_t min_msg_id;
    uint64_t max_msg_id;
    uint32_t record_count;
    bool is_sealed;
    SegIndexEntry *index;
    size_t index_count;
    size_t index_cap;
} SegFile;

typedef struct {
    uint64_t channel_id;
    SegFile *segments;
    size_t seg_count;
    size_t seg_cap;
    uint64_t last_msg_id;
} SegChannel;

struct SegmentLog {
    char dir[SEGLOG_PATH_BYTES];
    uint64_t max_segment_bytes;
    size_t page_size;
    bool sync_on_append;
    SegChannel *channels;  // Sorted by channel_id for binary search.
    size_t channel_count;
    size_t channel_cap;
    uint64_t max_message_id;
    uint64_t total_records;
    uint64_t total_bytes;
    uint32_t recovered_truncations;
    // Reusable scratch buffer for atomic single-pwrite appends (zero per-append malloc).
    uint8_t *write_buf;
    int lock_fd;  // Holds the directory's exclusive lock while open (-1 = none).
};

// ===========================================================================
// Low-level file & path helpers
// ===========================================================================

size_t seglog_record_size(size_t payload_len) {
    return SEGLOG_RECORD_OVERHEAD + payload_len;
}

static ErrCode seg_build_path(const SegmentLog *log, uint64_t channel_id, uint32_t seq,
                              char out[SEGLOG_PATH_BYTES]) {
    int n = snprintf(out, SEGLOG_PATH_BYTES, "%s/ch-%016llx-%08x.seg", log->dir,
                     (unsigned long long)channel_id, (unsigned)seq);
    return (n > 0 && (size_t)n < SEGLOG_PATH_BYTES) ? ERR_OK : ERR_BUFFER_TOO_SMALL;
}

static bool seg_parse_hex_u64(const char *s, size_t digits, uint64_t *out) {
    uint64_t v = 0;
    for (size_t i = 0; i < digits; i++) {
        char c = s[i];
        uint64_t nibble = 0;
        if (c >= '0' && c <= '9') {
            nibble = (uint64_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            nibble = (uint64_t)(c - 'a' + 10);
        } else {
            return false;
        }
        v = (v << 4u) | nibble;
    }
    *out = v;
    return true;
}

static bool seg_parse_filename(const char *name, uint64_t *out_channel_id, uint32_t *out_seq) {
    if (strlen(name) != SEGLOG_NAME_LEN) {
        return false;
    }
    if (memcmp(name, "ch-", 3) != 0 || name[19] != '-' || memcmp(name + 28, ".seg", 4) != 0) {
        return false;
    }
    uint64_t ch_id = 0;
    uint64_t seq = 0;
    if (!seg_parse_hex_u64(name + 3, 16, &ch_id) || !seg_parse_hex_u64(name + 20, 8, &seq)) {
        return false;
    }
    if (ch_id == 0 || seq > UINT32_MAX) {
        return false;
    }
    *out_channel_id = ch_id;
    *out_seq = (uint32_t)seq;
    return true;
}

static ErrCode seg_pwrite_all(int fd, const uint8_t *buf, size_t len, uint64_t offset) {
    if (offset > (uint64_t)INT64_MAX || len > (uint64_t)INT64_MAX - offset) {
        return ERR_INVALID_ARG;
    }
    size_t done = 0;
    while (done < len) {
        ssize_t n = plat_pwrite(fd, buf + done, len - done, offset + done);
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

static void seg_unmap(SegFile *seg) {
    plat_unmap_file(&seg->mapping);
    seg->map = NULL;
    seg->mapped_bytes = 0;
}

static ErrCode seg_remap(SegFile *seg, size_t new_size) {
    if (new_size == 0) {
        seg_unmap(seg);
        return ERR_OK;
    }
    seg_unmap(seg);
    if (plat_map_file(seg->fd, new_size, &seg->mapping) != ERR_OK) {
        return ERR_IO;
    }
    seg->map = seg->mapping.ptr;
    seg->mapped_bytes = new_size;
    return ERR_OK;
}

static size_t seg_align_up(size_t value, size_t align) {
    size_t rem = value % align;
    if (rem == 0) {
        return value;
    }
    if (value > SIZE_MAX - (align - rem)) {
        return value;
    }
    return value + (align - rem);
}

static ErrCode seg_ensure_mapped(const SegmentLog *log, SegFile *seg, uint64_t needed_bytes) {
    if (needed_bytes <= seg->mapped_bytes) {
        return ERR_OK;
    }
    if (needed_bytes > (uint64_t)SIZE_MAX || needed_bytes > (uint64_t)INT64_MAX) {
        return ERR_TOO_LARGE;
    }
    size_t chunk = (log->max_segment_bytes < SEGLOG_MAP_CHUNK)
                       ? seg_align_up((size_t)log->max_segment_bytes, log->page_size)
                       : SEGLOG_MAP_CHUNK;
    if (chunk < log->page_size) {
        chunk = log->page_size;
    }
    size_t target = (seg->mapped_bytes > 0) ? seg->mapped_bytes : chunk;
    while ((uint64_t)target < needed_bytes) {
        if (target >= (size_t)log->max_segment_bytes) {
            target = seg_align_up((size_t)needed_bytes, log->page_size);
            break;
        }
        size_t next = (target <= SIZE_MAX / 2u) ? (target * 2u) : (size_t)needed_bytes;
        if (next > (size_t)log->max_segment_bytes && log->max_segment_bytes >= needed_bytes) {
            next = seg_align_up((size_t)log->max_segment_bytes, log->page_size);
        }
        target = next;
    }
    if ((uint64_t)target < needed_bytes) {
        target = seg_align_up((size_t)needed_bytes, log->page_size);
    }
    seg_unmap(seg);
    if (plat_ftruncate(seg->fd, target) < 0) {
        return ERR_IO;
    }
    return seg_remap(seg, target);
}

static ErrCode seg_index_push(SegFile *seg, uint64_t message_id, uint64_t file_offset) {
    if (seg->index_count == seg->index_cap) {
        size_t new_cap = (seg->index_cap == 0) ? 16u : (seg->index_cap * 2u);
        if (new_cap > SIZE_MAX / sizeof(SegIndexEntry)) {
            return ERR_OUT_OF_MEMORY;
        }
        SegIndexEntry *grown = realloc(seg->index, new_cap * sizeof(SegIndexEntry));
        if (grown == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        seg->index = grown;
        seg->index_cap = new_cap;
    }
    seg->index[seg->index_count++] = (SegIndexEntry){
        .message_id = message_id,
        .file_offset = file_offset,
    };
    return ERR_OK;
}

static void seg_file_destroy(SegFile *seg, bool trim_tail) {
    seg_unmap(seg);
    if (seg->fd >= 0) {
        if (trim_tail && !seg->is_sealed && seg->valid_bytes >= SEGLOG_FILE_HEADER_BYTES) {
            if (plat_ftruncate(seg->fd, seg->valid_bytes) == 0) {
                (void)plat_fsync(seg->fd);
            }
        }
        plat_close(seg->fd);
        seg->fd = -1;
    }
    free(seg->index);
    seg->index = NULL;
    seg->index_count = 0;
    seg->index_cap = 0;
}

// ===========================================================================
// Channel table (sorted by channel_id)
// ===========================================================================

static size_t seg_find_channel_pos(const SegmentLog *log, uint64_t channel_id, bool *out_found) {
    size_t lo = 0;
    size_t hi = log->channel_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        if (log->channels[mid].channel_id < channel_id) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    *out_found = (lo < log->channel_count && log->channels[lo].channel_id == channel_id);
    return lo;
}

static ErrCode seg_get_or_create_channel(SegmentLog *log, uint64_t channel_id,
                                         SegChannel **out_ch) {
    bool found = false;
    size_t pos = seg_find_channel_pos(log, channel_id, &found);
    if (found) {
        *out_ch = &log->channels[pos];
        return ERR_OK;
    }
    if (log->channel_count == log->channel_cap) {
        size_t new_cap = (log->channel_cap == 0) ? 16u : (log->channel_cap * 2u);
        if (new_cap > SIZE_MAX / sizeof(SegChannel)) {
            return ERR_OUT_OF_MEMORY;
        }
        SegChannel *grown = realloc(log->channels, new_cap * sizeof(SegChannel));
        if (grown == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        log->channels = grown;
        log->channel_cap = new_cap;
    }
    if (pos < log->channel_count) {
        memmove(&log->channels[pos + 1u], &log->channels[pos],
                (log->channel_count - pos) * sizeof(SegChannel));
    }
    memset(&log->channels[pos], 0, sizeof(SegChannel));
    log->channels[pos].channel_id = channel_id;
    log->channel_count++;
    *out_ch = &log->channels[pos];
    return ERR_OK;
}

static ErrCode seg_channel_push_file(SegChannel *ch, const SegFile *file) {
    if (ch->seg_count == ch->seg_cap) {
        size_t new_cap = (ch->seg_cap == 0) ? 4u : (ch->seg_cap * 2u);
        if (new_cap > SIZE_MAX / sizeof(SegFile)) {
            return ERR_OUT_OF_MEMORY;
        }
        SegFile *grown = realloc(ch->segments, new_cap * sizeof(SegFile));
        if (grown == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        ch->segments = grown;
        ch->seg_cap = new_cap;
    }
    ch->segments[ch->seg_count++] = *file;
    return ERR_OK;
}

// ===========================================================================
// Header & record encoding / decoding
// ===========================================================================

static void seg_encode_file_header(uint64_t channel_id, uint32_t seq,
                                   uint8_t out[SEGLOG_FILE_HEADER_BYTES]) {
    memset(out, 0, SEGLOG_FILE_HEADER_BYTES);
    memcpy(out, SEGLOG_FILE_MAGIC, sizeof(SEGLOG_FILE_MAGIC));
    clack_write_u16_le(out + 4, SEGLOG_FILE_VERSION);
    clack_write_u16_le(out + 6, 0u);
    clack_write_u64_le(out + 8, channel_id);
    clack_write_u32_le(out + 16, seq);
    clack_write_u32_le(out + 20, 0u);
    clack_write_u32_le(out + 24, 0u);
    uint32_t crc = crc32_compute(out, SEGLOG_FILE_HEADER_BYTES - 4u);
    clack_write_u32_le(out + 28, crc);
}

static bool seg_validate_file_header(const uint8_t hdr[SEGLOG_FILE_HEADER_BYTES],
                                     uint64_t expect_channel_id, uint32_t expect_seq) {
    if (memcmp(hdr, SEGLOG_FILE_MAGIC, sizeof(SEGLOG_FILE_MAGIC)) != 0) {
        return false;
    }
    if (clack_read_u16_le(hdr + 4) != SEGLOG_FILE_VERSION || clack_read_u16_le(hdr + 6) != 0u) {
        return false;
    }
    if (clack_read_u64_le(hdr + 8) != expect_channel_id ||
        clack_read_u32_le(hdr + 16) != expect_seq) {
        return false;
    }
    if (clack_read_u32_le(hdr + 20) != 0u || clack_read_u32_le(hdr + 24) != 0u) {
        return false;
    }
    uint32_t expected_crc = crc32_compute(hdr, SEGLOG_FILE_HEADER_BYTES - 4u);
    return clack_read_u32_le(hdr + 28) == expected_crc;
}

static bool seg_bytes_all_zero(const uint8_t *p, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (p[i] != 0u) {
            return false;
        }
    }
    return true;
}

// Parses one record header + payload view directly from an mmap'd region.
// When `verify_crc` is true (boot recovery), verifies the trailing IEEE CRC-32.
static bool seg_decode_record(const uint8_t *base, uint64_t limit_bytes, uint64_t offset,
                              uint64_t channel_id, bool verify_crc, SegRecordView *out_view,
                              uint64_t *out_rec_size) {
    if (offset > limit_bytes || limit_bytes - offset < SEGLOG_RECORD_OVERHEAD) {
        return false;
    }
    const uint8_t *p = base + offset;
    if (clack_read_u32_le(p) != SEGLOG_RECORD_MAGIC) {
        return false;
    }
    uint32_t payload_len = clack_read_u32_le(p + 4);
    if (payload_len == 0 || payload_len > CLACK_MAX_FRAME_SIZE) {
        return false;
    }
    uint64_t rec_size = (uint64_t)SEGLOG_RECORD_OVERHEAD + (uint64_t)payload_len;
    if (rec_size > limit_bytes - offset) {
        return false;
    }
    uint8_t opcode = p[8];
    uint8_t frame_flags = p[9];
    uint16_t reserved = clack_read_u16_le(p + 10);
    if (reserved != 0u || (frame_flags & ~PROTO_FLAG_KNOWN_MASK) != 0u) {
        return false;
    }
    uint64_t message_id = clack_read_u64_le(p + 12);
    if (message_id == 0) {
        return false;
    }
    if (verify_crc) {
        uint32_t computed = crc32_compute(p, SEGLOG_RECORD_HEADER_BYTES + (size_t)payload_len);
        uint32_t stored = clack_read_u32_le(p + SEGLOG_RECORD_HEADER_BYTES + payload_len);
        if (computed != stored) {
            return false;
        }
    }
    out_view->channel_id = channel_id;
    out_view->message_id = message_id;
    out_view->author_id = clack_read_u64_le(p + 20);
    out_view->timestamp_ms = (int64_t)clack_read_u64_le(p + 28);
    out_view->opcode = opcode;
    out_view->frame_flags = frame_flags;
    out_view->payload = bytes_make(p + SEGLOG_RECORD_HEADER_BYTES, (size_t)payload_len);
    *out_rec_size = rec_size;
    return true;
}

// ===========================================================================
// Segment creation, sealing & boot recovery
// ===========================================================================

static ErrCode seg_create_new(SegmentLog *log, uint64_t channel_id, uint32_t seq,
                              SegFile *out_seg) {
    char path[SEGLOG_PATH_BYTES];
    ErrCode err = seg_build_path(log, channel_id, seq, path);
    if (err != ERR_OK) {
        return err;
    }
    int fd = plat_open(path, O_RDWR | O_CREAT | O_EXCL | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC,
                       PLAT_MODE_PRIVATE_FILE);
    if (fd < 0) {
        return ERR_IO;
    }
    uint8_t hdr[SEGLOG_FILE_HEADER_BYTES];
    seg_encode_file_header(channel_id, seq, hdr);
    err = seg_pwrite_all(fd, hdr, sizeof(hdr), 0u);
    if (err != ERR_OK) {
        plat_close(fd);
        plat_unlink(path);
        return err;
    }
    SegFile seg = {
        .seq = seq,
        .fd = fd,
        .valid_bytes = SEGLOG_FILE_HEADER_BYTES,
    };
    err = seg_ensure_mapped(log, &seg, SEGLOG_FILE_HEADER_BYTES);
    if (err != ERR_OK) {
        seg_file_destroy(&seg, false);
        plat_unlink(path);
        return err;
    }
    *out_seg = seg;
    return ERR_OK;
}

static ErrCode seg_seal_active(SegFile *seg) {
    if (seg->is_sealed) {
        return ERR_OK;
    }
    seg_unmap(seg);
    if (plat_ftruncate(seg->fd, seg->valid_bytes) < 0 || plat_fsync(seg->fd) < 0) {
        return ERR_IO;
    }
    seg->is_sealed = true;
    return seg_remap(seg, (size_t)seg->valid_bytes);
}

typedef struct {
    uint64_t channel_id;
    uint32_t seq;
} DiscoveredSeg;

static int seg_discovered_cmp(const void *a, const void *b) {
    const DiscoveredSeg *da = (const DiscoveredSeg *)a;
    const DiscoveredSeg *db = (const DiscoveredSeg *)b;
    if (da->channel_id != db->channel_id) {
        return (da->channel_id < db->channel_id) ? -1 : 1;
    }
    if (da->seq != db->seq) {
        return (da->seq < db->seq) ? -1 : 1;
    }
    return 0;
}

// Scans one segment file sequentially on boot, verifying CRC32 on every record,
// rebuilding its sparse index, and truncating any torn tail or zero padding.
static ErrCode seg_recover_one(SegmentLog *log, const DiscoveredSeg *disc,
                               SegBootVisitor on_boot_record, void *boot_ctx) {
    char path[SEGLOG_PATH_BYTES];
    ErrCode err = seg_build_path(log, disc->channel_id, disc->seq, path);
    if (err != ERR_OK) {
        return err;
    }
    int fd = plat_open(path, O_RDWR | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC, 0);
    if (fd < 0) {
        return ERR_IO;
    }
    PlatStat st = {0};
    if (plat_fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
        plat_close(fd);
        return ERR_IO;
    }
    uint64_t file_size = (uint64_t)st.st_size;
    if (file_size < SEGLOG_FILE_HEADER_BYTES || file_size > (uint64_t)SIZE_MAX) {
        LOG_WARN("segment recovery: removing truncated header file %s (%llu bytes)", path,
                 (unsigned long long)file_size);
        plat_close(fd);
        plat_unlink(path);
        log->recovered_truncations++;
        return ERR_OK;
    }
    SegFile seg = {.seq = disc->seq, .fd = fd, .valid_bytes = SEGLOG_FILE_HEADER_BYTES};
    err = seg_remap(&seg, (size_t)file_size);
    if (err != ERR_OK) {
        seg_file_destroy(&seg, false);
        return err;
    }
    if (!seg_validate_file_header(seg.map, disc->channel_id, disc->seq)) {
        LOG_WARN("segment recovery: removing corrupt header file %s", path);
        seg_file_destroy(&seg, false);
        plat_unlink(path);
        log->recovered_truncations++;
        return ERR_OK;
    }
    SegChannel *ch = NULL;
    err = seg_get_or_create_channel(log, disc->channel_id, &ch);
    if (err != ERR_OK) {
        seg_file_destroy(&seg, false);
        return err;
    }
    uint64_t offset = SEGLOG_FILE_HEADER_BYTES;
    while (offset < file_size) {
        SegRecordView rec = {0};
        uint64_t rec_size = 0;
        bool valid = seg_decode_record(seg.map, file_size, offset, disc->channel_id, true, &rec,
                                       &rec_size) &&
                     rec.message_id > ch->last_msg_id;
        if (!valid) {
            // Distinguish clean preallocated zero-padding (abrupt SIGKILL between
            // appends) from a torn/corrupted record tail.
            if (!seg_bytes_all_zero(seg.map + offset, (size_t)(file_size - offset))) {
                LOG_WARN("segment recovery: truncating corrupt tail in %s at offset %llu "
                         "(file size %llu)",
                         path, (unsigned long long)offset, (unsigned long long)file_size);
                log->recovered_truncations++;
            }
            break;
        }
        if ((seg.record_count % SEGLOG_INDEX_STRIDE) == 0u) {
            err = seg_index_push(&seg, rec.message_id, offset);
            if (err != ERR_OK) {
                seg_file_destroy(&seg, false);
                return err;
            }
        }
        if (seg.record_count == 0u) {
            seg.min_msg_id = rec.message_id;
        }
        seg.max_msg_id = rec.message_id;
        seg.record_count++;
        ch->last_msg_id = rec.message_id;
        if (rec.message_id > log->max_message_id) {
            log->max_message_id = rec.message_id;
        }
        log->total_records++;
        log->total_bytes += rec_size;
        if (on_boot_record != NULL) {
            on_boot_record(rec.author_id, rec_size, boot_ctx);
        }
        offset += rec_size;
    }
    seg.valid_bytes = offset;
    if (offset < file_size) {
        seg_unmap(&seg);
        if (plat_ftruncate(seg.fd, offset) < 0 || plat_fsync(seg.fd) < 0) {
            seg_file_destroy(&seg, false);
            return ERR_IO;
        }
        err = seg_remap(&seg, (size_t)offset);
        if (err != ERR_OK) {
            seg_file_destroy(&seg, false);
            return err;
        }
    }
    if (seg.record_count == 0u) {
        // No valid records in this segment (e.g. crash before first append).
        // Remove the empty file so every recovered segment has strictly
        // increasing [min_msg_id, max_msg_id] ranges.
        seg_file_destroy(&seg, false);
        plat_unlink(path);
        return ERR_OK;
    }
    if (ch->seg_count > 0) {
        ch->segments[ch->seg_count - 1u].is_sealed = true;
    }
    err = seg_channel_push_file(ch, &seg);
    if (err != ERR_OK) {
        seg_file_destroy(&seg, false);
        return err;
    }
    return ERR_OK;
}

// A compaction interrupted by a crash leaves "<segment>.tmp"; the segment
// itself is intact, so the temp file is simply removed.
static void seg_remove_stale_tmp(const SegmentLog *log, const char *name) {
    size_t len = strlen(name);
    uint64_t ch_id = 0;
    uint32_t seq = 0;
    char base[SEGLOG_NAME_LEN + 1u];
    if (len != SEGLOG_NAME_LEN + 4u || memcmp(name + SEGLOG_NAME_LEN, ".tmp", 4) != 0) {
        return;
    }
    memcpy(base, name, SEGLOG_NAME_LEN);
    base[SEGLOG_NAME_LEN] = '\0';
    char path[SEGLOG_PATH_BYTES];
    if (seg_parse_filename(base, &ch_id, &seq) && seg_build_path(log, ch_id, seq, path) == ERR_OK) {
        size_t plen = strlen(path);
        if (plen + 4u < sizeof(path)) {
            memcpy(path + plen, ".tmp", 5);
            plat_unlink(path);
        }
    }
}

static ErrCode seg_scan_directory(SegmentLog *log, SegBootVisitor on_boot_record, void *boot_ctx) {
    PlatDir *dir = NULL;
    if (plat_dir_open(log->dir, &dir) != ERR_OK) {
        return ERR_IO;
    }
    DiscoveredSeg *list = NULL;
    size_t count = 0;
    size_t cap = 0;
    ErrCode err = ERR_OK;
    const char *name = NULL;
    while ((name = plat_dir_next(dir)) != NULL) {
        uint64_t ch_id = 0;
        uint32_t seq = 0;
        if (!seg_parse_filename(name, &ch_id, &seq)) {
            seg_remove_stale_tmp(log, name);
            continue;
        }
        if (count == cap) {
            size_t new_cap = (cap == 0) ? 16u : (cap * 2u);
            DiscoveredSeg *grown = realloc(list, new_cap * sizeof(DiscoveredSeg));
            if (grown == NULL) {
                err = ERR_OUT_OF_MEMORY;
                break;
            }
            list = grown;
            cap = new_cap;
        }
        list[count++] = (DiscoveredSeg){.channel_id = ch_id, .seq = seq};
    }
    plat_dir_close(&dir);
    if (err == ERR_OK && count > 1) {
        qsort(list, count, sizeof(DiscoveredSeg), seg_discovered_cmp);
    }
    for (size_t i = 0; i < count && err == ERR_OK; i++) {
        err = seg_recover_one(log, &list[i], on_boot_record, boot_ctx);
    }
    free(list);
    return err;
}

// ===========================================================================
// Public lifecycle
// ===========================================================================

// Part 22: only one process may own a segment directory. Two writers would
// interleave appends and truncate each other's "torn" tails on recovery, and
// an offline export racing a live hub would read half-written segments.
static ErrCode seg_lock_directory(SegmentLog *log) {
    char path[SEGLOG_PATH_BYTES];
    int n = snprintf(path, sizeof(path), "%s/.lock", log->dir);
    if (n < 0 || (size_t)n >= sizeof(path)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    int fd = plat_open(path, O_RDWR | O_CREAT | PLAT_O_CLOEXEC | PLAT_O_NOFOLLOW, 0600);
    if (fd < 0) {
        return ERR_IO;
    }
    if (plat_lock_exclusive(fd) != 0) {
        LOG_ERROR("segment directory %s is in use by another process (is the hub running?)", log->dir);
        plat_close(fd);
        return ERR_BUSY;
    }
    log->lock_fd = fd;
    return ERR_OK;
}

ErrCode seglog_open(const SegLogConfig *config, SegBootVisitor on_boot_record, void *boot_ctx,
                    SegmentLog **out_log) {
    if (config == NULL || out_log == NULL || config->dir == NULL || config->dir[0] == '\0') {
        return ERR_INVALID_ARG;
    }
    if (config->max_segment_bytes != 0 && config->max_segment_bytes < SEGLOG_MIN_MAX_BYTES) {
        return ERR_INVALID_ARG;
    }
    size_t dir_len = strlen(config->dir);
    if (dir_len + 1u + SEGLOG_NAME_LEN + 1u > SEGLOG_PATH_BYTES) {
        return ERR_BUFFER_TOO_SMALL;
    }
    if (plat_mkdir_private(config->dir) < 0 && errno != EEXIST) {
        LOG_ERROR("could not create segment directory %s (errno %d)", config->dir, errno);
        return ERR_IO;
    }
    PlatStat st = {0};
    if (plat_stat(config->dir, &st) < 0 || !S_ISDIR(st.st_mode)) {
        return ERR_IO;
    }
    plat_chmod_private_dir(config->dir);

    SegmentLog *log = calloc(1, sizeof(*log));
    if (log == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(log->dir, config->dir, dir_len + 1u);
    log->lock_fd = -1;
    ErrCode lock_err = seg_lock_directory(log);
    if (lock_err != ERR_OK) {
        seglog_close(&log);
        return lock_err;
    }
    log->max_segment_bytes = (config->max_segment_bytes != 0) ? config->max_segment_bytes
                                                              : SEGLOG_DEFAULT_MAX_BYTES;
    log->sync_on_append = config->sync_on_append;
    log->page_size = plat_page_size();
    log->write_buf = malloc(SEGLOG_WRITE_BUF_CAP);
    if (log->write_buf == NULL) {
        seglog_close(&log);
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = seg_scan_directory(log, on_boot_record, boot_ctx);
    if (err != ERR_OK) {
        seglog_close(&log);
        return err;
    }
    *out_log = log;
    return ERR_OK;
}

void seglog_close(SegmentLog **log_ptr) {
    if (log_ptr == NULL || *log_ptr == NULL) {
        return;
    }
    SegmentLog *log = *log_ptr;
    for (size_t c = 0; c < log->channel_count; c++) {
        SegChannel *ch = &log->channels[c];
        for (size_t s = 0; s < ch->seg_count; s++) {
            seg_file_destroy(&ch->segments[s], true);
        }
        free(ch->segments);
        ch->segments = NULL;
    }
    free(log->channels);
    log->channels = NULL;
    free(log->write_buf);
    log->write_buf = NULL;
    if (log->lock_fd >= 0) {
        plat_close(log->lock_fd);  // Releases the directory lock.
        log->lock_fd = -1;
    }
    free(log);
    *log_ptr = NULL;
}

// ===========================================================================
// Append
// ===========================================================================

static ErrCode seg_prepare_active(SegmentLog *log, SegChannel *ch, uint64_t rec_size,
                                  SegFile **out_active) {
    if (ch->seg_count == 0) {
        SegFile fresh = {0};
        ErrCode err = seg_create_new(log, ch->channel_id, 0u, &fresh);
        if (err != ERR_OK) {
            return err;
        }
        err = seg_channel_push_file(ch, &fresh);
        if (err != ERR_OK) {
            seg_file_destroy(&fresh, false);
            return err;
        }
        *out_active = &ch->segments[ch->seg_count - 1u];
        return ERR_OK;
    }
    SegFile *active = &ch->segments[ch->seg_count - 1u];
    // Rotate when adding this record would exceed max_segment_bytes, as long as
    // the current segment already holds at least one record.
    if (active->record_count > 0 && active->valid_bytes + rec_size > log->max_segment_bytes) {
        ErrCode err = seg_seal_active(active);
        if (err != ERR_OK) {
            return err;
        }
        SegFile next = {0};
        err = seg_create_new(log, ch->channel_id, active->seq + 1u, &next);
        if (err != ERR_OK) {
            return err;
        }
        err = seg_channel_push_file(ch, &next);
        if (err != ERR_OK) {
            seg_file_destroy(&next, false);
            return err;
        }
        active = &ch->segments[ch->seg_count - 1u];
    }
    *out_active = active;
    return ERR_OK;
}

ErrCode seglog_append(SegmentLog *log, uint64_t channel_id, uint64_t message_id, uint64_t author_id,
                      int64_t timestamp_ms, uint8_t opcode, uint8_t frame_flags,
                      ByteSlice payload) {
    if (log == NULL || channel_id == 0 || message_id == 0 || payload.ptr == NULL ||
        payload.len == 0 || payload.len > CLACK_MAX_FRAME_SIZE ||
        (frame_flags & ~PROTO_FLAG_KNOWN_MASK) != 0u) {
        return ERR_INVALID_ARG;
    }
    SegChannel *ch = NULL;
    ErrCode err = seg_get_or_create_channel(log, channel_id, &ch);
    if (err != ERR_OK) {
        return err;
    }
    if (message_id <= ch->last_msg_id) {
        return ERR_INVALID_ARG;
    }
    uint64_t rec_size = (uint64_t)SEGLOG_RECORD_OVERHEAD + (uint64_t)payload.len;
    SegFile *active = NULL;
    err = seg_prepare_active(log, ch, rec_size, &active);
    if (err != ERR_OK) {
        return err;
    }
    uint64_t write_offset = active->valid_bytes;
    err = seg_ensure_mapped(log, active, write_offset + rec_size);
    if (err != ERR_OK) {
        return err;
    }
    // Assemble header + opaque payload + CRC32 in one contiguous buffer so
    // pwrite commits the whole record in a single syscall.
    uint8_t *buf = log->write_buf;
    clack_write_u32_le(buf + 0, SEGLOG_RECORD_MAGIC);
    clack_write_u32_le(buf + 4, (uint32_t)payload.len);
    buf[8] = opcode;
    buf[9] = frame_flags;
    clack_write_u16_le(buf + 10, 0u);
    clack_write_u64_le(buf + 12, message_id);
    clack_write_u64_le(buf + 20, author_id);
    clack_write_u64_le(buf + 28, (uint64_t)timestamp_ms);
    memcpy(buf + SEGLOG_RECORD_HEADER_BYTES, payload.ptr, payload.len);
    uint32_t crc = crc32_compute(buf, SEGLOG_RECORD_HEADER_BYTES + payload.len);
    clack_write_u32_le(buf + SEGLOG_RECORD_HEADER_BYTES + payload.len, crc);

    err = seg_pwrite_all(active->fd, buf, (size_t)rec_size, write_offset);
    if (err != ERR_OK) {
        return err;
    }
    if (log->sync_on_append && plat_fsync(active->fd) < 0) {
        return ERR_IO;
    }
    if ((active->record_count % SEGLOG_INDEX_STRIDE) == 0u) {
        err = seg_index_push(active, message_id, write_offset);
        if (err != ERR_OK) {
            return err;
        }
    }
    if (active->record_count == 0u) {
        active->min_msg_id = message_id;
    }
    active->max_msg_id = message_id;
    active->record_count++;
    active->valid_bytes = write_offset + rec_size;
    ch->last_msg_id = message_id;
    if (message_id > log->max_message_id) {
        log->max_message_id = message_id;
    }
    log->total_records++;
    log->total_bytes += rec_size;
    return ERR_OK;
}

// ===========================================================================
// Sparse-index binary search & mmap range reads
// ===========================================================================

// Returns the file offset of the last sparse index entry with message_id <= target,
// or SEGLOG_FILE_HEADER_BYTES if target precedes the first indexed entry.
static uint64_t seg_sparse_start_offset(const SegFile *seg, uint64_t target_id) {
    if (seg->index_count == 0 || target_id < seg->index[0].message_id) {
        return SEGLOG_FILE_HEADER_BYTES;
    }
    size_t lo = 0;
    size_t hi = seg->index_count;
    while (lo + 1u < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        if (seg->index[mid].message_id <= target_id) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return seg->index[lo].file_offset;
}

// First segment index whose max_msg_id > after_id (binary search).
static size_t seg_find_first_segment(const SegChannel *ch, uint64_t after_id) {
    size_t hi = ch->seg_count;
    while (hi > 0 && ch->segments[hi - 1u].record_count == 0u) {
        hi--;
    }
    size_t lo = 0;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        if (ch->segments[mid].max_msg_id <= after_id) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo;
}

ErrCode seglog_visit_after(const SegmentLog *log, uint64_t channel_id, uint64_t after_id,
                           uint32_t limit, SegRecordVisitor visit, void *userdata) {
    if (log == NULL || channel_id == 0 || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    if (limit == 0) {
        return ERR_OK;
    }
    bool found = false;
    size_t ch_pos = seg_find_channel_pos(log, channel_id, &found);
    if (!found) {
        return ERR_OK;
    }
    const SegChannel *ch = &log->channels[ch_pos];
    if (after_id >= ch->last_msg_id) {
        return ERR_OK;
    }
    uint32_t visited = 0;
    size_t first_seg = seg_find_first_segment(ch, after_id);
    for (size_t s = first_seg; s < ch->seg_count && visited < limit; s++) {
        const SegFile *seg = &ch->segments[s];
        if (seg->record_count == 0u || seg->map == NULL) {
            continue;
        }
        uint64_t offset = (after_id >= seg->min_msg_id) ? seg_sparse_start_offset(seg, after_id)
                                                        : SEGLOG_FILE_HEADER_BYTES;
        while (offset < seg->valid_bytes && visited < limit) {
            SegRecordView rec = {0};
            uint64_t rec_size = 0;
            if (!seg_decode_record(seg->map, seg->valid_bytes, offset, channel_id, false, &rec,
                                   &rec_size)) {
                return ERR_INTEGRITY;
            }
            offset += rec_size;
            if (rec.message_id <= after_id) {
                continue;
            }
            visited++;
            if (!visit(&rec, userdata)) {
                return ERR_OK;
            }
        }
    }
    return ERR_OK;
}

bool seglog_has_message(const SegmentLog *log, uint64_t channel_id, uint64_t message_id) {
    if (log == NULL || channel_id == 0 || message_id == 0) {
        return false;
    }
    bool found = false;
    size_t ch_pos = seg_find_channel_pos(log, channel_id, &found);
    if (!found) {
        return false;
    }
    const SegChannel *ch = &log->channels[ch_pos];
    if (message_id > ch->last_msg_id) {
        return false;
    }
    size_t seg_idx = seg_find_first_segment(ch, message_id - 1u);
    if (seg_idx >= ch->seg_count) {
        return false;
    }
    const SegFile *seg = &ch->segments[seg_idx];
    if (seg->record_count == 0u || seg->map == NULL || message_id < seg->min_msg_id ||
        message_id > seg->max_msg_id) {
        return false;
    }
    uint64_t offset = seg_sparse_start_offset(seg, message_id);
    while (offset < seg->valid_bytes) {
        SegRecordView rec = {0};
        uint64_t rec_size = 0;
        if (!seg_decode_record(seg->map, seg->valid_bytes, offset, channel_id, false, &rec,
                               &rec_size)) {
            return false;
        }
        if (rec.message_id == message_id) {
            return true;
        }
        if (rec.message_id > message_id) {
            return false;
        }
        offset += rec_size;
    }
    return false;
}

// ===========================================================================
// Accessors
// ===========================================================================

uint64_t seglog_max_message_id(const SegmentLog *log) {
    return (log != NULL) ? log->max_message_id : 0u;
}

uint64_t seglog_total_records(const SegmentLog *log) {
    return (log != NULL) ? log->total_records : 0u;
}

uint64_t seglog_total_bytes(const SegmentLog *log) {
    return (log != NULL) ? log->total_bytes : 0u;
}

uint32_t seglog_recovered_truncations(const SegmentLog *log) {
    return (log != NULL) ? log->recovered_truncations : 0u;
}

// ===========================================================================
// Retention (Part 21): purge and compaction
// ===========================================================================
//
// Expired records are removed a whole segment at a time: a segment whose
// records have all expired is deleted; a segment holding both is rewritten
// with only the survivors (copied byte for byte, CRCs included) into a temp
// file that atomically replaces it. Message ids stay strictly increasing per
// channel, so readers and boot recovery are unaffected.

size_t seglog_channel_ids(const SegmentLog *log, uint64_t *out, size_t cap) {
    if (log == NULL || out == NULL) {
        return 0;
    }
    size_t n = 0;
    for (size_t c = 0; c < log->channel_count && n < cap; c++) {
        if (log->channels[c].seg_count > 0) {
            out[n++] = log->channels[c].channel_id;
        }
    }
    return n;
}

typedef struct {
    uint32_t expired;
    uint32_t surviving;
    uint64_t expired_bytes;
} SegPurgeScan;

// Counts (and shows the visitor) the records older than the cutoff.
static ErrCode seg_purge_scan(const SegFile *seg, uint64_t channel_id, int64_t cutoff_ms,
                              SegRecordVisitor on_removed, void *ctx, bool should_visit, SegPurgeScan *out) {
    uint64_t offset = SEGLOG_FILE_HEADER_BYTES;
    while (offset < seg->valid_bytes) {
        SegRecordView rec = {0};
        uint64_t rec_size = 0;
        if (!seg_decode_record(seg->map, seg->valid_bytes, offset, channel_id, false, &rec, &rec_size)) {
            return ERR_INTEGRITY;
        }
        if (rec.timestamp_ms < cutoff_ms) {
            out->expired++;
            out->expired_bytes += rec_size;
            if (should_visit && on_removed != NULL) {
                (void)on_removed(&rec, ctx);  // Every removed record is shown; no early stop.
            }
        } else {
            out->surviving++;
        }
        offset += rec_size;
    }
    return ERR_OK;
}

// Rebuilds a segment's counters and sparse index from its mapped bytes.
static ErrCode seg_reindex(SegFile *seg, uint64_t channel_id) {
    seg->index_count = 0;
    seg->record_count = 0;
    seg->min_msg_id = 0;
    seg->max_msg_id = 0;
    uint64_t offset = SEGLOG_FILE_HEADER_BYTES;
    while (offset < seg->valid_bytes) {
        SegRecordView rec = {0};
        uint64_t rec_size = 0;
        if (!seg_decode_record(seg->map, seg->valid_bytes, offset, channel_id, true, &rec, &rec_size)) {
            return ERR_INTEGRITY;
        }
        if ((seg->record_count % SEGLOG_INDEX_STRIDE) == 0u) {
            ErrCode err = seg_index_push(seg, rec.message_id, offset);
            if (err != ERR_OK) {
                return err;
            }
        }
        if (seg->record_count == 0u) {
            seg->min_msg_id = rec.message_id;
        }
        seg->max_msg_id = rec.message_id;
        seg->record_count++;
        offset += rec_size;
    }
    return ERR_OK;
}

// Writes the header and every surviving record of `seg` into a new file.
static ErrCode seg_write_survivors(const SegFile *seg, uint64_t channel_id, int64_t cutoff_ms, int fd,
                                   uint64_t *out_size) {
    uint8_t hdr[SEGLOG_FILE_HEADER_BYTES];
    seg_encode_file_header(channel_id, seg->seq, hdr);
    ErrCode err = seg_pwrite_all(fd, hdr, sizeof(hdr), 0u);
    uint64_t write_at = SEGLOG_FILE_HEADER_BYTES;
    uint64_t offset = SEGLOG_FILE_HEADER_BYTES;
    while (err == ERR_OK && offset < seg->valid_bytes) {
        SegRecordView rec = {0};
        uint64_t rec_size = 0;
        if (!seg_decode_record(seg->map, seg->valid_bytes, offset, channel_id, false, &rec, &rec_size)) {
            return ERR_INTEGRITY;
        }
        if (rec.timestamp_ms >= cutoff_ms) {
            err = seg_pwrite_all(fd, seg->map + offset, (size_t)rec_size, write_at);
            write_at += rec_size;
        }
        offset += rec_size;
    }
    if (err == ERR_OK && plat_fsync(fd) < 0) {
        err = ERR_IO;
    }
    *out_size = write_at;
    return err;
}

static ErrCode seg_compact(SegmentLog *log, uint64_t channel_id, SegFile *seg, int64_t cutoff_ms) {
    char path[SEGLOG_PATH_BYTES];
    char tmp[SEGLOG_PATH_BYTES];
    ErrCode err = seg_build_path(log, channel_id, seg->seq, path);
    int n = snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    if (err != ERR_OK || n <= 0 || (size_t)n >= sizeof(tmp)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    plat_unlink(tmp);  // A leftover from a crash mid-compaction.
    int fd = plat_open(tmp, O_RDWR | O_CREAT | O_EXCL | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC, PLAT_MODE_PRIVATE_FILE);
    if (fd < 0) {
        return ERR_IO;
    }
    uint64_t new_size = 0;
    err = seg_write_survivors(seg, channel_id, cutoff_ms, fd, &new_size);
    plat_close(fd);
    if (err != ERR_OK) {
        plat_unlink(tmp);
        return err;
    }
    // The old file stays valid until the rename: a crash before it loses nothing.
    seg_unmap(seg);
    plat_close(seg->fd);
    seg->fd = -1;
    if (plat_rename(tmp, path) < 0) {
        plat_unlink(tmp);
        seg->fd = plat_open(path, O_RDWR | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC, 0);
        if (seg->fd >= 0) {
            (void)seg_remap(seg, (size_t)seg->valid_bytes);  // Keep serving the old file.
        }
        return ERR_IO;
    }
    seg->fd = plat_open(path, O_RDWR | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC, 0);
    if (seg->fd < 0) {
        return ERR_IO;
    }
    seg->valid_bytes = new_size;
    err = seg_remap(seg, (size_t)new_size);
    return (err == ERR_OK) ? seg_reindex(seg, channel_id) : err;
}

static ErrCode seg_drop_file(SegmentLog *log, SegChannel *ch, size_t s) {
    char path[SEGLOG_PATH_BYTES];
    ErrCode err = seg_build_path(log, ch->channel_id, ch->segments[s].seq, path);
    if (err != ERR_OK) {
        return err;
    }
    seg_file_destroy(&ch->segments[s], false);
    if (plat_unlink(path) < 0) {
        LOG_WARN("retention: could not remove %s (errno %d)", path, errno);
    }
    if (s + 1u < ch->seg_count) {
        memmove(&ch->segments[s], &ch->segments[s + 1u], (ch->seg_count - s - 1u) * sizeof(SegFile));
    }
    ch->seg_count--;
    return ERR_OK;
}

ErrCode seglog_purge_before(SegmentLog *log, uint64_t channel_id, int64_t cutoff_ms, SegRecordVisitor on_removed,
                            void *ctx, SegPurgeReport *out_report) {
    if (log == NULL || channel_id == 0 || out_report == NULL) {
        return ERR_INVALID_ARG;
    }
    memset(out_report, 0, sizeof(*out_report));
    bool found = false;
    size_t pos = seg_find_channel_pos(log, channel_id, &found);
    if (!found) {
        return ERR_OK;
    }
    SegChannel *ch = &log->channels[pos];
    size_t s = 0;
    while (s < ch->seg_count) {
        SegFile *seg = &ch->segments[s];
        SegPurgeScan scan = {0};
        ErrCode err = (seg->map != NULL) ? seg_purge_scan(seg, channel_id, cutoff_ms, NULL, NULL, false, &scan)
                                         : ERR_OK;
        if (err != ERR_OK) {
            return err;
        }
        if (scan.expired == 0u) {
            s++;
            continue;
        }
        SegPurgeScan shown = {0};
        (void)seg_purge_scan(seg, channel_id, cutoff_ms, on_removed, ctx, true, &shown);
        err = (scan.surviving == 0u) ? seg_drop_file(log, ch, s) : seg_compact(log, channel_id, seg, cutoff_ms);
        if (err != ERR_OK) {
            return err;
        }
        out_report->records_removed += scan.expired;
        out_report->bytes_removed += scan.expired_bytes;
        log->total_records -= (scan.expired <= log->total_records) ? scan.expired : log->total_records;
        log->total_bytes -= (scan.expired_bytes <= log->total_bytes) ? scan.expired_bytes : log->total_bytes;
        if (scan.surviving == 0u) {
            out_report->files_removed++;  // The next segment slid into slot s.
        } else {
            out_report->files_compacted++;
            s++;
        }
    }
    return ERR_OK;
}
