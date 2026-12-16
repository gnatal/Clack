#include "retention.h"

#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "net/protocol.h"

#define RETENTION_MAX_CHANNELS    8192u
#define RETENTION_REF_BATCH       4096u
#define RETENTION_ORPHAN_BATCH    256u
#define RETENTION_MAX_OWNERS      64u
#define RETENTION_VISIT_BATCH     1024u
#define RETENTION_MAX_SURVIVORS   (1u << 20)  // Attachment mentions kept in memory per channel.

uint32_t retention_days_for(const RetentionJob *job, uint64_t channel_id) {
    for (size_t i = 0; i < job->rule_count; i++) {
        if (job->rules[i].channel_id == channel_id) {
            return (job->rules[i].days == PROTO_RETENTION_KEEP_FOREVER) ? 0u : job->rules[i].days;
        }
    }
    return job->default_days;
}

// ===========================================================================
// Step 1: purge expired records
// ===========================================================================

static bool retention_on_removed(const SegRecordView *rec, void *userdata) {
    const RetentionJob *job = userdata;
    if (job->on_record_removed != NULL) {
        job->on_record_removed(rec->author_id, (uint64_t)seglog_record_size(rec->payload.len), job->ctx);
    }
    return true;
}

static ErrCode retention_purge_channel(const RetentionJob *job, uint64_t channel_id, uint32_t days,
                                       RetentionReport *report, bool *out_changed) {
    *out_changed = false;
    if (days == 0 || days > PROTO_MAX_RETENTION_DAYS) {
        return ERR_OK;  // Keep forever (an out-of-range rule never deletes).
    }
    int64_t span = (int64_t)days * RETENTION_DAY_MS;
    if (job->now_ms <= span) {
        return ERR_OK;
    }
    SegPurgeReport purge = {0};
    ErrCode err = seglog_purge_before(job->seglog, channel_id, job->now_ms - span, retention_on_removed,
                                      (void *)job, &purge);
    if (err != ERR_OK) {
        return err;
    }
    if (purge.records_removed > 0) {
        *out_changed = true;
        report->channels_purged++;
        report->records_removed += purge.records_removed;
        report->segment_bytes_removed += purge.bytes_removed;
        report->segment_files_removed += purge.files_removed;
        report->segments_compacted += purge.files_compacted;
    }
    return ERR_OK;
}

// ===========================================================================
// Step 2: attachment rows of records that are gone
// ===========================================================================

typedef struct {
    uint8_t (*shas)[ATTACH_SHA256_BYTES];
    size_t count;
    size_t cap;
    bool is_truncated;  // Too many to hold: keep every row (safe side).
} ShaSet;

static void sha_set_add(ShaSet *set, const uint8_t sha[ATTACH_SHA256_BYTES]) {
    if (set->count == set->cap) {
        size_t cap = (set->cap == 0) ? 64u : set->cap * 2u;
        if (cap > RETENTION_MAX_SURVIVORS) {
            set->is_truncated = true;
            return;
        }
        uint8_t (*grown)[ATTACH_SHA256_BYTES] = realloc(set->shas, cap * ATTACH_SHA256_BYTES);
        if (grown == NULL) {
            set->is_truncated = true;
            return;
        }
        set->shas = grown;
        set->cap = cap;
    }
    memcpy(set->shas[set->count++], sha, ATTACH_SHA256_BYTES);
}

static int sha_cmp(const void *a, const void *b) {
    return memcmp(a, b, ATTACH_SHA256_BYTES);
}

// After sha_set_sort.
static bool sha_set_has(const ShaSet *set, const uint8_t sha[ATTACH_SHA256_BYTES]) {
    return set->count > 0 && bsearch(sha, set->shas, set->count, ATTACH_SHA256_BYTES, sha_cmp) != NULL;
}

static void sha_set_sort(ShaSet *set) {
    if (set->count > 1) {
        qsort(set->shas, set->count, ATTACH_SHA256_BYTES, sha_cmp);
    }
}

typedef struct {
    ShaSet *set;
    uint64_t last_id;
    uint32_t visited;
} SurvivorWalk;

// Stored records are frames the hub encoded itself; they are decoded with
// the same strict decoder as wire input all the same.
static bool retention_collect_survivor(const SegRecordView *rec, void *userdata) {
    SurvivorWalk *walk = userdata;
    walk->last_id = rec->message_id;
    walk->visited++;
    Packet p = {0};
    if (proto_packet_decode(rec->payload, PROTO_DIR_TO_CLIENT, &p) != ERR_OK) {
        return true;
    }
    if (p.type == PACKET_E2EE_MESSAGE && p.data.e2ee_message.has_blob) {
        sha_set_add(walk->set, p.data.e2ee_message.blob_sha256);
        for (uint8_t i = 0; i < p.data.e2ee_message.extra_blob_count; i++) {
            sha_set_add(walk->set, p.data.e2ee_message.extra_blob_sha256[i]);
        }
    } else if (p.type == PACKET_MESSAGE && p.data.message.has_attachment) {
        sha_set_add(walk->set, p.data.message.attachment.sha256);
    }
    return true;
}

