#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/crc32.h"
#include "core/endian.h"
#include "core/log.h"
#include "test_tmpdir.h"
#include "net/protocol.h"
#include "platform/plat_fs.h"
#include "storage/segment_log.h"
#include "storage/segment_log_internal.h"

#define FUZZ_SEG_CHANNEL   7u
#define FUZZ_SEG_MAX_FILES 4u

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

typedef struct {
    size_t start[FUZZ_SEG_MAX_FILES];
    size_t len[FUZZ_SEG_MAX_FILES];
    uint32_t count;
} FuzzSegFiles;

typedef struct {
    uint64_t records;
    uint64_t bytes;
    uint64_t last_id;
    bool is_ordered;
} FuzzSegWalk;

static char g_seg_dir[TEST_TMP_PATH_BYTES];
static bool g_seg_is_ready;

static void fuzz_seg_shutdown(void) {
    test_tmp_remove_dir(g_seg_dir);
}

static bool fuzz_seg_start(void) {
    log_set_level(LOG_LEVEL_ERROR);
    if (!test_tmp_make_dir("seg", g_seg_dir)) {
        return false;
    }
    atexit(fuzz_seg_shutdown);
    return true;
}

static void fuzz_seg_split(const uint8_t *data, size_t size, FuzzSegFiles *out) {
    *out = (FuzzSegFiles){0};
    size_t start = 0;
    for (size_t i = 4; i + 4u <= size && out->count + 1u < FUZZ_SEG_MAX_FILES; i++) {
        if (memcmp(&data[i], "CSEG", 4) == 0) {
            out->start[out->count] = start;
            out->len[out->count] = i - start;
            out->count++;
            start = i;
        }
    }
    out->start[out->count] = start;
    out->len[out->count] = size - start;
    out->count++;
}

static void fuzz_seg_fix_crcs(uint8_t *file, size_t len, uint32_t seq) {
    if (len >= SEGLOG_FILE_HEADER_BYTES) {
        seg_encode_file_header(FUZZ_SEG_CHANNEL, seq, file);
    }
    size_t offset = SEGLOG_FILE_HEADER_BYTES;
    while (offset <= len && len - offset >= SEGLOG_RECORD_OVERHEAD) {
        uint32_t payload_len = clack_read_u32_le(&file[offset + 4u]);
        if (payload_len == 0 || payload_len > len - offset - SEGLOG_RECORD_OVERHEAD) {
            return;
        }
        size_t covered = SEGLOG_RECORD_HEADER_BYTES + (size_t)payload_len;
        clack_write_u32_le(&file[offset + covered], crc32_compute(&file[offset], covered));
        offset += covered + SEGLOG_RECORD_CRC_BYTES;
    }
}

static bool fuzz_seg_write_file(uint32_t seq, const uint8_t *bytes, size_t len) {
    char path[TEST_TMP_PATH_BYTES + 40u];
    int n = snprintf(path, sizeof(path), "%s/ch-%016llx-%08x.seg", g_seg_dir, (unsigned long long)FUZZ_SEG_CHANNEL,
                     (unsigned)seq);
    if (n <= 0 || (size_t)n >= sizeof(path)) {
        return false;
    }
    int fd = plat_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        return false;
    }
    size_t done = 0;
    while (done < len) {
        ssize_t w = plat_write(fd, &bytes[done], len - done);
        if (w <= 0) {
            break;
        }
        done += (size_t)w;
    }
    plat_close(fd);
    return done == len;
}

static bool fuzz_seg_visit(const SegRecordView *rec, void *userdata) {
    FuzzSegWalk *walk = userdata;
    if (rec->channel_id != FUZZ_SEG_CHANNEL || rec->message_id <= walk->last_id || rec->payload.len == 0 ||
        rec->payload.len > CLACK_MAX_FRAME_SIZE) {
        walk->is_ordered = false;
        return false;
    }
    walk->last_id = rec->message_id;
    walk->records++;
    walk->bytes += seglog_record_size(rec->payload.len);
    return true;
}

static FuzzSegWalk fuzz_seg_walk(const SegmentLog *log) {
    FuzzSegWalk walk = {.is_ordered = true};
    if (seglog_visit_after(log, FUZZ_SEG_CHANNEL, 0, UINT32_MAX, fuzz_seg_visit, &walk) != ERR_OK) {
        walk.is_ordered = false;
    }
    return walk;
}

static void fuzz_seg_check_open(const SegmentLog *log, const FuzzSegWalk *walk) {
    if (!walk->is_ordered || walk->records != seglog_total_records(log) ||
        walk->bytes != seglog_total_bytes(log) || walk->last_id != seglog_max_message_id(log)) {
        __builtin_trap();
    }
    if (walk->records > 0 && !seglog_has_message(log, FUZZ_SEG_CHANNEL, walk->last_id)) {
        __builtin_trap();
    }
}

static void fuzz_seg_append_and_reopen(const SegLogConfig *cfg, SegmentLog **log, const FuzzSegWalk *before) {
    static const uint8_t payload[] = "fuzz-append";
    uint64_t next_id = before->last_id + 1u;
    ErrCode err = seglog_append(*log, FUZZ_SEG_CHANNEL, next_id, 1u, 1, (uint8_t)PACKET_MESSAGE, PROTO_FLAG_E2EE,
                                bytes_make(payload, sizeof(payload)));
    if (err != ERR_OK) {
        __builtin_trap();
    }
    seglog_close(log);
    if (seglog_open(cfg, NULL, NULL, log) != ERR_OK || seglog_recovered_truncations(*log) != 0u) {
        __builtin_trap();
    }
    FuzzSegWalk after = fuzz_seg_walk(*log);
    fuzz_seg_check_open(*log, &after);
    if (after.records != before->records + 1u || after.last_id != next_id) {
        __builtin_trap();
    }
}

static void fuzz_seg_run(const uint8_t *data, const FuzzSegFiles *files) {
    test_tmp_clear_dir(g_seg_dir, 0);
    for (uint32_t i = 0; i < files->count; i++) {
        if (!fuzz_seg_write_file(i, &data[files->start[i]], files->len[i])) {
            return;
        }
    }
    SegLogConfig cfg = {.dir = g_seg_dir, .max_segment_bytes = SEGLOG_MIN_MAX_BYTES};
    SegmentLog *log = NULL;
    if (seglog_open(&cfg, NULL, NULL, &log) != ERR_OK) {
        __builtin_trap();
    }
    FuzzSegWalk walk = fuzz_seg_walk(log);
    fuzz_seg_check_open(log, &walk);
    if (walk.last_id < UINT64_MAX) {
        fuzz_seg_append_and_reopen(&cfg, &log, &walk);
    }
    seglog_close(&log);
}

static void fuzz_seg_run_fixed(const uint8_t *data, size_t size) {
    uint8_t *copy = malloc(size);
    if (copy == NULL) {
        return;
    }
    memcpy(copy, data, size);
    FuzzSegFiles files = {0};
    fuzz_seg_split(copy, size, &files);
    for (uint32_t i = 0; i < files.count; i++) {
        fuzz_seg_fix_crcs(&copy[files.start[i]], files.len[i], i);
    }
    fuzz_seg_run(copy, &files);
    free(copy);
    copy = NULL;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!g_seg_is_ready) {
        g_seg_is_ready = fuzz_seg_start();
    }
    if (!g_seg_is_ready) {
        __builtin_trap();
    }
    if (size == 0) {
        return 0;
    }
    FuzzSegFiles files = {0};
    fuzz_seg_split(data, size, &files);
    fuzz_seg_run(data, &files);
    fuzz_seg_run_fixed(data, size);
    return 0;
}
