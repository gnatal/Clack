// Part 16: the channel Bookmarks Bar LWW map (see bookmarks_bar.h).

#include "ui/bookmarks_bar.h"

#include <string.h>

#define BAR_OP_VERSION 1u
#define BAR_REC_ITEM    1u
#define BAR_REC_ITEM_V2 2u
#define BAR_MAX_RECORDS 8u

void bar_init(BookmarksBar *bar) {
    if (bar != NULL) {
        memset(bar, 0, sizeof(*bar));
    }
}

static bool bar_has_prefix(StrSlice s, const char *prefix) {
    size_t n = strlen(prefix);
    return s.len > n && memcmp(s.ptr, prefix, n) == 0;
}

bool bar_url_is_valid(StrSlice url) {
    if (url.len == 0 || url.len > BAR_MAX_URL_BYTES || !utf8_is_valid(url.ptr, url.len) ||
        str_has_control_chars(url, false)) {
        return false;
    }
    for (size_t i = 0; i < url.len; i++) {
        if (url.ptr[i] == ' ') {
            return false;
        }
    }
    return bar_has_prefix(url, "https://") || bar_has_prefix(url, "http://") || bar_has_prefix(url, "clack://");
}

bool bar_target_is_valid(BarItemKind kind, StrSlice url, uint64_t target_id) {
    switch (kind) {
    case BAR_KIND_LINK:
        return bar_url_is_valid(url);
    case BAR_KIND_FOLDER:
        return url.len == 0;
    case BAR_KIND_FILE:
        if (url.len == 0 || url.len > BAR_MAX_URL_BYTES || !utf8_is_valid(url.ptr, url.len) ||
            str_has_control_chars(url, false)) {
            return false;
        }
        return bar_has_prefix(url, "clack://file/") || url.len == 64u;
    case BAR_KIND_CANVAS:
        return target_id != 0 || bar_has_prefix(url, "clack://canvas/");
    }
    return false;
}

typedef struct {
    CrdtId id;
    CrdtId ts;
    bool is_deleted;
    BarItemKind kind;
    CrdtId folder_id;
    uint64_t target_id;
    StrSlice title;
    StrSlice url;
} BarRecord;

static bool bar_read_record(CrdtReader *r, BarRecord *rec) {
    uint8_t tag = crdt_get_u8(r);
    if (tag != BAR_REC_ITEM && tag != BAR_REC_ITEM_V2) {
        return false;
    }
    rec->id = crdt_get_id(r);
    rec->ts = crdt_get_id(r);
    rec->is_deleted = crdt_get_u8(r) != 0;
    if (tag == BAR_REC_ITEM_V2) {
        uint8_t kind = crdt_get_u8(r);
        if (kind > (uint8_t)BAR_KIND_CANVAS) {
            return false;
        }
        rec->kind = (BarItemKind)kind;
        rec->folder_id = crdt_get_id(r);
        rec->target_id = crdt_get_u64(r);
        if (rec->kind == BAR_KIND_FOLDER && !crdt_id_is_zero(rec->folder_id)) {
            return false;  // Folders are one level deep (no cycles).
        }
    } else {
        rec->kind = BAR_KIND_LINK;
        rec->folder_id = (CrdtId){0};
        rec->target_id = 0;
    }
    rec->title = crdt_get_text(r, BAR_MAX_TITLE_BYTES, false);
    rec->url = crdt_get_text(r, BAR_MAX_URL_BYTES, false);
    // A deleted item keeps no link; a live one needs a valid target.
    bool is_target_ok = rec->is_deleted || bar_target_is_valid(rec->kind, rec->url, rec->target_id);
    return r->is_ok && is_target_ok && !crdt_id_is_zero(rec->id) && !crdt_id_is_zero(rec->ts);
}

static void bar_copy(char *out, size_t cap, StrSlice text) {
    size_t n = (text.len < cap) ? text.len : cap - 1u;
    memcpy(out, text.ptr, n);
    out[n] = '\0';
}

static void bar_apply_record(BookmarksBar *bar, const BarRecord *rec) {
    BarItem *item = NULL;
    for (uint32_t i = 0; i < bar->count; i++) {
        if (crdt_id_equal(bar->items[i].id, rec->id)) {
            item = &bar->items[i];
        }
    }
    if (item == NULL) {
        if (bar->count >= BAR_MAX_ITEMS) {
            return;
        }
        item = &bar->items[bar->count];
        memset(item, 0, sizeof(*item));
        item->id = rec->id;
        bar->count++;
    } else if (crdt_id_compare(rec->ts, item->ts) <= 0) {
        return;
    }
    item->ts = rec->ts;
    item->is_deleted = rec->is_deleted;
    item->kind = rec->kind;
    item->folder_id = rec->folder_id;
    item->target_id = rec->target_id;
    bar_copy(item->title, sizeof(item->title), rec->title);
    bar_copy(item->url, sizeof(item->url), rec->url);
    if (rec->ts.counter > bar->clock) {
        bar->clock = rec->ts.counter;
    }
}

