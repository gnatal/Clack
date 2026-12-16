// Slack-compatible workspace export (Part 21). See export.h for the layout.
//
// Everything written comes from the hub's own database and segment log, but
// is still treated as untrusted text: strings are re-checked as UTF-8 and
// JSON-escaped, stored frames are decoded with the strict wire decoder, and
// ZIP entry names are built from validated channel names or numeric ids.

#include "export.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "core/attachment.h"
#include "core/json.h"
#include "core/profile.h"
#include "crypto/crypto.h"
#include "export_zip.h"
#include "net/protocol.h"

#define EX_VISIT_BATCH  256u
#define EX_MS_PER_DAY   86400000ll
#define EX_NAME_BYTES   64u
#define EX_PATH_BYTES   128u
#define EX_INITIAL_CAP  64u
#define EX_MAX_VERIFY_ENTRY (EXPORT_MAX_FILE_BYTES + (8u * 1024u * 1024u))

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    char display_name[PROFILE_MAX_DISPLAY_NAME_BYTES + 1];
    bool is_deleted;
} ExUser;

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    uint8_t kind;        // 0 named, 1 DM, 2 group DM.
    uint8_t visibility;  // 0 public, 1 private.
    uint64_t dm_user_ids[2];
    uint64_t creator_id;
    int64_t created_at_ms;
    bool is_archived;
    char topic[PROTO_MAX_TOPIC_BYTES + 1];
    char purpose[PROTO_MAX_DESCRIPTION_BYTES + 1];
} ExChannel;

typedef struct {
    uint64_t channel_id;
    uint64_t user_id;
} ExMember;

typedef struct {
    char path[EX_PATH_BYTES];
    uint32_t bytes;
    uint8_t sha256[CRYPTO_SHA256_BYTES];
    uint32_t messages;
} ExFile;

typedef struct {
    uint8_t *ptr;
    size_t len;
    size_t cap;
    bool has_failed;
} JsonBuf;

typedef struct {
    const ExportJob *job;
    ZipWriter *zip;
    ExUser *users;
    uint32_t user_count, user_cap;
    ExChannel *channels;
    uint32_t channel_count, channel_cap;
    ExMember *members;
    uint32_t member_count, member_cap;
    ExFile *files;
    uint32_t file_count, file_cap;
    ExportReport report;
    ErrCode load_err;
} Exporter;

// ===========================================================================
// Growable arrays and the JSON buffer
// ===========================================================================

static bool ex_grow(void **array, uint32_t *cap, uint32_t count, size_t elem, uint32_t max) {
    if (count < *cap) {
        return true;
    }
    if (*cap >= max) {
        return false;
    }
    uint32_t new_cap = (*cap == 0) ? EX_INITIAL_CAP : *cap * 2u;
    if (new_cap > max) {
        new_cap = max;
    }
    if ((size_t)new_cap > SIZE_MAX / elem) {
        return false;
    }
    void *grown = realloc(*array, (size_t)new_cap * elem);
    if (grown == NULL) {
        return false;
    }
    *array = grown;
    *cap = new_cap;
    return true;
}

static void jb_raw(JsonBuf *b, const char *text, size_t len) {
    if (b->has_failed) {
        return;
    }
    if (len > SIZE_MAX - b->len) {
        b->has_failed = true;
        return;
    }
    if (b->len + len > b->cap) {
        size_t new_cap = (b->cap == 0) ? 4096u : b->cap;
        while (new_cap < b->len + len && new_cap <= SIZE_MAX / 2u) {
            new_cap *= 2u;
        }
        uint8_t *grown = (new_cap >= b->len + len) ? realloc(b->ptr, new_cap) : NULL;
        if (grown == NULL) {
            b->has_failed = true;
            return;
        }
        b->ptr = grown;
        b->cap = new_cap;
    }
    memcpy(b->ptr + b->len, text, len);
    b->len += len;
}

static void jb_cstr(JsonBuf *b, const char *text) {
    jb_raw(b, text, strlen(text));
}

static void jb_fmt_u64(JsonBuf *b, uint64_t v) {
    char tmp[24];
    int n = snprintf(tmp, sizeof(tmp), "%" PRIu64, v);
    if (n > 0 && (size_t)n < sizeof(tmp)) {
        jb_raw(b, tmp, (size_t)n);
    }
}

