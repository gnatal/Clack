#include "ui/model/sync/canvas_crdt.h"

#include <stdlib.h>
#include <string.h>

#include "core/unicode.h"

#define CANVAS_OP_VERSION 1u
#define CANVAS_REC_INSERT 1u
#define CANVAS_REC_DELETE 2u
#define CANVAS_MAX_RECORDS 64u
#define CANVAS_MARKER_OPEN_BYTES 3u
#define CANVAS_MARKER_MAX_BYTES  32u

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

static int64_t canvas_find(const CanvasDoc *doc, CrdtId id) {
    for (uint32_t i = 0; i < doc->count; i++) {
        if (crdt_id_equal(doc->elems[i].id, id)) {
            return (int64_t)i;
        }
    }
    return -1;
}

static int64_t canvas_find_near(const CanvasDoc *doc, CrdtId id, int64_t origin) {
    if (id.counter > doc->clock) {
        return -1;
    }
    int64_t next = origin + 1;
    if (next < (int64_t)doc->count && crdt_id_equal(doc->elems[next].id, id)) {
        return next;
    }
    return canvas_find(doc, id);
}

static void canvas_note_clock(CanvasDoc *doc, uint64_t counter) {
    if (counter > doc->clock) {
        doc->clock = counter;
    }
}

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
        size_t cp_len = utf8_decode(ins->text.ptr, ins->text.len, pos, &cp);
        if (cp_len == 0) {
            break;
        }
        size_t next = pos + cp_len;
        CanvasElem elem = {0};
        elem.id.counter = ins->first.counter + k;
        elem.id.replica = ins->first.replica;
        elem.len = (uint8_t)(next - pos);
        memcpy(elem.bytes, ins->text.ptr + pos, elem.len);
        int64_t existing = canvas_find_near(doc, elem.id, origin);
        if (existing >= 0) {
            origin = existing;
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
        return;
    }
    doc->elems[i].is_deleted = true;
    doc->visible_count--;
    doc->visible_bytes -= doc->elems[i].len;
}

static bool canvas_read_insert(CrdtReader *r, CanvasInsert *out) {
    out->first = crdt_get_id(r);
    out->origin = crdt_get_id(r);
    out->text = crdt_get_text(r, CANVAS_MAX_INSERT_BYTES, true);
    bool is_sane = out->first.counter != 0 && out->first.replica != 0 && out->text.len > 0 &&
                   out->first.counter <= UINT64_MAX - out->text.len;
    return r->is_ok && is_sane;
}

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

bool canvas_text_equals(const CanvasDoc *doc, StrSlice head, StrSlice tail) {
    if (doc->visible_bytes != head.len + tail.len) {
        return false;
    }
    size_t pos = 0;
    for (uint32_t i = 0; i < doc->count; i++) {
        const CanvasElem *e = &doc->elems[i];
        if (e->is_deleted) {
            continue;
        }
        bool is_in_head = pos < head.len;
        StrSlice part = is_in_head ? head : tail;
        size_t at = is_in_head ? pos : pos - head.len;
        if (e->len > part.len - at || memcmp(part.ptr + at, e->bytes, e->len) != 0) {
            return false;
        }
        pos += e->len;
    }
    return true;
}

size_t canvas_editor_head(StrSlice text, size_t editor_cap, size_t head_bytes) {
    if (text.len <= editor_cap) {
        return text.len;
    }
    size_t cut = utf8_floor_boundary(text.ptr, text.len, head_bytes);
    for (size_t i = cut; i > 0; i--) {
        if (text.ptr[i - 1u] == '\n') {
            return i;
        }
    }
    return cut;
}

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
    uint32_t prefix;
    uint32_t old_mid;
    size_t new_mid_start;
    size_t new_mid_end;
} CanvasDiff;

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

