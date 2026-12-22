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