// A JSON string. Invalid UTF-8 (never expected) is written as "".
static void jb_str(JsonBuf *b, StrSlice s) {
    jb_raw(b, "\"", 1);
    if (s.ptr != NULL && utf8_is_valid(s.ptr, s.len)) {
        for (size_t i = 0; i < s.len; i++) {
            unsigned char c = (unsigned char)s.ptr[i];
            if (c == '"' || c == '\\') {
                char esc[2] = {'\\', (char)c};
                jb_raw(b, esc, 2);
            } else if (c < 0x20u) {
                char esc[8];
                int n = snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
                jb_raw(b, esc, (size_t)n);
            } else {
                jb_raw(b, &s.ptr[i], 1);
            }
        }
    }
    jb_raw(b, "\"", 1);
}

// "U42", "C7", "D9", "G3": Slack-style typed ids.
static void jb_id(JsonBuf *b, char prefix, uint64_t id) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "\"%c%" PRIu64 "\"", prefix, id);
    if (n > 0 && (size_t)n < sizeof(tmp)) {
        jb_raw(b, tmp, (size_t)n);
    }
}

static void jb_key(JsonBuf *b, bool is_first, const char *key) {
    if (!is_first) {
        jb_raw(b, ",", 1);
    }
    jb_raw(b, "\"", 1);
    jb_cstr(b, key);
    jb_raw(b, "\":", 2);
}

static void jb_base64(JsonBuf *b, ByteSlice data) {
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    jb_raw(b, "\"", 1);
    for (size_t i = 0; i < data.len; i += 3) {
        uint32_t v = (uint32_t)data.ptr[i] << 16;
        size_t left = data.len - i;
        if (left > 1) {
            v |= (uint32_t)data.ptr[i + 1] << 8;
        }
        if (left > 2) {
            v |= (uint32_t)data.ptr[i + 2];
        }
        char out[4] = {alphabet[(v >> 18) & 63u], alphabet[(v >> 12) & 63u], '=', '='};
        if (left > 1) {
            out[2] = alphabet[(v >> 6) & 63u];
        }
        if (left > 2) {
            out[3] = alphabet[v & 63u];
        }
        jb_raw(b, out, 4);
    }
    jb_raw(b, "\"", 1);
}

static void jb_free(JsonBuf *b) {
    free(b->ptr);
    b->ptr = NULL;
    b->len = 0;
    b->cap = 0;
    b->has_failed = false;
}

// ===========================================================================
// Loading the directory
// ===========================================================================

static void ex_copy_text(char *dst, size_t cap, StrSlice src) {
    size_t len = 0;
    if (src.ptr != NULL && utf8_is_valid(src.ptr, src.len)) {
        len = utf8_floor_boundary(src.ptr, src.len, cap - 1u);
        memcpy(dst, src.ptr, len);
    }
    dst[len] = '\0';
}

static void ex_on_user(const SdbUser *user, void *userdata) {
    Exporter *ex = userdata;
    if (ex->load_err != ERR_OK || user->remote_global_id != 0) {
        return;  // Federated people belong to their own hub's export.
    }
    if (!ex_grow((void **)&ex->users, &ex->user_cap, ex->user_count, sizeof(ExUser), EXPORT_MAX_USERS)) {
        ex->load_err = ERR_TOO_LARGE;
        return;
    }
    ExUser *u = &ex->users[ex->user_count++];
    memset(u, 0, sizeof(*u));
    u->id = user->id;
    ex_copy_text(u->name, sizeof(u->name), user->name);
    ex_copy_text(u->display_name, sizeof(u->display_name), user->display_name);
    u->is_deleted = user->is_deactivated;
}

static void ex_on_channel(const SdbChannel *channel, void *userdata) {
    Exporter *ex = userdata;
    if (ex->load_err != ERR_OK || channel->is_deleted || channel->kind > 2u) {
        return;
    }
    if (!ex_grow((void **)&ex->channels, &ex->channel_cap, ex->channel_count, sizeof(ExChannel),
                 EXPORT_MAX_CHANNELS)) {
        ex->load_err = ERR_TOO_LARGE;
        return;
    }
    ExChannel *c = &ex->channels[ex->channel_count++];
    memset(c, 0, sizeof(*c));
    c->id = channel->id;
    ex_copy_text(c->name, sizeof(c->name), channel->name);
    c->kind = channel->kind;
    c->visibility = channel->visibility;
    c->dm_user_ids[0] = channel->dm_user_ids[0];
    c->dm_user_ids[1] = channel->dm_user_ids[1];
    c->creator_id = channel->creator_id;
    c->created_at_ms = channel->created_at_ms;
    c->is_archived = channel->is_archived;
    ex_copy_text(c->topic, sizeof(c->topic), channel->topic);
    ex_copy_text(c->purpose, sizeof(c->purpose), channel->description);
}

