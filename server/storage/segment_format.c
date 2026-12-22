#include "storage/segment_log.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "storage/segment_log_internal.h"
#include "core/crc32.h"
#include "core/endian.h"
#include "core/log.h"
#include "net/protocol.h"
#include "platform/plat_fs.h"

static const uint8_t SEGLOG_FILE_MAGIC[4] = {'C', 'S', 'E', 'G'};

size_t seglog_record_size(size_t payload_len) {
    return SEGLOG_RECORD_OVERHEAD + payload_len;
}

ErrCode seg_build_path(const SegmentLog *log, uint64_t channel_id, uint32_t seq,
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

bool seg_parse_filename(const char *name, uint64_t *out_channel_id, uint32_t *out_seq) {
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

ErrCode seg_pwrite_all(int fd, const uint8_t *buf, size_t len, uint64_t offset) {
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

void seg_unmap(SegFile *seg) {
    plat_unmap_file(&seg->mapping);
    seg->map = NULL;
    seg->mapped_bytes = 0;
}

ErrCode seg_remap(SegFile *seg, size_t new_size) {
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

ErrCode seg_ensure_mapped(const SegmentLog *log, SegFile *seg, uint64_t needed_bytes) {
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

void seg_encode_file_header(uint64_t channel_id, uint32_t seq,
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

bool seg_validate_file_header(const uint8_t hdr[SEGLOG_FILE_HEADER_BYTES],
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

bool seg_bytes_all_zero(const uint8_t *p, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (p[i] != 0u) {
            return false;
        }
    }
    return true;
}

bool seg_decode_record(const uint8_t *base, uint64_t limit_bytes, uint64_t offset,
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
