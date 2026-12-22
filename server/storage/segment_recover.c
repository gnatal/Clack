#include "storage/segment_log.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "storage/segment_log_internal.h"
#include "core/crc32.h"
#include "core/endian.h"
#include "core/log.h"
#include "net/protocol.h"
#include "platform/plat_fs.h"

typedef struct {
    uint64_t channel_id;
    uint32_t seq;
} DiscoveredSeg;

typedef struct {
    SegBootVisitor on_record;
    void *ctx;
} SegBootHook;

static int seg_discovered_cmp(const void *a, const void *b) {
    const DiscoveredSeg *da = (const DiscoveredSeg *)a;
    const DiscoveredSeg *db = (const DiscoveredSeg *)b;
    if (da->channel_id != db->channel_id) {
        return (da->channel_id < db->channel_id) ? -1 : 1;
    }
    if (da->seq != db->seq) {
        return (da->seq < db->seq) ? -1 : 1;
    }
    return 0;
}

static void seg_recover_discard(SegmentLog *log, SegFile *seg, const char *path, const char *why) {
    LOG_WARN("segment recovery: removing %s file %s", why, path);
    seg_file_destroy(seg, false);
    plat_unlink(path);
    log->recovered_truncations++;
}

static ErrCode seg_recover_open(SegmentLog *log, const DiscoveredSeg *disc, const char *path, SegFile *out_seg,
                                uint64_t *out_size, bool *out_is_usable) {
    *out_is_usable = false;
    int fd = plat_open(path, O_RDWR | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC, 0);
    if (fd < 0) {
        return ERR_IO;
    }
    *out_seg = (SegFile){.seq = disc->seq, .fd = fd, .valid_bytes = SEGLOG_FILE_HEADER_BYTES};
    PlatStat st = {0};
    if (plat_fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
        seg_file_destroy(out_seg, false);
        return ERR_IO;
    }
    uint64_t file_size = (uint64_t)st.st_size;
    if (file_size < SEGLOG_FILE_HEADER_BYTES || file_size > (uint64_t)SIZE_MAX) {
        seg_recover_discard(log, out_seg, path, "truncated header");
        return ERR_OK;
    }
    ErrCode err = seg_remap(out_seg, (size_t)file_size);
    if (err != ERR_OK) {
        seg_file_destroy(out_seg, false);
        return err;
    }
    if (!seg_validate_file_header(out_seg->map, disc->channel_id, disc->seq)) {
        seg_recover_discard(log, out_seg, path, "corrupt header");
        return ERR_OK;
    }
    *out_size = file_size;
    *out_is_usable = true;
    return ERR_OK;
}

static ErrCode seg_recover_scan(SegmentLog *log, SegChannel *ch, SegFile *seg, uint64_t file_size,
                                const char *path, const SegBootHook *hook) {
    uint64_t offset = SEGLOG_FILE_HEADER_BYTES;
    while (offset < file_size) {
        SegRecordView rec = {0};
        uint64_t rec_size = 0;
        bool is_valid = seg_decode_record(seg->map, file_size, offset, ch->channel_id, true, &rec, &rec_size) &&
                        rec.message_id > ch->last_msg_id;
        if (!is_valid) {
            if (!seg_bytes_all_zero(seg->map + offset, (size_t)(file_size - offset))) {
                LOG_WARN("segment recovery: truncating corrupt tail in %s at offset %llu (file size %llu)", path,
                         (unsigned long long)offset, (unsigned long long)file_size);
                log->recovered_truncations++;
            }
            break;
        }
        ErrCode err = seg_account_record(log, ch, seg, rec.message_id, offset, rec_size);
        if (err != ERR_OK) {
            return err;
        }
        if (hook->on_record != NULL) {
            hook->on_record(rec.author_id, rec_size, hook->ctx);
        }
        offset += rec_size;
    }
    seg->valid_bytes = offset;
    return ERR_OK;
}

static ErrCode seg_recover_trim(SegFile *seg, uint64_t file_size) {
    if (seg->valid_bytes >= file_size) {
        return ERR_OK;
    }
    seg_unmap(seg);
    if (plat_ftruncate(seg->fd, seg->valid_bytes) < 0 || plat_fsync(seg->fd) < 0) {
        return ERR_IO;
    }
    return seg_remap(seg, (size_t)seg->valid_bytes);
}

