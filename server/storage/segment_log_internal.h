#ifndef CLACK_SERVER_STORAGE_SEGMENT_LOG_INTERNAL_H
#define CLACK_SERVER_STORAGE_SEGMENT_LOG_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "net/protocol.h"
#include "platform/plat_fs.h"
#include "storage/segment_log.h"

#define SEGLOG_PATH_BYTES    1024u
#define SEGLOG_NAME_LEN      32u
#define SEGLOG_FILE_VERSION  1u
#define SEGLOG_RECORD_MAGIC  0x52454331u
#define SEGLOG_MAP_CHUNK     (64u * 1024u)
#define SEGLOG_WRITE_BUF_CAP (SEGLOG_RECORD_OVERHEAD + CLACK_MAX_FRAME_SIZE)

typedef struct {
    uint64_t message_id;
    uint64_t file_offset;
} SegIndexEntry;

typedef struct {
    uint32_t seq;
    int fd;
    PlatFileMap mapping;
    const uint8_t *map;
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
    SegChannel *channels;
    size_t channel_count;
    size_t channel_cap;
    uint64_t max_message_id;
    uint64_t total_records;
    uint64_t total_bytes;
    uint32_t recovered_truncations;
    uint8_t *write_buf;
    int lock_fd;
};

ErrCode seg_build_path(const SegmentLog *log, uint64_t channel_id, uint32_t seq,
                              char out[SEGLOG_PATH_BYTES]);
bool seg_parse_filename(const char *name, uint64_t *out_channel_id, uint32_t *out_seq);
ErrCode seg_pwrite_all(int fd, const uint8_t *buf, size_t len, uint64_t offset);
void seg_unmap(SegFile *seg);
ErrCode seg_remap(SegFile *seg, size_t new_size);
ErrCode seg_ensure_mapped(const SegmentLog *log, SegFile *seg, uint64_t needed_bytes);
ErrCode seg_index_push(SegFile *seg, uint64_t message_id, uint64_t file_offset);
ErrCode seg_account_record(SegmentLog *log, SegChannel *ch, SegFile *seg, uint64_t message_id, uint64_t offset,
                           uint64_t rec_size);
void seg_file_destroy(SegFile *seg, bool trim_tail);
size_t seg_find_channel_pos(const SegmentLog *log, uint64_t channel_id, bool *out_found);
ErrCode seg_get_or_create_channel(SegmentLog *log, uint64_t channel_id,
                                         SegChannel **out_ch);
ErrCode seg_channel_push_file(SegChannel *ch, const SegFile *file);
void seg_encode_file_header(uint64_t channel_id, uint32_t seq,
                                   uint8_t out[SEGLOG_FILE_HEADER_BYTES]);
bool seg_validate_file_header(const uint8_t hdr[SEGLOG_FILE_HEADER_BYTES],
                                     uint64_t expect_channel_id, uint32_t expect_seq);
bool seg_bytes_all_zero(const uint8_t *p, size_t len);
bool seg_decode_record(const uint8_t *base, uint64_t limit_bytes, uint64_t offset,
                              uint64_t channel_id, bool verify_crc, SegRecordView *out_view,
                              uint64_t *out_rec_size);
ErrCode seg_scan_directory(SegmentLog *log, SegBootVisitor on_boot_record, void *boot_ctx);

#endif
