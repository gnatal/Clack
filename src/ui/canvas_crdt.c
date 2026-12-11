// Part 16: the Canvas RGA (see canvas_crdt.h).

#include "ui/canvas_crdt.h"

#include <stdlib.h>
#include <string.h>

#include "core/unicode.h"

#define CANVAS_OP_VERSION 1u
#define CANVAS_REC_INSERT 1u
#define CANVAS_REC_DELETE 2u
#define CANVAS_MAX_RECORDS 64u

ErrCode canvas_init(CanvasDoc *doc) {
    if (doc == NULL) {
        return ERR_INVALID_ARG;
    }
    memset(doc, 0, sizeof(*doc));
    doc->elems = calloc(CANVAS_MAX_ELEMS, sizeof(CanvasElem));
    return (doc->elems != NULL) ? ERR_OK : ERR_OUT_OF_MEMORY;
}

void canvas_free(CanvasDoc *doc) {
    if (doc == NULL) {
        return;
    }
    free(doc->elems);
    doc->elems = NULL;
    doc->count = 0;
    doc->visible_count = 0;
    doc->visible_bytes = 0;
}

// Index of the element with this id, or -1. Linear: ops are small and the
// common case (a typed run) finds its origin without a lookup.
static int64_t canvas_find(const CanvasDoc *doc, CrdtId id) {
    for (uint32_t i = 0; i < doc->count; i++) {
        if (crdt_id_equal(doc->elems[i].id, id)) {
            return (int64_t)i;
        }
    }
    return -1;
}

static void canvas_note_clock(CanvasDoc *doc, uint64_t counter) {
    if (counter > doc->clock) {
        doc->clock = counter;
    }
}

// RGA integration: right after the origin, skipping every element with a
// greater id (those were inserted concurrently, or later, at the same spot
// and win the left position). Returns the new element's index.
static uint32_t canvas_insert_after(CanvasDoc *doc, int64_t origin_index, const CanvasElem *elem) {
    uint32_t pos = (uint32_t)(origin_index + 1);
    while (pos < doc->count && crdt_id_compare(doc->elems[pos].id, elem->id) > 0) {
        pos++;
    }
    memmove(&doc->elems[pos + 1u], &doc->elems[pos], (size_t)(doc->count - pos) * sizeof(CanvasElem));
    doc->elems[pos] = *elem;
    doc->count++;
    doc->visible_count++;
    doc->visible_bytes += elem->len;
    canvas_note_clock(doc, elem->id.counter);
    return pos;
}

// ===========================================================================
// Applying ops
// ===========================================================================

typedef struct {
    CrdtId first;
    CrdtId origin;
    StrSlice text;
} CanvasInsert;

static ErrCode canvas_apply_insert(CanvasDoc *doc, const CanvasInsert *ins) {
    int64_t origin = -1;
    if (!crdt_id_is_zero(ins->origin)) {
        origin = canvas_find(doc, ins->origin);
        if (origin < 0) {
            return ERR_NOT_FOUND;
        }
    }
    size_t pos = 0;
    uint64_t k = 0;
    while (pos < ins->text.len) {
        uint32_t cp = 0;
        size_t cp_len = utf8_decode(ins->text.ptr, ins->text.len, pos, &cp);  // 1..4 (validated text).
        if (cp_len == 0) {
            break;
        }
        size_t next = pos + cp_len;
        CanvasElem elem = {0};
        elem.id.counter = ins->first.counter + k;
        elem.id.replica = ins->first.replica;
        elem.len = (uint8_t)(next - pos);
        memcpy(elem.bytes, ins->text.ptr + pos, elem.len);
        int64_t existing = canvas_find(doc, elem.id);
        if (existing >= 0) {
            origin = existing;  // Already applied (a replay): keep walking the run.
        } else if (doc->count >= CANVAS_MAX_ELEMS) {
            return ERR_LIMIT_REACHED;
        } else {
            origin = (int64_t)canvas_insert_after(doc, origin, &elem);
        }
        pos = next;
        k++;
    }
    return ERR_OK;
}

static void canvas_apply_delete(CanvasDoc *doc, CrdtId id) {
    int64_t i = canvas_find(doc, id);
    if (i < 0 || doc->elems[i].is_deleted) {
        return;  // Unknown (its insert never reached us) or already gone.
    }
    doc->elems[i].is_deleted = true;
    doc->visible_count--;
    doc->visible_bytes -= doc->elems[i].len;
}

