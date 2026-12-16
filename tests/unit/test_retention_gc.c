// Part 21: retention and blob garbage collection (server/retention.c).
// Expired segments are reclaimed and orphaned blobs deleted, while every
// blob something still uses (a surviving message, another channel, an
// emote, a recent upload) stays on disk.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "net/protocol.h"
#include "platform/plat_fs.h"
#include "retention.h"
#include "test_util.h"

#define DAY_MS RETENTION_DAY_MS
static const int64_t NOW_MS = 1760000000000;  // Fixed clock.

typedef struct {
    char root[256];
    char db_path[300];
    char seg_dir[300];
    char blob_dir[300];
    ServerDb *db;
    SegmentLog *seglog;
    BlobStore *blobs;
    uint64_t user_id;
    uint64_t next_message_id;
} Fixture;

static bool fixture_open(Fixture *f) {
    const char *tmp = getenv("TMPDIR");
    if (tmp == NULL || tmp[0] == '\0') {
        tmp = "/tmp";
    }
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    snprintf(f->root, sizeof(f->root), "%s/clack-test-ret-%ld-%ld", tmp, (long)getpid(), (long)ts.tv_nsec);
    snprintf(f->db_path, sizeof(f->db_path), "%s/hub.db", f->root);
    snprintf(f->seg_dir, sizeof(f->seg_dir), "%s/seg", f->root);
    snprintf(f->blob_dir, sizeof(f->blob_dir), "%s/blobs", f->root);
    if (plat_mkdir_private(f->root) != 0) {
        return false;
    }
    SegLogConfig config = {.dir = f->seg_dir, .max_segment_bytes = SEGLOG_MIN_MAX_BYTES};
    uint8_t token_hash[SDB_TOKEN_HASH_BYTES] = {1};
    f->next_message_id = 1;
    return sdb_open(f->db_path, &f->db) == ERR_OK && seglog_open(&config, NULL, NULL, &f->seglog) == ERR_OK &&
           blob_store_open(f->blob_dir, &f->blobs) == ERR_OK &&
           sdb_insert_user(f->db, str_make("alice", 5), token_hash, NULL, NOW_MS - 100 * DAY_MS, &f->user_id) ==
               ERR_OK;
}

static void fixture_close(Fixture *f) {
    seglog_close(&f->seglog);
    blob_store_close(&f->blobs);
    sdb_close(&f->db);
    char cmd[400];
    if (strstr(f->root, "clack-test-ret-") != NULL) {
        snprintf(cmd, sizeof(cmd), "rm -rf '%s'", f->root);
        int ignored = system(cmd);
        (void)ignored;
    }
}

static uint64_t make_channel(Fixture *f, const char *name) {
    uint64_t id = 0;
    CHECK(sdb_insert_channel(f->db, str_make(name, strlen(name)), f->user_id, 0, NOW_MS - 100 * DAY_MS, &id) ==
          ERR_OK);
    return id;
}

// A distinct blob uploaded by alice at `created_ms`.
static void make_blob(Fixture *f, char tag, int64_t created_ms, uint8_t out_sha[ATTACH_SHA256_BYTES]) {
    uint8_t data[64];
    memset(data, tag, sizeof(data));
    CHECK(blob_store_put(f->blobs, bytes_make(data, sizeof(data)), out_sha) == ERR_OK);
    CHECK(sdb_record_blob(f->db, out_sha, sizeof(data), f->user_id, created_ms) == ERR_OK);
}

static bool blob_on_disk(Fixture *f, const uint8_t sha[ATTACH_SHA256_BYTES]) {
    uint64_t size = 0;
    return blob_store_stat(f->blobs, sha, &size) == ERR_OK;
}

// Appends the record the hub would store for an encrypted message,
// optionally with one attachment (recorded in channel_blobs like the hub does).
static void post(Fixture *f, uint64_t channel_id, int64_t at_ms, const uint8_t *blob_sha) {
    static const uint8_t CIPHERTEXT[600] = {7};
    Packet p = {.type = PACKET_E2EE_MESSAGE};
    p.data.e2ee_message.message_id = f->next_message_id;
    p.data.e2ee_message.channel_id = channel_id;
    p.data.e2ee_message.author_id = f->user_id;
    p.data.e2ee_message.sent_at_ms = at_ms;
    p.data.e2ee_message.msg_kind = PROTO_MSG_POST;
    p.data.e2ee_message.ciphertext = bytes_make(CIPHERTEXT, sizeof(CIPHERTEXT));
    if (blob_sha != NULL) {
        p.data.e2ee_message.has_blob = true;
        memcpy(p.data.e2ee_message.blob_sha256, blob_sha, PROTO_SHA256_BYTES);
        p.data.e2ee_message.blob_size = 64;
        CHECK(sdb_record_channel_blob(f->db, channel_id, blob_sha) == ERR_OK);
    }
    static uint8_t frame[PROTO_MAX_PACKET_BYTES];
    size_t len = 0;
    CHECK(proto_packet_encode(&p, frame, sizeof(frame), &len) == ERR_OK);
    CHECK(seglog_append(f->seglog, channel_id, f->next_message_id, f->user_id, at_ms, (uint8_t)PACKET_E2EE_MESSAGE,
                        (uint8_t)PROTO_FLAG_E2EE, bytes_make(frame, len)) == ERR_OK);
    f->next_message_id++;
}

