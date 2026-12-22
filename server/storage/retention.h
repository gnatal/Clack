#ifndef CLACK_SERVER_RETENTION_H
#define CLACK_SERVER_RETENTION_H

#include <stddef.h>
#include <stdint.h>

#include "storage/blob_store.h"
#include "core/err.h"
#include "storage/segment_log.h"
#include "storage/server_db.h"

#define RETENTION_DAY_MS        (24ll * 60 * 60 * 1000)
#define RETENTION_BLOB_GRACE_MS RETENTION_DAY_MS

typedef struct {
    uint64_t channel_id;
    uint32_t days;
} RetentionRule;

typedef struct {
    ServerDb *db;
    SegmentLog *seglog;
    BlobStore *blobs;
    int64_t now_ms;
    uint32_t default_days;
    const RetentionRule *rules;
    size_t rule_count;
    int64_t blob_grace_ms;
    void (*on_record_removed)(uint64_t author_id, uint64_t bytes, void *ctx);
    void (*on_blob_removed)(const uint64_t *owner_ids, size_t owner_count, uint64_t size, void *ctx);
    void *ctx;
} RetentionJob;

typedef struct {
    uint32_t channels_purged;
    uint64_t records_removed;
    uint64_t segment_bytes_removed;
    uint32_t segment_files_removed;
    uint32_t segments_compacted;
    uint32_t attachment_refs_removed;
    uint32_t blobs_removed;
    uint64_t blob_bytes_removed;
} RetentionReport;

uint32_t retention_days_for(const RetentionJob *job, uint64_t channel_id);
ErrCode retention_run(const RetentionJob *job, RetentionReport *out_report);

#endif
