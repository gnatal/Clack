#ifndef CLACK_SERVER_EXPORT_H
#define CLACK_SERVER_EXPORT_H

#include <stdint.h>
#include <stdio.h>

#include "core/err.h"
#include "storage/segment_log.h"
#include "storage/server_db.h"

#define EXPORT_FORMAT           "clack-export-v1"
#define EXPORT_MANIFEST_NAME    "manifest.json"
#define EXPORT_MAX_FILE_BYTES   (32u * 1024u * 1024u)
#define EXPORT_MAX_USERS        100000u
#define EXPORT_MAX_CHANNELS     100000u
#define EXPORT_MAX_MEMBERSHIPS  4000000u

typedef struct {
    ServerDb *db;
    const SegmentLog *seglog;
    uint64_t user_id;
    int64_t now_ms;
    bool include_deleted;
} ExportJob;

typedef struct {
    uint32_t users;
    uint32_t conversations;
    uint64_t messages;
    uint32_t files;
    uint64_t bytes;
} ExportReport;

ErrCode export_write_zip(const ExportJob *job, FILE *out, ExportReport *out_report);

ErrCode export_verify_zip(FILE *in, ExportReport *out_report);

#endif