static bool canvas_has_room(const CanvasDoc *doc, StrSlice inserted) {
    size_t room = CANVAS_MAX_ELEMS - doc->count;
    size_t code_points = 0;
    for (size_t i = 0; i < inserted.len; i++) {
        code_points += (((uint8_t)inserted.ptr[i] & 0xC0u) != 0x80u) ? 1u : 0u;
    }
    return code_points <= room;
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
    if (has_insert && !canvas_has_room(doc, str_make(target.ptr + diff.new_mid_start,
                                                     diff.new_mid_end - diff.new_mid_start))) {
        return ERR_LIMIT_REACHED;
    }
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

static bool canvas_starts_with(StrSlice s, const char *prefix) {
    size_t n = strlen(prefix);
    return s.len >= n && memcmp(s.ptr, prefix, n) == 0;
}

static size_t canvas_line_end(StrSlice text, size_t pos) {
    while (pos < text.len && text.ptr[pos] != '\n') {
        pos++;
    }
    return pos;
}

static size_t canvas_after_line(StrSlice text, size_t line_end) {
    return (line_end < text.len) ? line_end + 1u : text.len;
}

static size_t canvas_checklist_marker_len(StrSlice line, bool *out_is_checked) {
    *out_is_checked = false;
    if (!canvas_starts_with(line, "- [")) {
        return 0;
    }
    size_t pos = CANVAS_MARKER_OPEN_BYTES;
    while (pos < line.len && pos < CANVAS_MARKER_MAX_BYTES && (line.ptr[pos] == ' ' || line.ptr[pos] == 'x' ||
                                                               line.ptr[pos] == 'X')) {
        *out_is_checked = *out_is_checked || line.ptr[pos] != ' ';
        pos++;
    }
    bool is_marker = pos > CANVAS_MARKER_OPEN_BYTES && pos < line.len && line.ptr[pos] == ']';
    return is_marker ? pos + 1u : 0u;
}

static bool canvas_parse_checklist_line(StrSlice line, CanvasBlock *blk) {
    bool is_checked = false;
    size_t content = canvas_checklist_marker_len(line, &is_checked);
    if (content == 0) {
        return false;
    }
    if (content < line.len && line.ptr[content] == ' ') {
        content++;
    }
    blk->kind = CANVAS_BLOCK_CHECKLIST;
    blk->is_checked = is_checked;
    blk->content = str_make(line.ptr + content, line.len - content);
    return true;
}

static bool canvas_parse_heading_line(StrSlice line, CanvasBlock *blk) {
    uint8_t level = 0;
    while (level < 3u && (size_t)level < line.len && line.ptr[level] == '#') {
        level++;
    }
    if (level == 0 || (size_t)level >= line.len || line.ptr[level] != ' ') {
        return false;
    }
    blk->kind = CANVAS_BLOCK_HEADING;
    blk->heading_level = level;
    blk->content = str_make(line.ptr + level + 1u, line.len - (size_t)level - 1u);
    return true;
}

static size_t canvas_parse_code(StrSlice text, StrSlice line, size_t body_start, CanvasBlock *blk) {
    size_t body_end = text.len;
    size_t next_pos = text.len;
    size_t scan = body_start;
    while (scan < text.len) {
        size_t line_start = scan;
        size_t line_end = canvas_line_end(text, scan);
        scan = canvas_after_line(text, line_end);
        if (canvas_starts_with(str_make(text.ptr + line_start, line_end - line_start), "```")) {
            body_end = (line_start > body_start) ? line_start - 1u : line_start;
            next_pos = scan;
            break;
        }
    }
    blk->kind = CANVAS_BLOCK_CODE;
    blk->meta = str_make(line.ptr + 3u, line.len - 3u);
    blk->len = next_pos - blk->start;
    blk->content = str_make(text.ptr + body_start, body_end - body_start);
    return next_pos;
}

static bool canvas_next_block(StrSlice text, size_t *pos, CanvasBlock *blk) {
    size_t start = *pos;
    while (start < text.len && text.ptr[start] == '\n') {
        start++;
    }
    if (start >= text.len) {
        *pos = text.len;
        return false;
    }
    size_t line_end = canvas_line_end(text, start);
    StrSlice line = str_make(text.ptr + start, line_end - start);
    *pos = canvas_after_line(text, line_end);
    *blk = (CanvasBlock){.kind = CANVAS_BLOCK_PARAGRAPH, .start = start, .len = line.len, .content = line};
    if (canvas_starts_with(line, "```")) {
        *pos = canvas_parse_code(text, line, *pos, blk);
    } else if (canvas_starts_with(line, "clack://msg/")) {
        blk->kind = CANVAS_BLOCK_EMBED_MSG;
    } else if (canvas_starts_with(line, "clack://file/")) {
        blk->kind = CANVAS_BLOCK_EMBED_FILE;
    } else if (!canvas_parse_checklist_line(line, blk)) {
        (void)canvas_parse_heading_line(line, blk);
    }
    return true;
}

size_t canvas_parse_blocks(StrSlice text, CanvasBlock *out, size_t cap) {
    if (out == NULL) {
        return 0;
    }
    size_t count = 0;
    size_t pos = 0;
    while (count < cap && canvas_next_block(text, &pos, &out[count])) {
        count++;
    }
    return count;
}

void canvas_checklist(StrSlice text, CanvasChecklist *out) {
    memset(out, 0, sizeof(*out));
    CanvasBlock blk = {0};
    size_t pos = 0;
    while (canvas_next_block(text, &pos, &blk)) {
        if (blk.kind != CANVAS_BLOCK_CHECKLIST) {
            continue;
        }
        if (out->count < CANVAS_CHECKLIST_MAX_ITEMS) {
            out->items[out->count++] = blk;
        }
        out->total++;
        out->done += blk.is_checked ? 1u : 0u;
    }
}

ErrCode canvas_toggle_checklist(CanvasDoc *doc, uint64_t replica, size_t block_start, uint8_t *out, size_t cap,
                                size_t *out_len) {
    if (doc == NULL || replica == 0 || out == NULL || out_len == NULL || block_start >= doc->visible_bytes) {
        return ERR_INVALID_ARG;
    }
    size_t buf_cap = doc->visible_bytes + 2u;
    char *buf = malloc(buf_cap);
    if (buf == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    size_t len = 0;
    bool is_checked = false;
    bool has_op = false;
    size_t marker_len = 0;
    ErrCode err = canvas_text(doc, buf, buf_cap, &len);
    if (err != ERR_OK) {
        goto cleanup;
    }
    marker_len = canvas_checklist_marker_len(str_make(buf + block_start, len - block_start), &is_checked);
    if (marker_len == 0 || (block_start > 0 && buf[block_start - 1u] != '\n')) {
        err = ERR_INVALID_ARG;
        goto cleanup;
    }
    size_t mark = block_start + CANVAS_MARKER_OPEN_BYTES;
    size_t close = block_start + marker_len - 1u;
    buf[mark] = is_checked ? ' ' : 'x';
    memmove(&buf[mark + 1u], &buf[close], len - close);
    len -= close - mark - 1u;
    err = canvas_make_edit(doc, replica, str_make(buf, len), out, cap, out_len, &has_op);
    if (err == ERR_OK && !has_op) {
        err = ERR_INVALID_ARG;
    }

cleanup:
    free(buf);
    return err;
}