static void ex_on_member(uint64_t channel_id, uint64_t user_id, void *userdata) {
    Exporter *ex = userdata;
    if (ex->load_err != ERR_OK) {
        return;
    }
    if (!ex_grow((void **)&ex->members, &ex->member_cap, ex->member_count, sizeof(ExMember),
                 EXPORT_MAX_MEMBERSHIPS)) {
        ex->load_err = ERR_TOO_LARGE;
        return;
    }
    ex->members[ex->member_count++] = (ExMember){.channel_id = channel_id, .user_id = user_id};
}

static int ex_member_cmp(const void *a, const void *b) {
    const ExMember *x = a;
    const ExMember *y = b;
    if (x->channel_id != y->channel_id) {
        return (x->channel_id < y->channel_id) ? -1 : 1;
    }
    if (x->user_id != y->user_id) {
        return (x->user_id < y->user_id) ? -1 : 1;
    }
    return 0;
}

static ErrCode ex_load(Exporter *ex) {
    ErrCode err = sdb_load_users(ex->job->db, ex_on_user, ex);
    if (err == ERR_OK) {
        err = sdb_load_channels(ex->job->db, ex_on_channel, ex);
    }
    if (err == ERR_OK) {
        err = sdb_load_members(ex->job->db, ex_on_member, ex);
    }
    if (err == ERR_OK) {
        err = ex->load_err;
    }
    if (err == ERR_OK && ex->member_count > 1) {
        qsort(ex->members, ex->member_count, sizeof(ExMember), ex_member_cmp);
    }
    return err;
}

// First membership row of a channel (rows are sorted), or member_count.
static uint32_t ex_members_start(const Exporter *ex, uint64_t channel_id) {
    uint32_t lo = 0;
    uint32_t hi = ex->member_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (ex->members[mid].channel_id < channel_id) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo;
}

static bool ex_is_member(const Exporter *ex, const ExChannel *c, uint64_t user_id) {
    if (c->kind == 1u) {
        return c->dm_user_ids[0] == user_id || c->dm_user_ids[1] == user_id;
    }
    for (uint32_t i = ex_members_start(ex, c->id); i < ex->member_count && ex->members[i].channel_id == c->id;
         i++) {
        if (ex->members[i].user_id == user_id) {
            return true;
        }
    }
    return false;
}

static bool ex_includes_channel(const Exporter *ex, const ExChannel *c) {
    return ex->job->user_id == 0 || ex_is_member(ex, c, ex->job->user_id);
}

// ===========================================================================
// Entries and the manifest
// ===========================================================================

static ErrCode ex_add_file(Exporter *ex, const char *path, JsonBuf *buf, uint32_t messages) {
    if (buf->has_failed) {
        return ERR_OUT_OF_MEMORY;
    }
    if (buf->len > UINT32_MAX || strlen(path) >= EX_PATH_BYTES) {
        return ERR_TOO_LARGE;
    }
    if (!ex_grow((void **)&ex->files, &ex->file_cap, ex->file_count, sizeof(ExFile), ZIP_MAX_ENTRIES - 1u)) {
        return ERR_TOO_LARGE;
    }
    ByteSlice data = bytes_make(buf->ptr, buf->len);
    ErrCode err = zip_writer_add(ex->zip, str_from_cstr(path), data);
    if (err != ERR_OK) {
        return err;
    }
    ExFile *f = &ex->files[ex->file_count++];
    memset(f, 0, sizeof(*f));
    snprintf(f->path, sizeof(f->path), "%s", path);
    f->bytes = (uint32_t)buf->len;
    f->messages = messages;
    crypto_sha256(data, f->sha256);
    return ERR_OK;
}

