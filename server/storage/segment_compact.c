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

typedef struct {
    uint32_t expired;
    uint32_t surviving;
    uint64_t expired_bytes;
} SegPurgeScan;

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
                (void)on_removed(&rec, ctx);
            }
        } else {
            out->surviving++;
        }
        offset += rec_size;
    }
    return ERR_OK;
}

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
    plat_unlink(tmp);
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
    seg_unmap(seg);
    plat_close(seg->fd);
    seg->fd = -1;
    if (plat_rename(tmp, path) < 0) {
        plat_unlink(tmp);
        seg->fd = plat_open(path, O_RDWR | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC, 0);
        if (seg->fd >= 0) {
            (void)seg_remap(seg, (size_t)seg->valid_bytes);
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
            out_report->files_removed++;
        } else {
            out_report->files_compacted++;
            s++;
        }
    }
    return ERR_OK;
}
