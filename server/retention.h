#ifndef CLACK_SERVER_RETENTION_H
#define CLACK_SERVER_RETENTION_H

#include <stddef.h>
#include <stdint.h>

#include "blob_store.h"
#include "core/err.h"
#include "segment_log.h"
#include "server_db.h"

// Part 21: message retention and blob garbage collection.
//
//   1. Each channel's rule (its own, else the workspace default) gives a
//      cutoff; segment_log purges older records (whole segments deleted,
//      mixed ones compacted).
//   2. In channels that lost records, attachment rows (channel_blobs) that no
//      surviving record mentions any more are removed.
//   3. Blobs older than the grace period that nothing references any more
//      (no attachment, emote, avatar or scheduled message) are deleted from
//      disk and the database. Active references are never touched: the
//      reference check is a single SQL query over every kind of reference.
//
// The caller (hub thread, or a test) skips the whole run under legal hold.

#define RETENTION_DAY_MS        (24ll * 60 * 60 * 1000)
#define RETENTION_BLOB_GRACE_MS RETENTION_DAY_MS  // Uploads not yet sent are kept a day.

typedef struct {
    uint64_t channel_id;
    uint32_t days;  // PROTO_RETENTION_KEEP_FOREVER: never expires.
} RetentionRule;

typedef struct {
    ServerDb *db;
    SegmentLog *seglog;
    BlobStore *blobs;
    int64_t now_ms;
    uint32_t default_days;            // 0 = keep forever.
    const RetentionRule *rules;       // Per-channel overrides (any order).
    size_t rule_count;
    int64_t blob_grace_ms;            // 0 = RETENTION_BLOB_GRACE_MS.
    // Quota bookkeeping (optional): a removed record's author and size; a
    // removed blob's uploaders and size.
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

// The effective rule for a channel (0 = keep forever).
uint32_t retention_days_for(const RetentionJob *job, uint64_t channel_id);
ErrCode retention_run(const RetentionJob *job, RetentionReport *out_report);

#endif
