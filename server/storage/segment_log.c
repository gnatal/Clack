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

ErrCode seg_index_push(SegFile *seg, uint64_t message_id, uint64_t file_offset) {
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

void seg_file_destroy(SegFile *seg, bool trim_tail) {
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

size_t seg_find_channel_pos(const SegmentLog *log, uint64_t channel_id, bool *out_found) {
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

ErrCode seg_get_or_create_channel(SegmentLog *log, uint64_t channel_id,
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

ErrCode seg_channel_push_file(SegChannel *ch, const SegFile *file) {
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
        plat_close(log->lock_fd);
        log->lock_fd = -1;
    }
    free(log);
    *log_ptr = NULL;
}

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

ErrCode seg_account_record(SegmentLog *log, SegChannel *ch, SegFile *seg, uint64_t message_id, uint64_t offset,
                           uint64_t rec_size) {
    if ((seg->record_count % SEGLOG_INDEX_STRIDE) == 0u) {
        ErrCode err = seg_index_push(seg, message_id, offset);
        if (err != ERR_OK) {
            return err;
        }
    }
    if (seg->record_count == 0u) {
        seg->min_msg_id = message_id;
    }
    seg->max_msg_id = message_id;
    seg->record_count++;
    ch->last_msg_id = message_id;
    if (message_id > log->max_message_id) {
        log->max_message_id = message_id;
    }
    log->total_records++;
    log->total_bytes += rec_size;
    return ERR_OK;
}

typedef struct {
    uint64_t message_id;
    uint64_t author_id;
    int64_t timestamp_ms;
    uint8_t opcode;
    uint8_t frame_flags;
} SegRecordHead;

static void seg_encode_record(uint8_t *buf, const SegRecordHead *head, ByteSlice payload) {
    clack_write_u32_le(buf + 0, SEGLOG_RECORD_MAGIC);
    clack_write_u32_le(buf + 4, (uint32_t)payload.len);
    buf[8] = head->opcode;
    buf[9] = head->frame_flags;
    clack_write_u16_le(buf + 10, 0u);
    clack_write_u64_le(buf + 12, head->message_id);
    clack_write_u64_le(buf + 20, head->author_id);
    clack_write_u64_le(buf + 28, (uint64_t)head->timestamp_ms);
    memcpy(buf + SEGLOG_RECORD_HEADER_BYTES, payload.ptr, payload.len);
    uint32_t crc = crc32_compute(buf, SEGLOG_RECORD_HEADER_BYTES + payload.len);
    clack_write_u32_le(buf + SEGLOG_RECORD_HEADER_BYTES + payload.len, crc);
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
    SegRecordHead head = {.message_id = message_id, .author_id = author_id, .timestamp_ms = timestamp_ms,
                          .opcode = opcode, .frame_flags = frame_flags};
    seg_encode_record(log->write_buf, &head, payload);
    err = seg_pwrite_all(active->fd, log->write_buf, (size_t)rec_size, write_offset);
    if (err != ERR_OK) {
        return err;
    }
    if (log->sync_on_append && plat_fsync(active->fd) < 0) {
        return ERR_IO;
    }
    err = seg_account_record(log, ch, active, message_id, write_offset, rec_size);
    if (err == ERR_OK) {
        active->valid_bytes = write_offset + rec_size;
    }
    return err;
}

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