typedef struct {
    uint32_t count;
    int64_t oldest_ms;
} CountWalk;

static bool count_record(const SegRecordView *rec, void *userdata) {
    CountWalk *walk = userdata;
    if (walk->count == 0 || rec->timestamp_ms < walk->oldest_ms) {
        walk->oldest_ms = rec->timestamp_ms;
    }
    walk->count++;
    return true;
}

static CountWalk count_channel(const SegmentLog *log, uint64_t channel_id) {
    CountWalk walk = {0};
    CHECK(seglog_visit_after(log, channel_id, 0, 100000, count_record, &walk) == ERR_OK);
    return walk;
}

static bool has_channel_ref(Fixture *f, uint64_t channel_id, const uint8_t sha[ATTACH_SHA256_BYTES]) {
    SdbBlobRef refs[32];
    size_t count = 0;
    CHECK(sdb_channel_blob_shas(f->db, channel_id, refs, 32, &count) == ERR_OK);
    for (size_t i = 0; i < count; i++) {
        if (memcmp(refs[i].sha256, sha, ATTACH_SHA256_BYTES) == 0) {
            return true;
        }
    }
    return false;
}

typedef struct {
    uint64_t records;
    uint64_t record_bytes;
    uint32_t blobs;
} QuotaTally;

static void tally_record(uint64_t author_id, uint64_t bytes, void *ctx) {
    (void)author_id;
    QuotaTally *t = ctx;
    t->records++;
    t->record_bytes += bytes;
}

static void tally_blob(const uint64_t *owner_ids, size_t owner_count, uint64_t size, void *ctx) {
    (void)owner_ids;
    (void)owner_count;
    (void)size;
    QuotaTally *t = ctx;
    t->blobs++;
}

static void test_gc_reclaims_without_touching_live_references(void) {
    Fixture f = {0};
    CHECK(fixture_open(&f));
    uint64_t general = make_channel(&f, "general");   // 30-day rule.
    uint64_t archive = make_channel(&f, "archive");   // Keep forever.

    uint8_t expired_only[32], still_posted[32], shared[32], emote[32], orphan_old[32], orphan_new[32];
    make_blob(&f, 'x', NOW_MS - 60 * DAY_MS, expired_only);
    make_blob(&f, 'y', NOW_MS - 60 * DAY_MS, still_posted);
    make_blob(&f, 'z', NOW_MS - 60 * DAY_MS, shared);
    make_blob(&f, 'e', NOW_MS - 60 * DAY_MS, emote);
    make_blob(&f, 'o', NOW_MS - 60 * DAY_MS, orphan_old);
    make_blob(&f, 'n', NOW_MS - 3600 * 1000, orphan_new);  // Within the upload grace.
    uint64_t emote_id = 0;
    CHECK(sdb_insert_emote(f.db, str_make("party", 5), emote, 64, f.user_id, NOW_MS - 60 * DAY_MS, &emote_id) ==
          ERR_OK);

    // 40 expired messages fill several 4 KiB segments; 5 recent ones survive.
    for (int i = 0; i < 40; i++) {
        const uint8_t *blob = NULL;
        if (i == 3) {
            blob = expired_only;
        } else if (i == 4) {
            blob = still_posted;
        } else if (i == 5) {
            blob = shared;
        }
        post(&f, general, NOW_MS - (90 - i) * DAY_MS, blob);
    }
    for (int i = 0; i < 5; i++) {
        post(&f, general, NOW_MS - DAY_MS + i, (i == 2) ? still_posted : NULL);
    }
    // The shared blob is also in a channel that keeps everything.
    post(&f, archive, NOW_MS - 80 * DAY_MS, shared);
    uint64_t total_before = seglog_total_bytes(f.seglog);

    RetentionRule rules[] = {{.channel_id = archive, .days = PROTO_RETENTION_KEEP_FOREVER}};
    QuotaTally tally = {0};
    RetentionJob job = {.db = f.db, .seglog = f.seglog, .blobs = f.blobs, .now_ms = NOW_MS, .default_days = 30,
                        .rules = rules, .rule_count = 1, .on_record_removed = tally_record,
                        .on_blob_removed = tally_blob, .ctx = &tally};
    CHECK(retention_days_for(&job, general) == 30);
    CHECK(retention_days_for(&job, archive) == 0);
    RetentionReport report = {0};
    CHECK(retention_run(&job, &report) == ERR_OK);

    // Segments: the 40 expired records are gone, whole files deleted.
    CHECK(report.records_removed == 40);
    CHECK(report.channels_purged == 1);
    CHECK(report.segment_files_removed >= 1);
    CHECK(report.segment_bytes_removed > 0);
    CHECK(seglog_total_bytes(f.seglog) < total_before);
    CHECK(tally.records == 40);
    CountWalk left = count_channel(f.seglog, general);
    CHECK(left.count == 5);
    CHECK(left.oldest_ms >= NOW_MS - DAY_MS);
    CHECK(count_channel(f.seglog, archive).count == 1);

    // Attachment rows: only the one nothing mentions any more is dropped.
    CHECK(report.attachment_refs_removed == 2);  // expired_only and shared (in #general).
    CHECK(!has_channel_ref(&f, general, expired_only));
    CHECK(has_channel_ref(&f, general, still_posted));
    CHECK(has_channel_ref(&f, archive, shared));

    // Blobs: the expired attachment and the old orphan; nothing in use.
    CHECK(report.blobs_removed == 2);
    CHECK(tally.blobs == 2);
    CHECK(!blob_on_disk(&f, expired_only));
    CHECK(!blob_on_disk(&f, orphan_old));
    CHECK(blob_on_disk(&f, still_posted));
    CHECK(blob_on_disk(&f, shared));
    CHECK(blob_on_disk(&f, emote));
    CHECK(blob_on_disk(&f, orphan_new));
    bool referenced = false;
    CHECK(sdb_blob_is_referenced(f.db, emote, &referenced) == ERR_OK && referenced);

    // A second run finds nothing more to do.
    CHECK(retention_run(&job, &report) == ERR_OK);
    CHECK(report.records_removed == 0 && report.blobs_removed == 0 && report.attachment_refs_removed == 0);

    // New messages still append after the purge (ids keep increasing).
    post(&f, general, NOW_MS, NULL);
    CHECK(count_channel(f.seglog, general).count == 6);
    fixture_close(&f);
}