ErrCode bar_apply(BookmarksBar *bar, ByteSlice op) {
    if (bar == NULL) {
        return ERR_INVALID_ARG;
    }
    CrdtReader check = crdt_reader(op);
    bool is_ok = crdt_get_u8(&check) == BAR_OP_VERSION;
    uint16_t records = crdt_get_u16(&check);
    is_ok = is_ok && records > 0 && records <= BAR_MAX_RECORDS;
    for (uint16_t i = 0; i < records && is_ok; i++) {
        BarRecord rec = {0};
        is_ok = bar_read_record(&check, &rec);
    }
    if (!is_ok || !crdt_reader_done(&check)) {
        return ERR_MALFORMED_PACKET;
    }
    CrdtReader r = crdt_reader(op);
    (void)crdt_get_u8(&r);
    (void)crdt_get_u16(&r);
    for (uint16_t i = 0; i < records; i++) {
        BarRecord rec = {0};
        (void)bar_read_record(&r, &rec);
        bar_apply_record(bar, &rec);
    }
    return ERR_OK;
}

ErrCode bar_make_item(BookmarksBar *bar, uint64_t replica, CrdtId id, StrSlice title, StrSlice url, bool is_deleted,
                      uint8_t *out, size_t cap, size_t *out_len) {
    bool is_title_ok = title.len <= BAR_MAX_TITLE_BYTES && utf8_is_valid(title.ptr, title.len) &&
                       !str_has_control_chars(title, false);
    if (bar == NULL || replica == 0 || out == NULL || out_len == NULL || !is_title_ok ||
        (!is_deleted && !bar_url_is_valid(url))) {
        return ERR_INVALID_ARG;
    }
    bar->clock++;
    CrdtId ts = {.counter = bar->clock, .replica = replica};
    CrdtWriter w = crdt_writer(out, cap);
    crdt_put_u8(&w, BAR_OP_VERSION);
    crdt_put_u16(&w, 1u);
    crdt_put_u8(&w, BAR_REC_ITEM);
    crdt_put_id(&w, crdt_id_is_zero(id) ? ts : id);
    crdt_put_id(&w, ts);
    crdt_put_u8(&w, is_deleted ? 1u : 0u);
    crdt_put_text(&w, title);
    crdt_put_text(&w, is_deleted ? str_make("", 0) : url);
    if (!w.is_ok) {
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = w.len;
    return ERR_OK;
}

ErrCode bar_make_item_ex(BookmarksBar *bar, uint64_t replica, CrdtId id, BarItemKind kind, CrdtId folder_id,
                         uint64_t target_id, StrSlice title, StrSlice url, bool is_deleted, uint8_t *out, size_t cap,
                         size_t *out_len) {
    bool is_title_ok = title.len <= BAR_MAX_TITLE_BYTES && utf8_is_valid(title.ptr, title.len) &&
                       !str_has_control_chars(title, false);
    if (bar == NULL || replica == 0 || out == NULL || out_len == NULL || !is_title_ok ||
        (uint8_t)kind > (uint8_t)BAR_KIND_CANVAS || (kind == BAR_KIND_FOLDER && !crdt_id_is_zero(folder_id)) ||
        (!is_deleted && !bar_target_is_valid(kind, url, target_id))) {
        return ERR_INVALID_ARG;
    }
    bar->clock++;
    CrdtId ts = {.counter = bar->clock, .replica = replica};
    CrdtWriter w = crdt_writer(out, cap);
    crdt_put_u8(&w, BAR_OP_VERSION);
    crdt_put_u16(&w, 1u);
    crdt_put_u8(&w, BAR_REC_ITEM_V2);
    crdt_put_id(&w, crdt_id_is_zero(id) ? ts : id);
    crdt_put_id(&w, ts);
    crdt_put_u8(&w, is_deleted ? 1u : 0u);
    crdt_put_u8(&w, (uint8_t)kind);
    crdt_put_id(&w, folder_id);
    crdt_put_u64(&w, target_id);
    crdt_put_text(&w, title);
    crdt_put_text(&w, is_deleted ? str_make("", 0) : url);
    if (!w.is_ok) {
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = w.len;
    return ERR_OK;
}

size_t bar_visible(const BookmarksBar *bar, uint32_t *out_indexes, size_t cap) {
    size_t n = 0;
    for (uint32_t i = 0; bar != NULL && i < bar->count && n < cap; i++) {
        if (!bar->items[i].is_deleted) {
            out_indexes[n] = i;
            n++;
        }
    }
    return n;
}

size_t bar_visible_in_folder(const BookmarksBar *bar, CrdtId folder_id, uint32_t *out_indexes, size_t cap) {
    size_t n = 0;
    for (uint32_t i = 0; bar != NULL && i < bar->count && n < cap; i++) {
        if (!bar->items[i].is_deleted && crdt_id_equal(bar->items[i].folder_id, folder_id)) {
            out_indexes[n] = i;
            n++;
        }
    }
    return n;
}
