#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "net/protocol.h"
#include "platform/plat_fs.h"
#include "storage/segment_log.h"
#include "test_tmpdir.h"
#include "test_util.h"

#define CRASH_CHANNEL    3u
#define CRASH_PATH_BYTES (TEST_TMP_PATH_BYTES + 48u)

typedef struct {
    uint8_t *bytes;
    size_t len;
} FileBytes;

typedef struct {
    uint64_t count;
    uint64_t first_id;
    uint64_t last_id;
    bool is_intact;
} RecordWalk;

static void seg_path(const char *dir, uint32_t seq, char out[CRASH_PATH_BYTES]) {
    snprintf(out, CRASH_PATH_BYTES, "%s/ch-%016llx-%08x.seg", dir, (unsigned long long)CRASH_CHANNEL, (unsigned)seq);
}

static bool read_file(const char *path, FileBytes *out) {
    PlatStat st = {0};
    *out = (FileBytes){0};
    if (plat_stat(path, &st) != 0 || st.st_size <= 0) {
        return false;
    }
    out->len = (size_t)st.st_size;
    out->bytes = malloc(out->len);
    int fd = plat_open(path, O_RDONLY, 0);
    bool is_read = out->bytes != NULL && fd >= 0 && plat_pread(fd, out->bytes, out->len, 0) == (ssize_t)out->len;
    if (fd >= 0) {
        plat_close(fd);
    }
    return is_read;
}

static bool write_file(const char *path, const uint8_t *bytes, size_t len) {
    int fd = plat_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        return false;
    }
    bool is_written = len == 0 || plat_pwrite(fd, bytes, len, 0) == (ssize_t)len;
    plat_close(fd);
    return is_written;
}

static uint64_t file_size(const char *path) {
    PlatStat st = {0};
    return (plat_stat(path, &st) == 0 && st.st_size > 0) ? (uint64_t)st.st_size : 0u;
}

static size_t payload_for(uint64_t id, char out[64]) {
    int n = snprintf(out, 64, "record-%llu-padded-for-a-realistic-length", (unsigned long long)id);
    return (n > 0) ? (size_t)n : 0u;
}

static ErrCode append_id(SegmentLog *log, uint64_t id) {
    char text[64];
    size_t len = payload_for(id, text);
    return seglog_append(log, CRASH_CHANNEL, id, 1u, (int64_t)id * 10, (uint8_t)PACKET_MESSAGE, PROTO_FLAG_E2EE,
                         bytes_make((const uint8_t *)text, len));
}

static bool walk_visit(const SegRecordView *rec, void *userdata) {
    RecordWalk *walk = userdata;
    char want[64];
    size_t len = payload_for(rec->message_id, want);
    if (rec->message_id != walk->last_id + 1u || rec->payload.len != len ||
        memcmp(rec->payload.ptr, want, len) != 0) {
        walk->is_intact = false;
        return false;
    }
    if (walk->count == 0) {
        walk->first_id = rec->message_id;
    }
    walk->last_id = rec->message_id;
    walk->count++;
    return true;
}

static RecordWalk walk_log(const SegmentLog *log, uint64_t first_id) {
    RecordWalk walk = {.last_id = first_id - 1u, .is_intact = true};
    if (seglog_visit_after(log, CRASH_CHANNEL, 0, UINT32_MAX, walk_visit, &walk) != ERR_OK) {
        walk.is_intact = false;
    }
    return walk;
}

static void check_appends_after_recovery(const SegLogConfig *cfg, uint64_t kept) {
    SegmentLog *log = NULL;
    CHECK(seglog_open(cfg, NULL, NULL, &log) == ERR_OK);
    CHECK(append_id(log, kept + 1u) == ERR_OK);
    seglog_close(&log);
    CHECK(seglog_open(cfg, NULL, NULL, &log) == ERR_OK);
    CHECK(seglog_recovered_truncations(log) == 0u);
    RecordWalk walk = walk_log(log, 1u);
    CHECK(walk.is_intact && walk.count == kept + 1u && walk.last_id == kept + 1u);
    seglog_close(&log);
}

static void check_recovers_to(const SegLogConfig *cfg, uint64_t kept, uint32_t truncations) {
    SegmentLog *log = NULL;
    CHECK(seglog_open(cfg, NULL, NULL, &log) == ERR_OK);
    CHECK(seglog_recovered_truncations(log) == truncations);
    CHECK(seglog_total_records(log) == kept);
    CHECK(seglog_max_message_id(log) == kept);
    RecordWalk walk = walk_log(log, 1u);
    CHECK(walk.is_intact && walk.count == kept);
    seglog_close(&log);
}

static void write_records(const SegLogConfig *cfg, uint64_t count) {
    SegmentLog *log = NULL;
    CHECK(seglog_open(cfg, NULL, NULL, &log) == ERR_OK);
    for (uint64_t id = 1; id <= count; id++) {
        CHECK(append_id(log, id) == ERR_OK);
    }
    seglog_close(&log);
}

static void check_torn_last_record(const SegLogConfig *cfg, const char *path, const FileBytes *full,
                                   size_t last_start, bool is_zero_filled) {
    uint8_t *torn = malloc(full->len);
    CHECK(torn != NULL);
    if (torn == NULL) {
        return;
    }
    for (size_t cut = last_start; cut < full->len; cut++) {
        memset(torn, 0, full->len);
        memcpy(torn, full->bytes, cut);
        CHECK(write_file(path, torn, is_zero_filled ? full->len : cut));
        check_recovers_to(cfg, 11u, (cut == last_start) ? 0u : 1u);
        CHECK(file_size(path) == last_start);
    }
    CHECK(write_file(path, full->bytes, last_start + 1u));
    check_appends_after_recovery(cfg, 11u);
    free(torn);
    torn = NULL;
}

