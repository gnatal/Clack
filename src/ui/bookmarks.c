#include "ui/bookmarks.h"

#include <string.h>

#include "core/endian.h"
#include "core/unicode.h"

#define PERSONAL_SYNC_FORMAT_V1 1u

void bookmarks_clear(BookmarkTable *table) {
    if (table != NULL) {
        memset(table, 0, sizeof(*table));
    }
}

static bool bookmark_status_is_valid(uint8_t raw) {
    return raw <= (uint8_t)BOOKMARK_ARCHIVED;
}

static bool bookmark_item_is_valid(const BookmarkItem *item) {
    if (item == NULL || item->channel_id == 0 || item->message_id == 0 ||
        item->saved_at_ms < 0 || !bookmark_status_is_valid((uint8_t)item->status)) {
        return false;
    }
    size_t len = strnlen(item->preview, sizeof(item->preview));
    if (len > BOOKMARK_PREVIEW_BYTES) {
        return false;
    }
    StrSlice s = str_make(item->preview, len);
    return len == 0 || (utf8_is_valid(s.ptr, s.len) && !str_has_control_chars(s, false));
}

BookmarkItem *bookmarks_find(BookmarkTable *table, uint64_t channel_id, uint64_t message_id) {
    if (table == NULL || channel_id == 0 || message_id == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < table->count; i++) {
        if (table->items[i].channel_id == channel_id && table->items[i].message_id == message_id) {
            return &table->items[i];
        }
    }
    return NULL;
}

const BookmarkItem *bookmarks_find_const(const BookmarkTable *table, uint64_t channel_id,
                                         uint64_t message_id) {
    if (table == NULL || channel_id == 0 || message_id == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < table->count; i++) {
        if (table->items[i].channel_id == channel_id && table->items[i].message_id == message_id) {
            return &table->items[i];
        }
    }
    return NULL;
}

bool bookmarks_contains(const BookmarkTable *table, uint64_t channel_id, uint64_t message_id) {
    return bookmarks_find_const(table, channel_id, message_id) != NULL;
}

bool bookmarks_upsert(BookmarkTable *table, const BookmarkItem *item) {
    if (table == NULL || !bookmark_item_is_valid(item)) {
        return false;
    }
    BookmarkItem *existing = bookmarks_find(table, item->channel_id, item->message_id);
    if (existing != NULL) {
        *existing = *item;
        return true;
    }
    if (table->count >= BOOKMARKS_MAX_COUNT) {
        return false;
    }
    table->items[table->count++] = *item;
    return true;
}

bool bookmarks_set_status(BookmarkTable *table, uint64_t channel_id, uint64_t message_id,
                          BookmarkStatus status) {
    BookmarkItem *item = bookmarks_find(table, channel_id, message_id);
    if (item == NULL || !bookmark_status_is_valid((uint8_t)status)) {
        return false;
    }
    item->status = status;
    return true;
}

bool bookmarks_remove(BookmarkTable *table, uint64_t channel_id, uint64_t message_id) {
    if (table == NULL || channel_id == 0 || message_id == 0) {
        return false;
    }
    for (uint32_t i = 0; i < table->count; i++) {
        if (table->items[i].channel_id == channel_id && table->items[i].message_id == message_id) {
            for (uint32_t j = i; j + 1u < table->count; j++) {
                table->items[j] = table->items[j + 1u];
            }
            table->count--;
            memset(&table->items[table->count], 0, sizeof(table->items[table->count]));
            return true;
        }
    }
    return false;
}

uint32_t bookmarks_count_by_status(const BookmarkTable *table, BookmarkStatus status) {
    if (table == NULL) {
        return 0;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < table->count; i++) {
        if (table->items[i].status == status) {
            n++;
        }
    }
    return n;
}

// ===========================================================================
// Personal Sync Binary Codec (v1)
// ===========================================================================

typedef struct {
    uint8_t *out;
    size_t cap;
    size_t pos;
    bool overflowed;
} SyncWriter;

