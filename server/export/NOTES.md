# `server/export/` Notes

Offline Slack-compatible export and the clack_export tool.

## `export.c`
- **File overview:** Slack-compatible workspace export (Part 21). See export.h for the layout.
- **File overview:** Everything written comes from the hub's own database and segment log, but is still treated as untrusted text: strings are re-checked as UTF-8 and JSON-escaped, stored frames are decoded with the strict wire decoder, and ZIP entry names are built from validated channel names or numeric ids.
- `uint8_t kind;` — 0 named, 1 DM, 2 group DM.
- `uint8_t visibility;` — 0 public, 1 private.
- `static bool ex_grow(void **array, uint32_t *cap, uint32_t count, size_t elem, uint32_t max) {` — Growable arrays and the JSON buffer
- `static void jb_str(JsonBuf *b, StrSlice s) {` — A JSON string. Invalid UTF-8 (never expected) is written as "".
- `static void jb_id(JsonBuf *b, char prefix, uint64_t id) {` — "U42", "C7", "D9", "G3": Slack-style typed ids.
- `static void ex_copy_text(char *dst, size_t cap, StrSlice src) {` — Loading the directory
- `return;` — Federated people belong to their own hub's export.
- `static uint32_t ex_members_start(const Exporter *ex, uint64_t channel_id) {` — First membership row of a channel (rows are sorted), or member_count.
- `static ErrCode ex_add_file(Exporter *ex, const char *path, JsonBuf *buf, uint32_t messages) {` — Entries and the manifest
- `static void ex_write_user(JsonBuf *b, const ExUser *u) {` — users.json and the conversation lists
- `typedef struct {` — Message day files
- `static void ex_civil_from_days(int64_t z, int64_t *y, unsigned *m, unsigned *d) {` — Proleptic Gregorian date from days since 1970-01-01 (H. Hinnant).
- `int64_t day = ((rec->timestamp_ms > 0) ? rec->timestamp_ms : 0) / EX_MS_PER_DAY;` — Days only move forward, so a skewed clock cannot repeat a file name.
- `w->part++;` — Same day, next "_N" file.
- `typedef struct {` — Verification
- `v->err = ERR_MALFORMED_PACKET;` — Nothing may follow the manifest.
- `static ErrCode ex_verify_record(const char *text, const JsonToken *t, size_t count, int32_t obj,` — One manifest file record must match archive entry `expect` exactly.

## `export.h`
- `#define EXPORT_FORMAT           "clack-export-v1"` — Part 21: Slack-compatible workspace export (JSON in a ZIP).
- `#define EXPORT_FORMAT           "clack-export-v1"` — Layout (the Slack export shape, so existing tooling can read it): users.json, channels.json (public), groups.json (private), dms.json, mpims.json, then "<conversation>/<YYYY-MM-DD>.json" message arrays (a #channel's folder is its name; a DM's or group DM's is its id), and last manifest.json: {"format":"clack-export-v1", ..., "files":[{path, bytes, sha256, messages}]} so a copy can be checked end to end.
- `#define EXPORT_FORMAT           "clack-export-v1"` — End-to-end encrypted messages stay encrypted: the hub never holds the keys. Each message carries "clack":{"message_id", "encrypted", "record"} where record is the stored frame payload in base64; legacy plaintext messages also carry "text". Attachment blobs are listed, not embedded (they are ciphertext too; --backup copies them).
- `#define EXPORT_FORMAT           "clack-export-v1"` — A user export (user_id != 0) holds that person's profile, the conversations they are in, and only the messages they wrote.
- `#define EXPORT_MAX_FILE_BYTES   (32u * 1024u * 1024u)` — A day file splits past this.
- `uint64_t user_id;` — 0 = the whole workspace.
- `int64_t now_ms;` — Wall clock, recorded in the manifest.
- `bool include_deleted;` — Legal hold: keep moderator-removed messages (flagged).
- `uint32_t files;` — ZIP entries, the manifest included.
- `uint64_t bytes;` — Archive size.
- `ErrCode export_verify_zip(FILE *in, ExportReport *out_report);` — Checks an export end to end: ZIP structure and CRCs, then every entry's SHA-256, size and message count against manifest.json, and that nothing is missing or extra. out_report->messages is the manifest's total.

## `export_main.c`
- **File overview:** clack_export (Part 21): Slack-compatible workspace export, offline.
- **File overview:** clack_export [--db clack-server.db] [--seg-dir clack-server-segments] [--user <name>] <out.zip> clack_export --verify <file.zip>
- `#include <stdio.h>` — Stop the hub first (or use the Admin Console's Export, which runs inside it). End-to-end encrypted messages stay encrypted in the archive.
- `*i = argc + 1;` — Bad usage: stop with an error.

## `export_zip.c`
- **File overview:** Stored-only ZIP writer and strict checker (Part 21 workspace exports). Layout per APPNOTE.TXT: local header + data per entry, then the central directory, then the end-of-central-directory record. All integers are little-endian.
- `#define ZIP_DOS_DATE       0x0021u` — 1980-01-01: archives are reproducible.
- `typedef struct {` — Checker
- `bool is_single_disk = zip_get16(end + 4) == 0 && zip_get16(end + 6) == 0 &&` — Our archives carry no comment, so the record sits exactly at the end.
- `static ErrCode zip_parse_central(const ZipReader *r, size_t *pos, ZipEntry *e) {` — Parses central entry i at *pos into e; checks it is well formed.
- `static ErrCode zip_check_local(const ZipReader *r, const ZipEntry *e, uint64_t *out_data_at) {` — The local header must repeat the central entry exactly.
- `uint64_t next_free = 0;` — Entries must be in order and not overlap.

## `export_zip.h`
- `#define ZIP_MAX_ENTRIES     65000u` — Part 21: a minimal ZIP archive writer and checker for workspace exports.
- `#define ZIP_MAX_ENTRIES     65000u` — Entries are STORED (no compression: message bodies are E2EE ciphertext and would not shrink) with the UTF-8 name flag set. No ZIP64: an archive stays under 4 GiB and 65535 entries, and the writer refuses (ERR_TOO_LARGE) to go past either instead of producing a file other tools would misread.
- `#define ZIP_MAX_ENTRIES     65000u` — Entry names are generated by the exporter, never taken from user input alone: zip_name_is_safe() rejects absolute paths, "..", backslashes and control characters so an extracted archive cannot escape its directory.
- `#define ZIP_MAX_ARCHIVE     0xFFFF0000ull` — Leaves room for the directory.
- `ErrCode zip_writer_create(FILE *out, ZipWriter **out_writer);` — Takes no ownership of `out`; the caller closes it after zip_writer_finish.
- `ErrCode zip_writer_finish(ZipWriter *writer, uint64_t *out_bytes);` — Writes the central directory. Returns the archive's total size.
- `typedef bool (*ZipEntryVisitor)(StrSlice name, ByteSlice data, void *userdata);` — Called for each entry of a checked archive with its verified content. `data` is valid only during the call. Return false to stop (ERR_OK).
- `ErrCode zip_check(FILE *in, uint64_t max_entry_bytes, ZipEntryVisitor visit, void *userdata,` — Re-reads an archive: every local header must match the central directory, every CRC-32 must match, names must be safe, and entries must not overlap. Entries above max_entry_bytes are refused (ERR_TOO_LARGE).