static void test_torn_append_at_every_byte(void) {
    char dir[TEST_TMP_PATH_BYTES];
    char path[CRASH_PATH_BYTES];
    CHECK(test_tmp_make_dir("seg-torn", dir));
    seg_path(dir, 0, path);
    SegLogConfig cfg = {.dir = dir};
    write_records(&cfg, 12u);
    FileBytes full = {0};
    CHECK(read_file(path, &full));
    char text[64];
    size_t last_size = seglog_record_size(payload_for(12u, text));
    CHECK(full.len > last_size);
    if (full.bytes != NULL && full.len > last_size) {
        check_torn_last_record(&cfg, path, &full, full.len - last_size, false);
        check_torn_last_record(&cfg, path, &full, full.len - last_size, true);
    }
    free(full.bytes);
    full.bytes = NULL;
    test_tmp_remove_dir(dir);
}

static uint64_t write_until_rotation(const SegLogConfig *cfg, const char *next_path) {
    SegmentLog *log = NULL;
    uint64_t id = 0;
    CHECK(seglog_open(cfg, NULL, NULL, &log) == ERR_OK);
    while (!plat_path_exists(next_path) && id < 1000u) {
        id++;
        CHECK(append_id(log, id) == ERR_OK);
    }
    seglog_close(&log);
    return id;
}

static void test_torn_rotation(void) {
    char dir[TEST_TMP_PATH_BYTES];
    char next_path[CRASH_PATH_BYTES];
    CHECK(test_tmp_make_dir("seg-rotate", dir));
    seg_path(dir, 1, next_path);
    SegLogConfig cfg = {.dir = dir, .max_segment_bytes = SEGLOG_MIN_MAX_BYTES};
    uint64_t first_in_next = write_until_rotation(&cfg, next_path);
    CHECK(first_in_next > 1u);
    FileBytes next = {0};
    char text[64];
    CHECK(read_file(next_path, &next));
    CHECK(next.len == SEGLOG_FILE_HEADER_BYTES + seglog_record_size(payload_for(first_in_next, text)));
    for (size_t cut = 0; next.bytes != NULL && cut < next.len; cut++) {
        CHECK(write_file(next_path, next.bytes, cut));
        check_recovers_to(&cfg, first_in_next - 1u, (cut == SEGLOG_FILE_HEADER_BYTES) ? 0u : 1u);
        CHECK(!plat_path_exists(next_path));
    }
    check_appends_after_recovery(&cfg, first_in_next - 1u);
    CHECK(plat_path_exists(next_path));
    free(next.bytes);
    next.bytes = NULL;
    test_tmp_remove_dir(dir);
}

static void check_leftover_tmp(const SegLogConfig *cfg, const char *path, const FileBytes *full, size_t cut) {
    char tmp[CRASH_PATH_BYTES + 8u];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    CHECK(write_file(tmp, full->bytes, cut));
    check_recovers_to(cfg, 20u, 0u);
    CHECK(!plat_path_exists(tmp));
    FileBytes after = {0};
    CHECK(read_file(path, &after));
    CHECK(after.len == full->len && after.bytes != NULL && memcmp(after.bytes, full->bytes, full->len) == 0);
    free(after.bytes);
    after.bytes = NULL;
}

static void check_purge_after_crash(const SegLogConfig *cfg) {
    SegmentLog *log = NULL;
    SegPurgeReport report = {0};
    CHECK(seglog_open(cfg, NULL, NULL, &log) == ERR_OK);
    CHECK(seglog_purge_before(log, CRASH_CHANNEL, 105, NULL, NULL, &report) == ERR_OK);
    CHECK(report.records_removed == 10u && report.files_compacted == 1u);
    seglog_close(&log);
    CHECK(seglog_open(cfg, NULL, NULL, &log) == ERR_OK);
    CHECK(seglog_recovered_truncations(log) == 0u);
    RecordWalk walk = walk_log(log, 11u);
    CHECK(walk.is_intact && walk.count == 10u && walk.first_id == 11u && walk.last_id == 20u);
    seglog_close(&log);
}

static void test_interrupted_compaction(void) {
    char dir[TEST_TMP_PATH_BYTES];
    char path[CRASH_PATH_BYTES];
    CHECK(test_tmp_make_dir("seg-compact", dir));
    seg_path(dir, 0, path);
    SegLogConfig cfg = {.dir = dir};
    write_records(&cfg, 20u);
    FileBytes full = {0};
    CHECK(read_file(path, &full));
    const size_t cuts[] = {0u, 1u, SEGLOG_FILE_HEADER_BYTES, SEGLOG_FILE_HEADER_BYTES + 7u, full.len / 2u, full.len};
    for (size_t i = 0; full.bytes != NULL && i < sizeof(cuts) / sizeof(cuts[0]); i++) {
        check_leftover_tmp(&cfg, path, &full, cuts[i]);
    }
    check_purge_after_crash(&cfg);
    free(full.bytes);
    full.bytes = NULL;
    test_tmp_remove_dir(dir);
}

int main(void) {
    RUN_TEST(test_torn_append_at_every_byte);
    RUN_TEST(test_torn_rotation);
    RUN_TEST(test_interrupted_compaction);
    return test_finish("seglog_crash");
}