static bool canvas_read_insert(CrdtReader *r, CanvasInsert *out) {
    out->first = crdt_get_id(r);
    out->origin = crdt_get_id(r);
    out->text = crdt_get_text(r, CANVAS_MAX_INSERT_BYTES, true);
    // Ids are never zero, and a run must not wrap its counter.
    bool is_sane = out->first.counter != 0 && out->first.replica != 0 && out->text.len > 0 &&
                   out->first.counter <= UINT64_MAX - out->text.len;
    return r->is_ok && is_sane;
}

// Parses the whole op first so a malformed one changes nothing.
static bool canvas_op_is_well_formed(ByteSlice op) {
    CrdtReader r = crdt_reader(op);
    if (crdt_get_u8(&r) != CANVAS_OP_VERSION) {
        return false;
    }
    uint16_t records = crdt_get_u16(&r);
    for (uint16_t i = 0; i < records && r.is_ok && records <= CANVAS_MAX_RECORDS; i++) {
        uint8_t kind = crdt_get_u8(&r);
        if (kind == CANVAS_REC_INSERT) {
            CanvasInsert ins = {0};
            r.is_ok = canvas_read_insert(&r, &ins);
        } else if (kind == CANVAS_REC_DELETE) {
            uint16_t count = crdt_get_u16(&r);
            for (uint16_t j = 0; j < count && r.is_ok; j++) {
                (void)crdt_get_id(&r);
            }
        } else {
            return false;
        }
    }
    return records <= CANVAS_MAX_RECORDS && crdt_reader_done(&r);
}

ErrCode canvas_apply(CanvasDoc *doc, ByteSlice op) {
    if (doc == NULL || doc->elems == NULL) {
        return ERR_INVALID_ARG;
    }
    if (!canvas_op_is_well_formed(op)) {
        return ERR_MALFORMED_PACKET;
    }
    CrdtReader r = crdt_reader(op);
    (void)crdt_get_u8(&r);
    uint16_t records = crdt_get_u16(&r);
    for (uint16_t i = 0; i < records; i++) {
        if (crdt_get_u8(&r) == CANVAS_REC_INSERT) {
            CanvasInsert ins = {0};
            (void)canvas_read_insert(&r, &ins);
            ErrCode err = canvas_apply_insert(doc, &ins);
            if (err != ERR_OK) {
                return err;
            }
            continue;
        }
        uint16_t count = crdt_get_u16(&r);
        for (uint16_t j = 0; j < count; j++) {
            CrdtId id = crdt_get_id(&r);
            canvas_note_clock(doc, id.counter);
            canvas_apply_delete(doc, id);
        }
    }
    return ERR_OK;
}

ErrCode canvas_text(const CanvasDoc *doc, char *out, size_t cap, size_t *out_len) {
    if (doc == NULL || out == NULL || cap == 0) {
        return ERR_INVALID_ARG;
    }
    if (doc->visible_bytes >= cap) {
        return ERR_BUFFER_TOO_SMALL;
    }
    size_t len = 0;
    for (uint32_t i = 0; i < doc->count; i++) {
        const CanvasElem *e = &doc->elems[i];
        if (!e->is_deleted) {
            memcpy(out + len, e->bytes, e->len);
            len += e->len;
        }
    }
    out[len] = '\0';
    if (out_len != NULL) {
        *out_len = len;
    }
    return ERR_OK;
}

// ===========================================================================
// Local edits
// ===========================================================================

// Index of the k-th visible element, or doc->count when k is past the end.
static uint32_t canvas_visible_index(const CanvasDoc *doc, uint32_t k) {
    uint32_t seen = 0;
    for (uint32_t i = 0; i < doc->count; i++) {
        if (!doc->elems[i].is_deleted) {
            if (seen == k) {
                return i;
            }
            seen++;
        }
    }
    return doc->count;
}

typedef struct {
    uint32_t prefix;      // Code points kept at the start.
    uint32_t old_mid;     // Visible code points to delete after the prefix.
    size_t new_mid_start; // Byte range of target to insert.
    size_t new_mid_end;
} CanvasDiff;