static void ex_write_manifest(const Exporter *ex, JsonBuf *b) {
    jb_cstr(b, "{\"format\":\"" EXPORT_FORMAT "\",\"exported_at_ms\":");
    jb_fmt_u64(b, (uint64_t)((ex->job->now_ms > 0) ? ex->job->now_ms : 0));
    jb_cstr(b, (ex->job->user_id == 0) ? ",\"scope\":\"workspace\",\"user_id\":" : ",\"scope\":\"user\",\"user_id\":");
    jb_fmt_u64(b, ex->job->user_id);
    jb_cstr(b, ",\"messages\":");
    jb_fmt_u64(b, ex->report.messages);
    jb_cstr(b, ",\"files\":[");
    for (uint32_t i = 0; i < ex->file_count; i++) {
        const ExFile *f = &ex->files[i];
        char hex[ATTACH_HEX_CHARS + 1];
        attachment_hex(f->sha256, hex);
        jb_cstr(b, (i == 0) ? "{\"path\":" : ",{\"path\":");
        jb_str(b, str_from_cstr(f->path));
        jb_cstr(b, ",\"bytes\":");
        jb_fmt_u64(b, f->bytes);
        jb_cstr(b, ",\"messages\":");
        jb_fmt_u64(b, f->messages);
        jb_cstr(b, ",\"sha256\":\"");
        jb_cstr(b, hex);
        jb_cstr(b, "\"}");
    }
    jb_cstr(b, "]}\n");
}

// ===========================================================================
// users.json and the conversation lists
// ===========================================================================

static void ex_write_user(JsonBuf *b, const ExUser *u) {
    jb_key(b, true, "id");
    jb_id(b, 'U', u->id);
    jb_key(b, false, "name");
    jb_str(b, str_from_cstr(u->name));
    jb_key(b, false, "real_name");
    jb_str(b, str_from_cstr(u->display_name));
    jb_key(b, false, "deleted");
    jb_cstr(b, u->is_deleted ? "true" : "false");
    jb_cstr(b, ",\"is_bot\":false,\"profile\":{\"display_name\":");
    jb_str(b, str_from_cstr(u->display_name));
    jb_cstr(b, "}");
}

static ErrCode ex_write_users(Exporter *ex) {
    JsonBuf b = {0};
    jb_raw(&b, "[", 1);
    bool is_first = true;
    for (uint32_t i = 0; i < ex->user_count; i++) {
        const ExUser *u = &ex->users[i];
        if (ex->job->user_id != 0 && u->id != ex->job->user_id) {
            continue;
        }
        jb_cstr(&b, is_first ? "{" : ",{");
        ex_write_user(&b, u);
        jb_raw(&b, "}", 1);
        is_first = false;
        ex->report.users++;
    }
    jb_cstr(&b, "]\n");
    ErrCode err = ex_add_file(ex, "users.json", &b, 0);
    jb_free(&b);
    return err;
}

static void ex_write_members(const Exporter *ex, JsonBuf *b, const ExChannel *c) {
    jb_cstr(b, ",\"members\":[");
    if (c->kind == 1u) {
        jb_id(b, 'U', c->dm_user_ids[0]);
        if (c->dm_user_ids[1] != c->dm_user_ids[0]) {
            jb_raw(b, ",", 1);
            jb_id(b, 'U', c->dm_user_ids[1]);
        }
    } else {
        bool is_first = true;
        for (uint32_t i = ex_members_start(ex, c->id);
             i < ex->member_count && ex->members[i].channel_id == c->id; i++) {
            if (!is_first) {
                jb_raw(b, ",", 1);
            }
            jb_id(b, 'U', ex->members[i].user_id);
            is_first = false;
        }
    }
    jb_raw(b, "]", 1);
}

static char ex_channel_prefix(const ExChannel *c) {
    if (c->kind == 1u) {
        return 'D';
    }
    if (c->kind == 2u) {
        return 'G';
    }
    return 'C';
}