static void test_reopen_after_compaction(void) {
    Fixture f = {0};
    CHECK(fixture_open(&f));
    uint64_t general = make_channel(&f, "general");
    // Alternate old and new so segments hold both: they must be compacted,
    // not deleted. Old ones come first within each segment.
    for (int i = 0; i < 12; i++) {
        post(&f, general, NOW_MS - (40 - i) * DAY_MS, NULL);
    }
    for (int i = 0; i < 12; i++) {
        post(&f, general, NOW_MS - 2 * DAY_MS + i, NULL);
    }
    RetentionJob job = {.db = f.db, .seglog = f.seglog, .blobs = f.blobs, .now_ms = NOW_MS, .default_days = 7};
    RetentionReport report = {0};
    CHECK(retention_run(&job, &report) == ERR_OK);
    CHECK(report.records_removed == 12);
    CHECK(count_channel(f.seglog, general).count == 12);

    // The rewritten segments pass the boot-time CRC scan.
    seglog_close(&f.seglog);
    SegLogConfig config = {.dir = f.seg_dir, .max_segment_bytes = SEGLOG_MIN_MAX_BYTES};
    CHECK(seglog_open(&config, NULL, NULL, &f.seglog) == ERR_OK);
    CHECK(seglog_recovered_truncations(f.seglog) == 0);
    CHECK(count_channel(f.seglog, general).count == 12);
    fixture_close(&f);
}

static void test_keep_forever_and_bad_args(void) {
    Fixture f = {0};
    CHECK(fixture_open(&f));
    uint64_t general = make_channel(&f, "general");
    post(&f, general, NOW_MS - 3000 * DAY_MS, NULL);
    RetentionJob job = {.db = f.db, .seglog = f.seglog, .now_ms = NOW_MS, .default_days = 0};
    RetentionReport report = {0};
    CHECK(retention_run(&job, &report) == ERR_OK);
    CHECK(report.records_removed == 0);
    // An out-of-range rule never deletes.
    job.default_days = PROTO_MAX_RETENTION_DAYS + 1;
    CHECK(retention_run(&job, &report) == ERR_OK);
    CHECK(report.records_removed == 0);
    CHECK(count_channel(f.seglog, general).count == 1);

    CHECK(retention_run(NULL, &report) == ERR_INVALID_ARG);
    job.rule_count = 1;
    CHECK(retention_run(&job, &report) == ERR_INVALID_ARG);
    fixture_close(&f);
}

int main(void) {
    RUN_TEST(test_gc_reclaims_without_touching_live_references);
    RUN_TEST(test_reopen_after_compaction);
    RUN_TEST(test_keep_forever_and_bad_args);
    return test_finish("retention_gc");
}
