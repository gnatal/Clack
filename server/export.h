#ifndef CLACK_SERVER_EXPORT_H
#define CLACK_SERVER_EXPORT_H

#include <stdint.h>
#include <stdio.h>

#include "core/err.h"
#include "segment_log.h"
#include "server_db.h"

// Part 21: Slack-compatible workspace export (JSON in a ZIP).
//
// Layout (the Slack export shape, so existing tooling can read it):
//   users.json, channels.json (public), groups.json (private), dms.json,
//   mpims.json, then "<conversation>/<YYYY-MM-DD>.json" message arrays
//   (a #channel's folder is its name; a DM's or group DM's is its id), and
//   last manifest.json: {"format":"clack-export-v1", ..., "files":[{path,
//   bytes, sha256, messages}]} so a copy can be checked end to end.
//
// End-to-end encrypted messages stay encrypted: the hub never holds the
// keys. Each message carries "clack":{"message_id", "encrypted", "record"}
// where record is the stored frame payload in base64; legacy plaintext
// messages also carry "text". Attachment blobs are listed, not embedded
// (they are ciphertext too; --backup copies them).
//
// A user export (user_id != 0) holds that person's profile, the
// conversations they are in, and only the messages they wrote.

#define EXPORT_FORMAT           "clack-export-v1"
#define EXPORT_MANIFEST_NAME    "manifest.json"
#define EXPORT_MAX_FILE_BYTES   (32u * 1024u * 1024u)  // A day file splits past this.
#define EXPORT_MAX_USERS        100000u
#define EXPORT_MAX_CHANNELS     100000u
#define EXPORT_MAX_MEMBERSHIPS  4000000u

typedef struct {
    ServerDb *db;
    const SegmentLog *seglog;
    uint64_t user_id;  // 0 = the whole workspace.
    int64_t now_ms;    // Wall clock, recorded in the manifest.
    bool include_deleted;  // Legal hold: keep moderator-removed messages (flagged).
} ExportJob;

typedef struct {
    uint32_t users;
    uint32_t conversations;
    uint64_t messages;
    uint32_t files;  // ZIP entries, the manifest included.
    uint64_t bytes;  // Archive size.
} ExportReport;

ErrCode export_write_zip(const ExportJob *job, FILE *out, ExportReport *out_report);

// Checks an export end to end: ZIP structure and CRCs, then every entry's
// SHA-256, size and message count against manifest.json, and that nothing
// is missing or extra. out_report->messages is the manifest's total.
ErrCode export_verify_zip(FILE *in, ExportReport *out_report);

#endif