static void ex_write_channel(const Exporter *ex, JsonBuf *b, const ExChannel *c) {
    jb_key(b, true, "id");
    jb_id(b, ex_channel_prefix(c), c->id);
    if (c->kind == 0u) {
        jb_key(b, false, "name");
        jb_str(b, str_from_cstr(c->name));
        jb_cstr(b, (strcmp(c->name, "general") == 0) ? ",\"is_general\":true" : ",\"is_general\":false");
        jb_cstr(b, c->is_archived ? ",\"is_archived\":true" : ",\"is_archived\":false");
        jb_key(b, false, "creator");
        jb_id(b, 'U', c->creator_id);
        jb_cstr(b, ",\"topic\":{\"value\":");
        jb_str(b, str_from_cstr(c->topic));
        jb_cstr(b, "},\"purpose\":{\"value\":");
        jb_str(b, str_from_cstr(c->purpose));
        jb_raw(b, "}", 1);
    }
    jb_key(b, false, "created");
    jb_fmt_u64(b, (uint64_t)((c->created_at_ms > 0) ? c->created_at_ms / 1000 : 0));
    ex_write_members(ex, b, c);
}

typedef enum {
    EX_LIST_PUBLIC,
    EX_LIST_PRIVATE,
    EX_LIST_DMS,
    EX_LIST_MPIMS,
} ExList;

static bool ex_channel_in_list(const ExChannel *c, ExList list) {
    switch (list) {
    case EX_LIST_PUBLIC:  return c->kind == 0u && c->visibility == 0u;
    case EX_LIST_PRIVATE: return c->kind == 0u && c->visibility != 0u;
    case EX_LIST_DMS:     return c->kind == 1u;
    case EX_LIST_MPIMS:   return c->kind == 2u;
    }
    return false;
}

static ErrCode ex_write_list(Exporter *ex, ExList list, const char *path) {
    JsonBuf b = {0};
    jb_raw(&b, "[", 1);
    bool is_first = true;
    for (uint32_t i = 0; i < ex->channel_count; i++) {
        const ExChannel *c = &ex->channels[i];
        if (!ex_channel_in_list(c, list) || !ex_includes_channel(ex, c)) {
            continue;
        }
        jb_cstr(&b, is_first ? "{" : ",{");
        ex_write_channel(ex, &b, c);
        jb_raw(&b, "}", 1);
        is_first = false;
    }
    jb_cstr(&b, "]\n");
    ErrCode err = ex_add_file(ex, path, &b, 0);
    jb_free(&b);
    return err;
}

// ===========================================================================
// Message day files
// ===========================================================================

typedef struct {
    Exporter *ex;
    const ExChannel *channel;
    char folder[EX_NAME_BYTES];
    JsonBuf day;
    int64_t day_index;
    uint32_t day_messages;
    uint32_t part;
    uint64_t last_id;
    uint32_t visited;
    ErrCode err;
} DayWalk;