static uint8_t *sync_claim(SyncWriter *w, size_t count) {
    if (w->overflowed || count > w->cap - w->pos) {
        w->overflowed = true;
        return NULL;
    }
    uint8_t *p = w->out + w->pos;
    w->pos += count;
    return p;
}

static void sync_put_u8(SyncWriter *w, uint8_t v) {
    uint8_t *p = sync_claim(w, 1u);
    if (p != NULL) {
        p[0] = v;
    }
}

static void sync_put_u64(SyncWriter *w, uint64_t v) {
    uint8_t *p = sync_claim(w, 8u);
    if (p != NULL) {
        clack_write_u64_le(p, v);
    }
}

static void sync_put_bytes(SyncWriter *w, const char *s, size_t len) {
    uint8_t *p = sync_claim(w, len);
    if (p != NULL && len > 0) {
        memcpy(p, s, len);
    }
}

ErrCode personal_sync_encode(const BookmarkTable *bm, const ReminderTable *rem,
                             uint8_t *out, size_t out_cap, size_t *out_len) {
    if (bm == NULL || rem == NULL || out == NULL || out_len == NULL ||
        bm->count > BOOKMARKS_MAX_COUNT || rem->count > REMINDERS_MAX_COUNT) {
        return ERR_INVALID_ARG;
    }
    size_t cap = (out_cap < PERSONAL_SYNC_MAX_PLAIN_BYTES) ? out_cap : PERSONAL_SYNC_MAX_PLAIN_BYTES;
    SyncWriter w = {.out = out, .cap = cap, .pos = 0, .overflowed = false};
    sync_put_u8(&w, PERSONAL_SYNC_FORMAT_V1);
    sync_put_u8(&w, (uint8_t)bm->count);
    sync_put_u8(&w, (uint8_t)rem->count);
    for (uint32_t i = 0; i < bm->count; i++) {
        const BookmarkItem *it = &bm->items[i];
        if (!bookmark_item_is_valid(it)) {
            return ERR_INVALID_ARG;
        }
        size_t plen = strnlen(it->preview, BOOKMARK_PREVIEW_BYTES);
        sync_put_u64(&w, it->channel_id);
        sync_put_u64(&w, it->message_id);
        sync_put_u64(&w, it->author_id);
        sync_put_u64(&w, (uint64_t)it->saved_at_ms);
        sync_put_u8(&w, (uint8_t)it->status);
        sync_put_u8(&w, (uint8_t)plen);
        sync_put_bytes(&w, it->preview, plen);
    }
    for (uint32_t i = 0; i < rem->count; i++) {
        const ReminderItem *r = &rem->items[i];
        size_t tlen = strnlen(r->text, REMINDER_MAX_TEXT_BYTES);
        if (r->id == 0 || r->fire_at_ms <= 0 || r->created_at_ms < 0 ||
            (uint8_t)r->status > (uint8_t)REMINDER_COMPLETED || tlen == 0 || tlen > REMINDER_MAX_TEXT_BYTES) {
            return ERR_INVALID_ARG;
        }
        sync_put_u64(&w, r->id);
        sync_put_u64(&w, r->channel_id);
        sync_put_u64(&w, r->message_id);
        sync_put_u64(&w, (uint64_t)r->fire_at_ms);
        sync_put_u64(&w, (uint64_t)r->created_at_ms);
        sync_put_u8(&w, (uint8_t)r->status);
        sync_put_u8(&w, (uint8_t)tlen);
        sync_put_bytes(&w, r->text, tlen);
    }
    if (w.overflowed) {
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = w.pos;
    return ERR_OK;
}

static bool sync_take(ByteSlice src, size_t *pos, size_t n, const uint8_t **out) {
    if (n > src.len - *pos) {
        return false;
    }
    *out = src.ptr + *pos;
    *pos += n;
    return true;
}

static bool sync_get_u8(ByteSlice src, size_t *pos, uint8_t *out) {
    const uint8_t *p = NULL;
    if (!sync_take(src, pos, 1u, &p)) {
        return false;
    }
    *out = p[0];
    return true;
}

static bool sync_get_u64(ByteSlice src, size_t *pos, uint64_t *out) {
    const uint8_t *p = NULL;
    if (!sync_take(src, pos, 8u, &p)) {
        return false;
    }
    *out = clack_read_u64_le(p);
    return true;
}

static bool sync_get_i64_nonneg(ByteSlice src, size_t *pos, int64_t *out) {
    uint64_t v = 0;
    if (!sync_get_u64(src, pos, &v) || v > (uint64_t)INT64_MAX) {
        return false;
    }
    *out = (int64_t)v;
    return true;
}

ErrCode personal_sync_decode(ByteSlice plain, BookmarkTable *out_bm, ReminderTable *out_rem) {
    if (out_bm == NULL || out_rem == NULL || plain.ptr == NULL ||
        plain.len < 3u || plain.len > PERSONAL_SYNC_MAX_PLAIN_BYTES) {
        return ERR_MALFORMED_PACKET;
    }
    size_t pos = 0;
    uint8_t ver = 0;
    uint8_t bm_count = 0;
    uint8_t rem_count = 0;
    if (!sync_get_u8(plain, &pos, &ver) || ver != PERSONAL_SYNC_FORMAT_V1 ||
        !sync_get_u8(plain, &pos, &bm_count) || bm_count > BOOKMARKS_MAX_COUNT ||
        !sync_get_u8(plain, &pos, &rem_count) || rem_count > REMINDERS_MAX_COUNT) {
        return ERR_MALFORMED_PACKET;
    }
    BookmarkTable bm = {0};
    ReminderTable rem = {0};
    for (uint8_t i = 0; i < bm_count; i++) {
        BookmarkItem it = {0};
        uint8_t status_raw = 0;
        uint8_t plen = 0;
        const uint8_t *pbytes = NULL;
        if (!sync_get_u64(plain, &pos, &it.channel_id) ||
            !sync_get_u64(plain, &pos, &it.message_id) ||
            !sync_get_u64(plain, &pos, &it.author_id) ||
            !sync_get_i64_nonneg(plain, &pos, &it.saved_at_ms) ||
            !sync_get_u8(plain, &pos, &status_raw) || !bookmark_status_is_valid(status_raw) ||
            !sync_get_u8(plain, &pos, &plen) || plen > BOOKMARK_PREVIEW_BYTES ||
            !sync_take(plain, &pos, plen, &pbytes)) {
            return ERR_MALFORMED_PACKET;
        }
        it.status = (BookmarkStatus)status_raw;
        if (plen > 0) {
            memcpy(it.preview, pbytes, plen);
        }
        it.preview[plen] = '\0';
        if (!bookmarks_upsert(&bm, &it)) {
            return ERR_MALFORMED_PACKET;
        }
    }
    for (uint8_t i = 0; i < rem_count; i++) {
        ReminderItem r = {0};
        uint8_t status_raw = 0;
        uint8_t tlen = 0;
        const uint8_t *tbytes = NULL;
        if (!sync_get_u64(plain, &pos, &r.id) ||
            !sync_get_u64(plain, &pos, &r.channel_id) ||
            !sync_get_u64(plain, &pos, &r.message_id) ||
            !sync_get_i64_nonneg(plain, &pos, &r.fire_at_ms) || r.fire_at_ms <= 0 ||
            !sync_get_i64_nonneg(plain, &pos, &r.created_at_ms) ||
            !sync_get_u8(plain, &pos, &status_raw) || status_raw > (uint8_t)REMINDER_COMPLETED ||
            !sync_get_u8(plain, &pos, &tlen) || tlen == 0 || tlen > REMINDER_MAX_TEXT_BYTES ||
            !sync_take(plain, &pos, tlen, &tbytes)) {
            return ERR_MALFORMED_PACKET;
        }
        r.status = (ReminderStatus)status_raw;
        memcpy(r.text, tbytes, tlen);
        r.text[tlen] = '\0';
        if (!reminders_add(&rem, &r)) {
            return ERR_MALFORMED_PACKET;
        }
    }
    if (pos != plain.len) {
        return ERR_MALFORMED_PACKET;
    }
    *out_bm = bm;
    *out_rem = rem;
    return ERR_OK;
}
