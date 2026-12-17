#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "core/crc32.h"
#include "net/protocol.h"
#include "platform/plat_fs.h"
#include "segment_log.h"
#include "test_util.h"

static int64_t now_ns(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

static bool make_temp_dir(char out[256]) {
    const char *tmp = getenv("TMPDIR");
    if (tmp == NULL || tmp[0] == '\0') {
        tmp = getenv("TEMP");
    }
    if (tmp == NULL || tmp[0] == '\0') {
        tmp = "/tmp";
    }
    static uint32_t seq = 0;
    int n = snprintf(out, 256, "%s/clack-test-seg-%lld-%u", tmp, (long long)now_ns(), ++seq);
    return n > 0 && (size_t)n < 256 && plat_mkdir_private(out) == 0;
}

static void remove_temp_dir(const char *dir) {
    char cmd[320];
    int n = snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    if (n > 0 && (size_t)n < sizeof(cmd) && strstr(dir, "clack-test-seg-") != NULL) {
        int ignored = system(cmd);
        (void)ignored;
    }
}

// ===========================================================================
// CRC32 tests
// ===========================================================================

static void test_crc32_vectors(void) {
    const uint8_t *check = (const uint8_t *)"123456789";
    CHECK(crc32_compute(NULL, 0) == 0u);
    CHECK(crc32_compute(check, 0) == 0u);
    CHECK(crc32_compute(check, 9) == 0xCBF43926u);

    uint32_t inc = crc32_update(0u, check, 4);
    inc = crc32_update(inc, check + 4, 5);
    CHECK(inc == 0xCBF43926u);
}

// ===========================================================================
// Append + mmap scrollback tests
// ===========================================================================

typedef struct {
    uint64_t expected_start_id;
    uint32_t count;
    uint64_t last_id;
    bool payload_ok;
} VisitCheck;

static bool check_record_cb(const SegRecordView *rec, void *userdata) {
    VisitCheck *vc = userdata;
    uint64_t want_id = vc->expected_start_id + vc->count;
    char want_text[64];
    int n = snprintf(want_text, sizeof(want_text), "msg-%llu-ch-%llu",
                     (unsigned long long)want_id, (unsigned long long)rec->channel_id);
    if (rec->message_id != want_id || rec->opcode != (uint8_t)PACKET_MESSAGE ||
        rec->frame_flags != PROTO_FLAG_E2EE || rec->payload.len != (size_t)n ||
        memcmp(rec->payload.ptr, want_text, (size_t)n) != 0) {
        vc->payload_ok = false;
        return false;
    }
    vc->last_id = rec->message_id;
    vc->count++;
    return true;
}

static void test_append_and_mmap_scrollback(void) {
    char dir[256];
    CHECK(make_temp_dir(dir));

    SegLogConfig cfg = {.dir = dir, .max_segment_bytes = 0, .sync_on_append = false};
    SegmentLog *log = NULL;
    CHECK(seglog_open(&cfg, NULL, NULL, &log) == ERR_OK);

    // Interleave appends across 3 channels with strictly increasing global ids.
    uint64_t next_id = 1;
    uint64_t ch1_first = 0;
    for (uint32_t i = 0; i < 60; i++) {
        uint64_t ch_id = (i % 3u) + 1u;
        uint64_t msg_id = next_id++;
        if (ch_id == 1 && ch1_first == 0) {
            ch1_first = msg_id;
        }
        char buf[64];
        int n = snprintf(buf, sizeof(buf), "msg-%llu-ch-%llu",
                         (unsigned long long)msg_id, (unsigned long long)ch_id);
        CHECK(seglog_append(log, ch_id, msg_id, 10u + ch_id, (int64_t)msg_id * 100LL,
                            (uint8_t)PACKET_MESSAGE, PROTO_FLAG_E2EE,
                            bytes_make((const uint8_t *)buf, (size_t)n)) == ERR_OK);
    }
    CHECK(seglog_total_records(log) == 60u);
    CHECK(seglog_max_message_id(log) == 60u);
    CHECK(ch1_first == 1u);

    // Verify existence lookups across channels.
    CHECK(seglog_has_message(log, 1, 1));
    CHECK(!seglog_has_message(log, 2, 1));
    CHECK(seglog_has_message(log, 2, 2));
    CHECK(seglog_has_message(log, 3, 60));
    CHECK(!seglog_has_message(log, 3, 61));
    CHECK(!seglog_has_message(log, 99, 1));

    // Sequential channel 10: consecutive IDs for exact scrollback verification.
    uint64_t base = 100u;
    for (uint32_t i = 0; i < 100; i++) {
        uint64_t id = base + i;
        char buf[64];
        int n = snprintf(buf, sizeof(buf), "msg-%llu-ch-10", (unsigned long long)id);
        CHECK(seglog_append(log, 10, id, 42, (int64_t)id * 10LL, (uint8_t)PACKET_MESSAGE,
                            PROTO_FLAG_E2EE, bytes_make((const uint8_t *)buf, (size_t)n)) == ERR_OK);
    }

    // Full range read from beginning.
    VisitCheck vc = {.expected_start_id = base, .payload_ok = true};
    CHECK(seglog_visit_after(log, 10, 0, 200, check_record_cb, &vc) == ERR_OK);
    CHECK(vc.payload_ok && vc.count == 100u && vc.last_id == base + 99u);

    // Mid-channel range read crossing sparse-index stride (16).
    vc = (VisitCheck){.expected_start_id = base + 37u, .payload_ok = true};
    CHECK(seglog_visit_after(log, 10, base + 36u, 25, check_record_cb, &vc) == ERR_OK);
    CHECK(vc.payload_ok && vc.count == 25u && vc.last_id == base + 61u);

    // After exact last_id yields 0 records.
    vc = (VisitCheck){.expected_start_id = base + 100u, .payload_ok = true};
    CHECK(seglog_visit_after(log, 10, base + 99u, 10, check_record_cb, &vc) == ERR_OK);
    CHECK(vc.payload_ok && vc.count == 0u);

    seglog_close(&log);
    CHECK(log == NULL);
    remove_temp_dir(dir);
}

// ===========================================================================
// Multi-segment rotation & boot sparse index rebuild
// ===========================================================================

typedef struct {
    uint64_t author_bytes[4];
    uint32_t boot_records;
} BootQuotaTracker;

static void boot_quota_cb(uint64_t author_id, uint64_t record_bytes, void *userdata) {
    BootQuotaTracker *t = userdata;
    if (author_id < 4u) {
        t->author_bytes[author_id] += record_bytes;
    }
    t->boot_records++;
}

static void test_rotation_and_reopen(void) {
    char dir[256];
    CHECK(make_temp_dir(dir));

    // Tiny 4 KiB segments force multiple segment rotations.
    SegLogConfig cfg = {.dir = dir, .max_segment_bytes = 4096u, .sync_on_append = false};
    SegmentLog *log = NULL;
    CHECK(seglog_open(&cfg, NULL, NULL, &log) == ERR_OK);

    uint64_t expected_author_bytes[4] = {0};
    for (uint64_t id = 1; id <= 300; id++) {
        uint64_t author = (id % 3u) + 1u;
        char buf[96];
        int n = snprintf(buf, sizeof(buf), "msg-%llu-ch-7", (unsigned long long)id);
        CHECK(seglog_append(log, 7, id, author, (int64_t)id * 5LL, (uint8_t)PACKET_MESSAGE,
                            PROTO_FLAG_E2EE, bytes_make((const uint8_t *)buf, (size_t)n)) == ERR_OK);
        expected_author_bytes[author] += seglog_record_size((size_t)n);
    }
    uint64_t expected_total_bytes = seglog_total_bytes(log);
    seglog_close(&log);

    // Confirm multiple segment files exist on disk.
    char seg2_path[320];
    snprintf(seg2_path, sizeof(seg2_path), "%s/ch-0000000000000007-00000002.seg", dir);
    struct stat st = {0};
    CHECK(stat(seg2_path, &st) == 0 && st.st_size > 0);

    // Reopen and verify sparse index + per-user byte quotas rebuild accurately.
    BootQuotaTracker tracker = {0};
    CHECK(seglog_open(&cfg, boot_quota_cb, &tracker, &log) == ERR_OK);
    CHECK(tracker.boot_records == 300u);
    CHECK(seglog_total_records(log) == 300u);
    CHECK(seglog_total_bytes(log) == expected_total_bytes);
    CHECK(seglog_max_message_id(log) == 300u);
    CHECK(seglog_recovered_truncations(log) == 0u);
    for (size_t a = 1; a <= 3; a++) {
        CHECK(tracker.author_bytes[a] == expected_author_bytes[a]);
    }

    // Cross-segment scrollback from id 50..250.
    VisitCheck vc = {.expected_start_id = 51u, .payload_ok = true};
    CHECK(seglog_visit_after(log, 7, 50u, 200u, check_record_cb, &vc) == ERR_OK);
    CHECK(vc.payload_ok && vc.count == 200u && vc.last_id == 250u);

    // Existence checks across sealed and active segments.
    CHECK(seglog_has_message(log, 7, 1u));
    CHECK(seglog_has_message(log, 7, 150u));
    CHECK(seglog_has_message(log, 7, 300u));
    CHECK(!seglog_has_message(log, 7, 301u));

    seglog_close(&log);
    remove_temp_dir(dir);
}

// ===========================================================================
// CRC32 tail recovery (simulated crashes & corruption)
// ===========================================================================

static void test_crc32_tail_recovery(void) {
    char dir[256];
    CHECK(make_temp_dir(dir));

    SegLogConfig cfg = {.dir = dir, .max_segment_bytes = 0, .sync_on_append = false};
    SegmentLog *log = NULL;
    CHECK(seglog_open(&cfg, NULL, NULL, &log) == ERR_OK);

    for (uint64_t id = 1; id <= 50; id++) {
        char buf[64];
        int n = snprintf(buf, sizeof(buf), "msg-%llu-ch-5", (unsigned long long)id);
        CHECK(seglog_append(log, 5, id, 1, (int64_t)id, (uint8_t)PACKET_MESSAGE, PROTO_FLAG_E2EE,
                            bytes_make((const uint8_t *)buf, (size_t)n)) == ERR_OK);
    }
    seglog_close(&log);

    char seg_path[320];
    snprintf(seg_path, sizeof(seg_path), "%s/ch-0000000000000005-00000000.seg", dir);

    // Case A: Torn trailing bytes appended (simulating partial write before SIGKILL).
    int fd = open(seg_path, O_WRONLY | O_APPEND);
    CHECK(fd >= 0);
    const uint8_t torn[21] = {0x31, 0x43, 0x45, 0x52, 0x20, 0x00, 0x00, 0x00, 0x45, 0x01, 0x00};
    CHECK(write(fd, torn, sizeof(torn)) == (ssize_t)sizeof(torn));
    close(fd);

    CHECK(seglog_open(&cfg, NULL, NULL, &log) == ERR_OK);
    CHECK(seglog_recovered_truncations(log) == 1u);
    CHECK(seglog_total_records(log) == 50u);
    CHECK(seglog_max_message_id(log) == 50u);

    // Appending record #51 after recovery must work cleanly.
    const char *m51 = "msg-51-ch-5";
    CHECK(seglog_append(log, 5, 51, 1, 51, (uint8_t)PACKET_MESSAGE, PROTO_FLAG_E2EE,
                        bytes_make((const uint8_t *)m51, strlen(m51))) == ERR_OK);
    seglog_close(&log);

    // Case B: Flip 1 bit inside record #51's payload -> CRC32 must catch & truncate #51,
    // leaving records #1..#50 completely intact.
    PlatStat st = {0};
    CHECK(plat_stat(seg_path, &st) == 0 && st.st_size > 16);
    fd = plat_open(seg_path, O_RDWR, 0600);
    CHECK(fd >= 0);
    uint64_t flip_pos = (uint64_t)(st.st_size - 8);  // Inside record #51's payload (before 4-byte CRC).
    uint8_t byte = 0;
    CHECK(plat_pread(fd, &byte, 1, flip_pos) == 1);
    byte ^= 0x01u;
    CHECK(plat_pwrite(fd, &byte, 1, flip_pos) == 1);
    plat_close(fd);

    CHECK(seglog_open(&cfg, NULL, NULL, &log) == ERR_OK);
    CHECK(seglog_recovered_truncations(log) == 1u);
    CHECK(seglog_total_records(log) == 50u);
    CHECK(seglog_max_message_id(log) == 50u);
    VisitCheck vc = {.expected_start_id = 1u, .payload_ok = true};
    CHECK(seglog_visit_after(log, 5, 0, 100, check_record_cb, &vc) == ERR_OK);
    CHECK(vc.payload_ok && vc.count == 50u && vc.last_id == 50u);
    seglog_close(&log);

    // Case C: Preallocated zero padding at tail (abrupt SIGKILL between appends)
    // is trimmed cleanly without counting as corruption.
    CHECK(stat(seg_path, &st) == 0);
    off_t clean_size = st.st_size;
    CHECK(truncate(seg_path, clean_size + 8192) == 0);

    // Case D: Orphan truncated header file is removed on boot.
    char bad_path[320];
    snprintf(bad_path, sizeof(bad_path), "%s/ch-0000000000000009-00000000.seg", dir);
    fd = open(bad_path, O_WRONLY | O_CREAT | O_TRUNC, S_IRUSR | S_IWUSR);
    CHECK(fd >= 0);
    CHECK(write(fd, "CSEG\x01\x00", 6) == 6);
    close(fd);

    CHECK(seglog_open(&cfg, NULL, NULL, &log) == ERR_OK);
    CHECK(seglog_recovered_truncations(log) == 1u);  // Only the bad header file counted.
    CHECK(seglog_total_records(log) == 50u);
    CHECK(stat(seg_path, &st) == 0 && st.st_size == clean_size);
    CHECK(stat(bad_path, &st) < 0);

    seglog_close(&log);
    remove_temp_dir(dir);
}

// ===========================================================================
// Input validation & microsecond scrollback benchmark
// ===========================================================================

static void test_validation_rejects_bad_inputs(void) {
    char dir[256];
    CHECK(make_temp_dir(dir));
    SegLogConfig cfg = {.dir = dir, .max_segment_bytes = 0, .sync_on_append = false};
    SegmentLog *log = NULL;
    CHECK(seglog_open(&cfg, NULL, NULL, &log) == ERR_OK);

    const uint8_t ok[4] = {1, 2, 3, 4};
    CHECK(seglog_append(log, 0, 1, 1, 1, 0x45, 0, bytes_make(ok, 4)) == ERR_INVALID_ARG);
    CHECK(seglog_append(log, 1, 0, 1, 1, 0x45, 0, bytes_make(ok, 4)) == ERR_INVALID_ARG);
    CHECK(seglog_append(log, 1, 1, 1, 1, 0x45, 0, bytes_make(ok, 0)) == ERR_INVALID_ARG);
    CHECK(seglog_append(log, 1, 1, 1, 1, 0x45, 0x80u, bytes_make(ok, 4)) == ERR_INVALID_ARG);
    CHECK(seglog_append(log, 1, 1, 1, 1, 0x45, 0, bytes_make(ok, CLACK_MAX_FRAME_SIZE + 1u)) ==
          ERR_INVALID_ARG);

    CHECK(seglog_append(log, 1, 10, 1, 1, 0x45, 0, bytes_make(ok, 4)) == ERR_OK);
    // Duplicate or backwards message_id rejected.
    CHECK(seglog_append(log, 1, 10, 1, 2, 0x45, 0, bytes_make(ok, 4)) == ERR_INVALID_ARG);
    CHECK(seglog_append(log, 1, 9, 1, 3, 0x45, 0, bytes_make(ok, 4)) == ERR_INVALID_ARG);

    seglog_close(&log);
    remove_temp_dir(dir);
}

static bool bench_noop_visit(const SegRecordView *rec, void *userdata) {
    uint64_t *sum = userdata;
    *sum += rec->message_id + rec->payload.len;
    return true;
}

static void test_scrollback_microsecond_benchmark(void) {
    char dir[256];
    CHECK(make_temp_dir(dir));
    SegLogConfig cfg = {.dir = dir, .max_segment_bytes = 0, .sync_on_append = false};
    SegmentLog *log = NULL;
    CHECK(seglog_open(&cfg, NULL, NULL, &log) == ERR_OK);

    const uint64_t total_msgs = 10000u;
    uint8_t payload[128];
    memset(payload, 'A', sizeof(payload));
    for (uint64_t id = 1; id <= total_msgs; id++) {
        CHECK(seglog_append(log, 1, id, 1, (int64_t)id, (uint8_t)PACKET_MESSAGE, PROTO_FLAG_E2EE,
                            bytes_make(payload, sizeof(payload))) == ERR_OK);
    }

    // Measure 200 scrollback range queries of 256 messages each across the log.
    const uint32_t queries = 200u;
    uint64_t checksum = 0;
    int64_t t0 = now_ns();
    for (uint32_t q = 0; q < queries; q++) {
        uint64_t after_id = (uint64_t)q * 48u;
        CHECK(seglog_visit_after(log, 1, after_id, 256u, bench_noop_visit, &checksum) == ERR_OK);
    }
    double avg_us = (double)(now_ns() - t0) / 1000.0 / (double)queries;
    fprintf(stderr, "    mmap 256-msg scrollback avg: %.2f us (over 10,000-msg log, sum=%llu)\n",
            avg_us, (unsigned long long)checksum);
    CHECK(checksum > 0);
#if defined(__OPTIMIZE__)
    CHECK(avg_us < 100.0);
#else
    CHECK(avg_us < 2000.0);
#endif

    seglog_close(&log);
    remove_temp_dir(dir);
}

// Part 22: a second owner (another hub, or an offline export against a live
// hub) is refused until the first one closes.
static void test_directory_lock(void) {
    char dir[256];
    CHECK(make_temp_dir(dir));
    SegLogConfig cfg = {.dir = dir};
    SegmentLog *first = NULL;
    SegmentLog *second = NULL;
    CHECK(seglog_open(&cfg, NULL, NULL, &first) == ERR_OK);
    CHECK(seglog_open(&cfg, NULL, NULL, &second) == ERR_BUSY);
    CHECK(second == NULL);
    seglog_close(&first);
    CHECK(seglog_open(&cfg, NULL, NULL, &second) == ERR_OK);
    seglog_close(&second);
}

int main(void) {
    RUN_TEST(test_crc32_vectors);
    RUN_TEST(test_append_and_mmap_scrollback);
    RUN_TEST(test_rotation_and_reopen);
    RUN_TEST(test_crc32_tail_recovery);
    RUN_TEST(test_validation_rejects_bad_inputs);
    RUN_TEST(test_directory_lock);
    RUN_TEST(test_scrollback_microsecond_benchmark);
    return test_finish("segment_log");
}