static ErrCode seg_recover_one(SegmentLog *log, const DiscoveredSeg *disc, const SegBootHook *hook) {
    char path[SEGLOG_PATH_BYTES];
    ErrCode err = seg_build_path(log, disc->channel_id, disc->seq, path);
    if (err != ERR_OK) {
        return err;
    }
    SegFile seg = {0};
    uint64_t file_size = 0;
    bool is_usable = false;
    err = seg_recover_open(log, disc, path, &seg, &file_size, &is_usable);
    if (err != ERR_OK || !is_usable) {
        return err;
    }
    SegChannel *ch = NULL;
    err = seg_get_or_create_channel(log, disc->channel_id, &ch);
    if (err == ERR_OK) {
        err = seg_recover_scan(log, ch, &seg, file_size, path, hook);
    }
    if (err == ERR_OK) {
        err = seg_recover_trim(&seg, file_size);
    }
    if (err != ERR_OK) {
        goto cleanup;
    }
    if (seg.record_count == 0u) {
        seg_file_destroy(&seg, false);
        plat_unlink(path);
        return ERR_OK;
    }
    if (ch->seg_count > 0) {
        ch->segments[ch->seg_count - 1u].is_sealed = true;
    }
    err = seg_channel_push_file(ch, &seg);
cleanup:
    if (err != ERR_OK) {
        seg_file_destroy(&seg, false);
    }
    return err;
}

static void seg_remove_stale_tmp(const SegmentLog *log, const char *name) {
    size_t len = strlen(name);
    uint64_t ch_id = 0;
    uint32_t seq = 0;
    char base[SEGLOG_NAME_LEN + 1u];
    if (len != SEGLOG_NAME_LEN + 4u || memcmp(name + SEGLOG_NAME_LEN, ".tmp", 4) != 0) {
        return;
    }
    memcpy(base, name, SEGLOG_NAME_LEN);
    base[SEGLOG_NAME_LEN] = '\0';
    char path[SEGLOG_PATH_BYTES];
    if (seg_parse_filename(base, &ch_id, &seq) && seg_build_path(log, ch_id, seq, path) == ERR_OK) {
        size_t plen = strlen(path);
        if (plen + 4u < sizeof(path)) {
            memcpy(path + plen, ".tmp", 5);
            plat_unlink(path);
        }
    }
}

ErrCode seg_scan_directory(SegmentLog *log, SegBootVisitor on_boot_record, void *boot_ctx) {
    PlatDir *dir = NULL;
    if (plat_dir_open(log->dir, &dir) != ERR_OK) {
        return ERR_IO;
    }
    DiscoveredSeg *list = NULL;
    size_t count = 0;
    size_t cap = 0;
    ErrCode err = ERR_OK;
    const char *name = NULL;
    while ((name = plat_dir_next(dir)) != NULL) {
        uint64_t ch_id = 0;
        uint32_t seq = 0;
        if (!seg_parse_filename(name, &ch_id, &seq)) {
            seg_remove_stale_tmp(log, name);
            continue;
        }
        if (count == cap) {
            size_t new_cap = (cap == 0) ? 16u : (cap * 2u);
            DiscoveredSeg *grown = realloc(list, new_cap * sizeof(DiscoveredSeg));
            if (grown == NULL) {
                err = ERR_OUT_OF_MEMORY;
                break;
            }
            list = grown;
            cap = new_cap;
        }
        list[count++] = (DiscoveredSeg){.channel_id = ch_id, .seq = seq};
    }
    plat_dir_close(&dir);
    if (err == ERR_OK && count > 1) {
        qsort(list, count, sizeof(DiscoveredSeg), seg_discovered_cmp);
    }
    SegBootHook hook = {.on_record = on_boot_record, .ctx = boot_ctx};
    for (size_t i = 0; i < count && err == ERR_OK; i++) {
        err = seg_recover_one(log, &list[i], &hook);
    }
    free(list);
    return err;
}
