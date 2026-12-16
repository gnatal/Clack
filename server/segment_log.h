#ifndef CLACK_SERVER_SEGMENT_LOG_H
#define CLACK_SERVER_SEGMENT_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Append-only mmap binary segment log for channel message history (Part 8).
//
// Each channel stores its opaque binary frames sequentially in rolling segment
// files (`ch-<channel_id_hex16>-<seq_hex08>.seg`) paired with an in-memory
// sparse index (`message_id -> file_offset`, one entry per SEGLOG_INDEX_STRIDE
// records). Historical scrollback (`seglog_visit_after`) performs a binary
// search on the sparse index and yields zero-copy ByteSlice views straight out
// of the mmap'd segment without SQLite query overhead or heap allocations.
//
// Crash safety: every record ends with an IEEE CRC-32 over its header and
// payload. On boot (`seglog_open`), every segment is validated sequentially;
// any torn/corrupt tail record or preallocated zero padding is truncated
// cleanly without losing prior committed history.
//
// Content agnostic: the storage engine treats record payloads as opaque bytes
// and never inspects or parses message contents.
//
// Threading: single-threaded (owned exclusively by the hub thread).

#define SEGLOG_FILE_HEADER_BYTES   32u
#define SEGLOG_RECORD_HEADER_BYTES 36u
#define SEGLOG_RECORD_CRC_BYTES    4u
#define SEGLOG_RECORD_OVERHEAD     (SEGLOG_RECORD_HEADER_BYTES + SEGLOG_RECORD_CRC_BYTES)
#define SEGLOG_INDEX_STRIDE        16u
#define SEGLOG_DEFAULT_MAX_BYTES   (16u * 1024u * 1024u)
#define SEGLOG_MIN_MAX_BYTES       4096u

typedef struct SegmentLog SegmentLog;

typedef struct {
    const char *dir;             // Segment directory (created mode 0700 if absent).
    uint64_t max_segment_bytes;  // 0 = SEGLOG_DEFAULT_MAX_BYTES; else >= SEGLOG_MIN_MAX_BYTES.
    bool sync_on_append;         // true = fsync every append; false = page cache + fsync on rotate/close.
} SegLogConfig;

// Zero-copy view of one persisted record directly inside an mmap'd segment.
// `payload.ptr` is valid for the duration of the visitor callback only.
typedef struct {
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t author_id;
    int64_t timestamp_ms;
    uint8_t opcode;
    uint8_t frame_flags;
    ByteSlice payload;
} SegRecordView;

// Return false to stop scanning early.
typedef bool (*SegRecordVisitor)(const SegRecordView *record, void *userdata);

// Invoked once per valid record recovered during seglog_open so the caller
// (hub) can reconstruct per-user storage quota totals in the same boot pass.
typedef void (*SegBootVisitor)(uint64_t author_id, uint64_t record_bytes, void *userdata);

// Opens (or creates) the segment directory, validates every segment's CRC32,
// truncates torn tails, and rebuilds the in-memory sparse indexes.
ErrCode seglog_open(const SegLogConfig *config, SegBootVisitor on_boot_record, void *boot_ctx,
                    SegmentLog **out_log);

// Trims preallocated tail padding, fsyncs active segments, unmaps and frees.
void seglog_close(SegmentLog **log);

// Exact on-disk byte size of a record carrying `payload_len` payload bytes.
// Used for per-user byte quota checks prior to disk append.
size_t seglog_record_size(size_t payload_len);

// Appends one opaque binary frame to `channel_id`'s active segment, rotating
// when max_segment_bytes is reached. `message_id` must be strictly greater
// than the channel's previous message_id.
ErrCode seglog_append(SegmentLog *log, uint64_t channel_id, uint64_t message_id, uint64_t author_id,
                      int64_t timestamp_ms, uint8_t opcode, uint8_t frame_flags, ByteSlice payload);

// Visits up to `limit` records in `channel_id` with message_id > after_id, in
// ascending message_id order, reading directly from mmap via the sparse index.
ErrCode seglog_visit_after(const SegmentLog *log, uint64_t channel_id, uint64_t after_id,
                           uint32_t limit, SegRecordVisitor visit, void *userdata);

// True if `message_id` exists in `channel_id` (O(log S + stride) mmap lookup).
bool seglog_has_message(const SegmentLog *log, uint64_t channel_id, uint64_t message_id);

// --- Retention (Part 21) ---
typedef struct {
    uint64_t records_removed;
    uint64_t bytes_removed;
    uint32_t files_removed;
    uint32_t files_compacted;
} SegPurgeReport;

// Removes every record of channel_id whose timestamp is before cutoff_ms:
// fully expired segments are deleted, mixed ones rewritten with only their
// survivors (atomic rename). on_removed (optional) sees each removed record
// first; its return value is ignored. Message ids keep increasing, so later
// appends are unaffected.
ErrCode seglog_purge_before(SegmentLog *log, uint64_t channel_id, int64_t cutoff_ms, SegRecordVisitor on_removed,
                            void *ctx, SegPurgeReport *out_report);
// The channels that hold at least one segment (up to cap); returns the count.
size_t seglog_channel_ids(const SegmentLog *log, uint64_t *out, size_t cap);

uint64_t seglog_max_message_id(const SegmentLog *log);
uint64_t seglog_total_records(const SegmentLog *log);
uint64_t seglog_total_bytes(const SegmentLog *log);
uint32_t seglog_recovered_truncations(const SegmentLog *log);

#endif