// Common prefix and suffix in code points between the visible text and target.
static void canvas_diff(const CanvasDoc *doc, StrSlice target, CanvasDiff *out) {
    uint32_t prefix = 0;
    size_t tpos = 0;
    uint32_t i = 0;
    for (; i < doc->count && tpos < target.len; i++) {
        const CanvasElem *e = &doc->elems[i];
        if (e->is_deleted) {
            continue;
        }
        if (e->len > target.len - tpos || memcmp(e->bytes, target.ptr + tpos, e->len) != 0) {
            break;
        }
        tpos += e->len;
        prefix++;
    }
    uint32_t suffix = 0;
    size_t tend = target.len;
    for (uint32_t j = doc->count; j > 0 && prefix + suffix < doc->visible_count; j--) {
        const CanvasElem *e = &doc->elems[j - 1u];
        if (e->is_deleted) {
            continue;
        }
        if (tend < tpos + e->len || memcmp(e->bytes, target.ptr + tend - e->len, e->len) != 0) {
            break;
        }
        tend -= e->len;
        suffix++;
    }
    out->prefix = prefix;
    out->old_mid = doc->visible_count - prefix - suffix;
    out->new_mid_start = tpos;
    out->new_mid_end = tend;
}

static void canvas_encode_deletes(CanvasDoc *doc, const CanvasDiff *diff, CrdtWriter *w) {
    uint32_t count = (diff->old_mid < CANVAS_MAX_DELETE_IDS) ? diff->old_mid : CANVAS_MAX_DELETE_IDS;
    crdt_put_u8(w, CANVAS_REC_DELETE);
    crdt_put_u16(w, (uint16_t)count);
    uint32_t start = canvas_visible_index(doc, diff->prefix);
    uint32_t written = 0;
    for (uint32_t i = start; i < doc->count && written < count; i++) {
        if (!doc->elems[i].is_deleted) {
            crdt_put_id(w, doc->elems[i].id);
            written++;
        }
    }
}

// Inserts at most CANVAS_MAX_INSERT_BYTES (on a code point boundary).
static void canvas_encode_insert(const CanvasDoc *doc, uint64_t replica, const CanvasDiff *diff, StrSlice target,
                                 CrdtWriter *w) {
    StrSlice mid = str_make(target.ptr + diff->new_mid_start, diff->new_mid_end - diff->new_mid_start);
    size_t take = utf8_floor_boundary(mid.ptr, mid.len, CANVAS_MAX_INSERT_BYTES);
    CrdtId origin = {0};
    if (diff->prefix > 0) {
        origin = doc->elems[canvas_visible_index(doc, diff->prefix - 1u)].id;
    }
    CrdtId first = {.counter = doc->clock + 1u, .replica = replica};
    crdt_put_u8(w, CANVAS_REC_INSERT);
    crdt_put_id(w, first);
    crdt_put_id(w, origin);
    crdt_put_text(w, str_make(mid.ptr, take));
}

ErrCode canvas_make_edit(CanvasDoc *doc, uint64_t replica, StrSlice target, uint8_t *out, size_t cap,
                         size_t *out_len, bool *out_has_op) {
    if (doc == NULL || doc->elems == NULL || replica == 0 || out == NULL || out_len == NULL || out_has_op == NULL ||
        !utf8_is_valid(target.ptr, target.len)) {
        return ERR_INVALID_ARG;
    }
    *out_has_op = false;
    *out_len = 0;
    CanvasDiff diff = {0};
    canvas_diff(doc, target, &diff);
    bool has_insert = diff.new_mid_end > diff.new_mid_start;
    if (diff.old_mid == 0 && !has_insert) {
        return ERR_OK;
    }
    // Deletes go first; inserts only once every delete of the edit fits
    // in this op (so the insert's origin is final).
    bool does_insert = has_insert && diff.old_mid <= CANVAS_MAX_DELETE_IDS;
    CrdtWriter w = crdt_writer(out, cap);
    crdt_put_u8(&w, CANVAS_OP_VERSION);
    crdt_put_u16(&w, (uint16_t)((diff.old_mid > 0 ? 1u : 0u) + (does_insert ? 1u : 0u)));
    if (diff.old_mid > 0) {
        canvas_encode_deletes(doc, &diff, &w);
    }
    if (does_insert) {
        canvas_encode_insert(doc, replica, &diff, target, &w);
    }
    if (!w.is_ok) {
        return ERR_BUFFER_TOO_SMALL;
    }
    ErrCode err = canvas_apply(doc, bytes_make(out, w.len));
    if (err == ERR_OK) {
        *out_len = w.len;
        *out_has_op = true;
    }
    return err;
}