// Proleptic Gregorian date from days since 1970-01-01 (H. Hinnant).
static void ex_civil_from_days(int64_t z, int64_t *y, unsigned *m, unsigned *d) {
    z += 719468;
    int64_t era = ((z >= 0) ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    unsigned mp = (5u * doy + 2u) / 153u;
    *d = doy - (153u * mp + 2u) / 5u + 1u;
    *m = (mp < 10u) ? mp + 3u : mp - 9u;
    *y = (int64_t)yoe + era * 400 + ((*m <= 2u) ? 1 : 0);
}

static ErrCode ex_flush_day(DayWalk *w) {
    if (w->day_messages == 0) {
        return ERR_OK;
    }
    jb_cstr(&w->day, "]\n");
    int64_t year = 0;
    unsigned month = 0;
    unsigned mday = 0;
    ex_civil_from_days(w->day_index, &year, &month, &mday);
    char path[EX_PATH_BYTES];
    int n = (w->part == 0)
                ? snprintf(path, sizeof(path), "%s/%04" PRId64 "-%02u-%02u.json", w->folder, year, month, mday)
                : snprintf(path, sizeof(path), "%s/%04" PRId64 "-%02u-%02u_%u.json", w->folder, year, month, mday,
                           w->part + 1u);
    ErrCode err = (n > 0 && (size_t)n < sizeof(path)) ? ex_add_file(w->ex, path, &w->day, w->day_messages)
                                                      : ERR_BUFFER_TOO_SMALL;
    w->day.len = 0;
    w->day.has_failed = false;
    w->day_messages = 0;
    return err;
}

static void ex_write_ts(JsonBuf *b, int64_t ms) {
    char tmp[40];
    int64_t safe = (ms > 0) ? ms : 0;
    int n = snprintf(tmp, sizeof(tmp), "\"%" PRId64 ".%03" PRId64 "000\"", safe / 1000, safe % 1000);
    if (n > 0 && (size_t)n < sizeof(tmp)) {
        jb_raw(b, tmp, (size_t)n);
    }
}

static void ex_write_plain(JsonBuf *b, const Packet *p) {
    jb_key(b, false, "text");
    jb_str(b, p->data.message.text);
    if (!p->data.message.has_attachment) {
        return;
    }
    const Attachment *a = &p->data.message.attachment;
    char hex[ATTACH_HEX_CHARS + 1];
    attachment_hex(a->sha256, hex);
    jb_cstr(b, ",\"files\":[{\"id\":\"");
    jb_cstr(b, hex);
    jb_cstr(b, "\",\"name\":");
    jb_str(b, str_make(a->name, a->name_len));
    jb_cstr(b, ",\"size\":");
    jb_fmt_u64(b, a->size);
    jb_cstr(b, "}]");
}

static void ex_write_message(JsonBuf *b, const SegRecordView *rec, bool is_redacted) {
    Packet p = {0};
    bool is_plain = rec->opcode == (uint8_t)PACKET_MESSAGE &&
                    proto_packet_decode(rec->payload, PROTO_DIR_TO_CLIENT, &p) == ERR_OK &&
                    p.type == PACKET_MESSAGE;
    jb_cstr(b, "{\"type\":\"message\",\"user\":");
    jb_id(b, 'U', rec->author_id);
    jb_key(b, false, "ts");
    ex_write_ts(b, rec->timestamp_ms);
    jb_cstr(b, ",\"client_msg_id\":\"clack-");
    jb_fmt_u64(b, rec->message_id);
    jb_raw(b, "\"", 1);
    if (is_plain) {
        ex_write_plain(b, &p);
    } else {
        jb_cstr(b, ",\"text\":\"\"");
    }
    jb_cstr(b, ",\"clack\":{\"message_id\":");
    jb_fmt_u64(b, rec->message_id);
    jb_cstr(b, is_plain ? ",\"encrypted\":false" : ",\"encrypted\":true");
    jb_cstr(b, is_redacted ? ",\"deleted\":true" : ",\"deleted\":false");
    jb_cstr(b, ",\"record\":");
    jb_base64(b, rec->payload);
    jb_cstr(b, "}}");
}

static bool ex_on_record(const SegRecordView *rec, void *userdata) {
    DayWalk *w = userdata;
    w->last_id = rec->message_id;
    w->visited++;
    if (w->ex->job->user_id != 0 && rec->author_id != w->ex->job->user_id) {
        return true;
    }
    bool is_redacted = false;
    if (sdb_record_is_redacted(w->ex->job->db, rec->message_id, &is_redacted) != ERR_OK) {
        is_redacted = false;
    }
    if (is_redacted && !w->ex->job->include_deleted) {
        return true;
    }
    // Days only move forward, so a skewed clock cannot repeat a file name.
    int64_t day = ((rec->timestamp_ms > 0) ? rec->timestamp_ms : 0) / EX_MS_PER_DAY;
    if (w->day_messages > 0 && day > w->day_index) {
        w->err = ex_flush_day(w);
    } else if (w->day.len >= EXPORT_MAX_FILE_BYTES) {
        w->err = ex_flush_day(w);
        w->part++;  // Same day, next "_N" file.
    }
    if (w->day_messages == 0 && day > w->day_index) {
        w->day_index = day;
        w->part = 0;
    }
    jb_raw(&w->day, (w->day_messages == 0) ? "[" : ",", 1);
    ex_write_message(&w->day, rec, is_redacted);
    w->day_messages++;
    w->ex->report.messages++;
    return w->err == ERR_OK;
}

static void ex_folder_name(const ExChannel *c, char *out, size_t cap) {
    if (c->kind == 0u && zip_name_is_safe(str_from_cstr(c->name))) {
        snprintf(out, cap, "%s", c->name);
        return;
    }
    snprintf(out, cap, "%c%" PRIu64, ex_channel_prefix(c), c->id);
}

static ErrCode ex_write_channel_messages(Exporter *ex, const ExChannel *c) {
    DayWalk w = {.ex = ex, .channel = c, .day_index = 0};
    ex_folder_name(c, w.folder, sizeof(w.folder));
    ErrCode err = ERR_OK;
    for (;;) {
        uint32_t before = w.visited;
        err = seglog_visit_after(ex->job->seglog, c->id, w.last_id, EX_VISIT_BATCH, ex_on_record, &w);
        if (err == ERR_OK) {
            err = w.err;
        }
        if (err != ERR_OK || w.visited - before < EX_VISIT_BATCH) {
            break;
        }
    }
    if (err == ERR_OK) {
        err = ex_flush_day(&w);
    }
    jb_free(&w.day);
    return err;
}

static ErrCode ex_write_all(Exporter *ex) {
    ErrCode err = ex_write_users(ex);
    if (err == ERR_OK) {
        err = ex_write_list(ex, EX_LIST_PUBLIC, "channels.json");
    }
    if (err == ERR_OK) {
        err = ex_write_list(ex, EX_LIST_PRIVATE, "groups.json");
    }
    if (err == ERR_OK) {
        err = ex_write_list(ex, EX_LIST_DMS, "dms.json");
    }
    if (err == ERR_OK) {
        err = ex_write_list(ex, EX_LIST_MPIMS, "mpims.json");
    }
    for (uint32_t i = 0; err == ERR_OK && i < ex->channel_count; i++) {
        const ExChannel *c = &ex->channels[i];
        if (!ex_includes_channel(ex, c)) {
            continue;
        }
        ex->report.conversations++;
        err = ex_write_channel_messages(ex, c);
    }
    return err;
}

static void ex_free(Exporter *ex) {
    free(ex->users);
    ex->users = NULL;
    free(ex->channels);
    ex->channels = NULL;
    free(ex->members);
    ex->members = NULL;
    free(ex->files);
    ex->files = NULL;
    zip_writer_destroy(&ex->zip);
}

ErrCode export_write_zip(const ExportJob *job, FILE *out, ExportReport *out_report) {
    if (job == NULL || job->db == NULL || job->seglog == NULL || out == NULL) {
        return ERR_INVALID_ARG;
    }
    Exporter ex = {.job = job};
    ErrCode err = zip_writer_create(out, &ex.zip);
    if (err == ERR_OK) {
        err = ex_load(&ex);
    }
    if (err == ERR_OK) {
        err = ex_write_all(&ex);
    }
    if (err == ERR_OK) {
        JsonBuf manifest = {0};
        ex_write_manifest(&ex, &manifest);
        err = manifest.has_failed ? ERR_OUT_OF_MEMORY
                                  : zip_writer_add(ex.zip, str_from_cstr(EXPORT_MANIFEST_NAME),
                                                   bytes_make(manifest.ptr, manifest.len));
        jb_free(&manifest);
    }
    if (err == ERR_OK) {
        err = zip_writer_finish(ex.zip, &ex.report.bytes);
        ex.report.files = ex.file_count + 1u;
    }
    if (err == ERR_OK && out_report != NULL) {
        *out_report = ex.report;
    }
    ex_free(&ex);
    return err;
}

// ===========================================================================
// Verification
// ===========================================================================

typedef struct {
    ExFile *files;
    uint32_t count, cap;
    uint8_t *manifest;
    size_t manifest_len;
    bool is_manifest_last;
    ErrCode err;
} VerifyWalk;

static bool ex_verify_entry(StrSlice name, ByteSlice data, void *userdata) {
    VerifyWalk *v = userdata;
    if (v->manifest != NULL) {
        v->err = ERR_MALFORMED_PACKET;  // Nothing may follow the manifest.
        return false;
    }
    if (str_equals(name, str_from_cstr(EXPORT_MANIFEST_NAME))) {
        v->manifest = malloc((data.len > 0) ? data.len : 1u);
        if (v->manifest == NULL) {
            v->err = ERR_OUT_OF_MEMORY;
            return false;
        }
        memcpy(v->manifest, data.ptr, data.len);
        v->manifest_len = data.len;
        return true;
    }
    if (name.len >= EX_PATH_BYTES || data.len > UINT32_MAX ||
        !ex_grow((void **)&v->files, &v->cap, v->count, sizeof(ExFile), ZIP_MAX_ENTRIES)) {
        v->err = ERR_TOO_LARGE;
        return false;
    }
    ExFile *f = &v->files[v->count++];
    memset(f, 0, sizeof(*f));
    memcpy(f->path, name.ptr, name.len);
    f->bytes = (uint32_t)data.len;
    crypto_sha256(data, f->sha256);
    return true;
}

// One manifest file record must match archive entry `expect` exactly.
static ErrCode ex_verify_record(const char *text, const JsonToken *t, size_t count, int32_t obj,
                                const ExFile *expect, uint64_t *messages) {
    int32_t path = json_object_find(text, t, count, obj, "path");
    int32_t bytes = json_object_find(text, t, count, obj, "bytes");
    int32_t sha = json_object_find(text, t, count, obj, "sha256");
    int32_t msgs = json_object_find(text, t, count, obj, "messages");
    int64_t n_bytes = -1;
    int64_t n_msgs = -1;
    if (path < 0 || bytes < 0 || sha < 0 || msgs < 0 || json_int64(text, &t[bytes], &n_bytes) != ERR_OK ||
        json_int64(text, &t[msgs], &n_msgs) != ERR_OK || n_msgs < 0) {
        return ERR_MALFORMED_PACKET;
    }
    char hex[ATTACH_HEX_CHARS + 1];
    attachment_hex(expect->sha256, hex);
    if (!json_string_equals(text, &t[path], expect->path) || !json_string_equals(text, &t[sha], hex) ||
        n_bytes != (int64_t)expect->bytes) {
        return ERR_INTEGRITY;
    }
    *messages += (uint64_t)n_msgs;
    return ERR_OK;
}

static ErrCode ex_verify_manifest(const VerifyWalk *v, ExportReport *report) {
    size_t cap = (size_t)v->count * 12u + 32u;
    JsonToken *tokens = calloc(cap, sizeof(JsonToken));
    if (tokens == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    const char *text = (const char *)v->manifest;
    size_t count = 0;
    ErrCode err = json_parse(text, v->manifest_len, tokens, cap, &count);
    int32_t format = (err == ERR_OK) ? json_object_find(text, tokens, count, 0, "format") : -1;
    int32_t files = (err == ERR_OK) ? json_object_find(text, tokens, count, 0, "files") : -1;
    int32_t total = (err == ERR_OK) ? json_object_find(text, tokens, count, 0, "messages") : -1;
    if (err == ERR_OK && (format < 0 || !json_string_equals(text, &tokens[format], EXPORT_FORMAT) || files < 0 ||
                          tokens[files].type != JSON_ARRAY || tokens[files].size != v->count || total < 0)) {
        err = ERR_MALFORMED_PACKET;
    }
    uint64_t messages = 0;
    for (uint32_t i = 0; err == ERR_OK && i < v->count; i++) {
        int32_t obj = json_array_at(tokens, count, files, i);
        err = (obj >= 0 && tokens[obj].type == JSON_OBJECT)
                  ? ex_verify_record(text, tokens, count, obj, &v->files[i], &messages)
                  : ERR_MALFORMED_PACKET;
    }
    int64_t declared = -1;
    if (err == ERR_OK && (json_int64(text, &tokens[total], &declared) != ERR_OK || declared < 0 ||
                          (uint64_t)declared != messages)) {
        err = ERR_INTEGRITY;
    }
    if (err == ERR_OK) {
        report->messages = messages;
    }
    free(tokens);
    tokens = NULL;
    return err;
}

ErrCode export_verify_zip(FILE *in, ExportReport *out_report) {
    if (in == NULL) {
        return ERR_INVALID_ARG;
    }
    VerifyWalk v = {0};
    uint32_t entries = 0;
    ErrCode err = zip_check(in, EX_MAX_VERIFY_ENTRY, ex_verify_entry, &v, &entries);
    if (err == ERR_OK) {
        err = v.err;
    }
    if (err == ERR_OK && v.manifest == NULL) {
        err = ERR_NOT_FOUND;
    }
    ExportReport report = {.files = entries};
    if (err == ERR_OK) {
        err = ex_verify_manifest(&v, &report);
    }
    if (err == ERR_OK && out_report != NULL) {
        *out_report = report;
    }
    free(v.files);
    v.files = NULL;
    free(v.manifest);
    v.manifest = NULL;
    return err;
}