static ErrCode retention_collect_channel(const RetentionJob *job, uint64_t channel_id, ShaSet *set) {
    SurvivorWalk walk = {.set = set};
    for (;;) {
        uint32_t before = walk.visited;
        ErrCode err = seglog_visit_after(job->seglog, channel_id, walk.last_id, RETENTION_VISIT_BATCH,
                                         retention_collect_survivor, &walk);
        if (err != ERR_OK) {
            return err;
        }
        if (walk.visited - before < RETENTION_VISIT_BATCH || set->is_truncated) {
            return ERR_OK;
        }
    }
}

static ErrCode retention_prune_refs(const RetentionJob *job, uint64_t channel_id, RetentionReport *report) {
    ShaSet survivors = {0};
    SdbBlobRef *refs = calloc(RETENTION_REF_BATCH, sizeof(SdbBlobRef));
    ErrCode err = (refs != NULL) ? retention_collect_channel(job, channel_id, &survivors) : ERR_OUT_OF_MEMORY;
    size_t ref_count = 0;
    if (err == ERR_OK && !survivors.is_truncated) {
        sha_set_sort(&survivors);
        err = sdb_channel_blob_shas(job->db, channel_id, refs, RETENTION_REF_BATCH, &ref_count);
    }
    for (size_t i = 0; err == ERR_OK && !survivors.is_truncated && i < ref_count; i++) {
        if (!sha_set_has(&survivors, refs[i].sha256)) {
            err = sdb_delete_channel_blob(job->db, channel_id, refs[i].sha256);
            report->attachment_refs_removed += (err == ERR_OK) ? 1u : 0u;
        }
    }
    free(refs);
    refs = NULL;
    free(survivors.shas);
    survivors.shas = NULL;
    return err;
}

// ===========================================================================
// Step 3: orphaned blobs
// ===========================================================================

static ErrCode retention_remove_blob(const RetentionJob *job, const SdbBlobRef *blob, RetentionReport *report) {
    uint64_t owners[RETENTION_MAX_OWNERS];
    size_t owner_count = 0;
    ErrCode err = sdb_blob_owner_ids(job->db, blob->sha256, owners, RETENTION_MAX_OWNERS, &owner_count);
    if (err == ERR_OK) {
        err = sdb_delete_blob(job->db, blob->sha256);  // Rows first: a failed unlink leaves only a file.
    }
    if (err != ERR_OK) {
        return err;
    }
    if (job->blobs != NULL && blob_store_remove(job->blobs, blob->sha256) != ERR_OK) {
        LOG_WARN("retention: could not remove a blob file");
    }
    if (job->on_blob_removed != NULL) {
        job->on_blob_removed(owners, owner_count, blob->size, job->ctx);
    }
    report->blobs_removed++;
    report->blob_bytes_removed += blob->size;
    return ERR_OK;
}

static ErrCode retention_collect_orphans(const RetentionJob *job, RetentionReport *report) {
    int64_t grace = (job->blob_grace_ms > 0) ? job->blob_grace_ms : RETENTION_BLOB_GRACE_MS;
    int64_t cutoff = (job->now_ms > grace) ? job->now_ms - grace : 0;
    SdbBlobRef batch[RETENTION_ORPHAN_BATCH];
    for (;;) {
        size_t count = 0;
        ErrCode err = sdb_orphan_blobs(job->db, cutoff, batch, RETENTION_ORPHAN_BATCH, &count);
        for (size_t i = 0; err == ERR_OK && i < count; i++) {
            err = retention_remove_blob(job, &batch[i], report);
        }
        if (err != ERR_OK || count < RETENTION_ORPHAN_BATCH) {
            return err;
        }
    }
}

ErrCode retention_run(const RetentionJob *job, RetentionReport *out_report) {
    if (job == NULL || out_report == NULL || job->db == NULL || job->seglog == NULL ||
        (job->rule_count > 0 && job->rules == NULL)) {
        return ERR_INVALID_ARG;
    }
    memset(out_report, 0, sizeof(*out_report));
    uint64_t *channels = calloc(RETENTION_MAX_CHANNELS, sizeof(uint64_t));
    if (channels == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    size_t count = seglog_channel_ids(job->seglog, channels, RETENTION_MAX_CHANNELS);
    ErrCode err = ERR_OK;
    for (size_t i = 0; err == ERR_OK && i < count; i++) {
        bool is_changed = false;
        err = retention_purge_channel(job, channels[i], retention_days_for(job, channels[i]), out_report,
                                      &is_changed);
        if (err == ERR_OK && is_changed) {
            err = retention_prune_refs(job, channels[i], out_report);
        }
    }
    free(channels);
    channels = NULL;
    if (err == ERR_OK) {
        err = retention_collect_orphans(job, out_report);
    }
    return err;
}
