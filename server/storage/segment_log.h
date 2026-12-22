#ifndef CLACK_SERVER_SEGMENT_LOG_H
#define CLACK_SERVER_SEGMENT_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define SEGLOG_FILE_HEADER_BYTES   32u
#define SEGLOG_RECORD_HEADER_BYTES 36u
#define SEGLOG_RECORD_CRC_BYTES    4u
#define SEGLOG_RECORD_OVERHEAD     (SEGLOG_RECORD_HEADER_BYTES + SEGLOG_RECORD_CRC_BYTES)
#define SEGLOG_INDEX_STRIDE        16u
#define SEGLOG_DEFAULT_MAX_BYTES   (16u * 1024u * 1024u)
#define SEGLOG_MIN_MAX_BYTES       4096u

typedef struct SegmentLog SegmentLog;

typedef struct {
    const char *dir;
    uint64_t max_segment_bytes;
    bool sync_on_append;
} SegLogConfig;

typedef struct {
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t author_id;
    int64_t timestamp_ms;
    uint8_t opcode;
    uint8_t frame_flags;
    ByteSlice payload;
} SegRecordView;

typedef bool (*SegRecordVisitor)(const SegRecordView *record, void *userdata);

typedef void (*SegBootVisitor)(uint64_t author_id, uint64_t record_bytes, void *userdata);

ErrCode seglog_open(const SegLogConfig *config, SegBootVisitor on_boot_record, void *boot_ctx,
                    SegmentLog **out_log);

void seglog_close(SegmentLog **log);

size_t seglog_record_size(size_t payload_len);

ErrCode seglog_append(SegmentLog *log, uint64_t channel_id, uint64_t message_id, uint64_t author_id,
                      int64_t timestamp_ms, uint8_t opcode, uint8_t frame_flags, ByteSlice payload);

ErrCode seglog_visit_after(const SegmentLog *log, uint64_t channel_id, uint64_t after_id,
                           uint32_t limit, SegRecordVisitor visit, void *userdata);

bool seglog_has_message(const SegmentLog *log, uint64_t channel_id, uint64_t message_id);

typedef struct {
    uint64_t records_removed;
    uint64_t bytes_removed;
    uint32_t files_removed;
    uint32_t files_compacted;
} SegPurgeReport;

ErrCode seglog_purge_before(SegmentLog *log, uint64_t channel_id, int64_t cutoff_ms, SegRecordVisitor on_removed,
                            void *ctx, SegPurgeReport *out_report);
size_t seglog_channel_ids(const SegmentLog *log, uint64_t *out, size_t cap);

uint64_t seglog_max_message_id(const SegmentLog *log);
uint64_t seglog_total_records(const SegmentLog *log);
uint64_t seglog_total_bytes(const SegmentLog *log);
uint32_t seglog_recovered_truncations(const SegmentLog *log);

#endif
