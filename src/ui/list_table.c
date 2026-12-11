// Part 16: the List LWW table (see list_table.h).

#include "ui/list_table.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define LIST_OP_VERSION 1u
#define LIST_REC_COLUMN 1u
#define LIST_REC_ROW 2u
#define LIST_REC_CELL 3u
#define LIST_REC_COMMENT 4u
#define LIST_REC_TITLE 5u
#define LIST_MAX_RECORDS 64u

ErrCode list_init(ListTable *table) {
    if (table == NULL) {
        return ERR_INVALID_ARG;
    }
    memset(table, 0, sizeof(*table));
    table->cells = calloc(LIST_MAX_CELLS, sizeof(ListCell));
    table->comments = calloc(LIST_MAX_COMMENTS, sizeof(ListComment));
    if (table->cells == NULL || table->comments == NULL) {
        list_free(table);
        return ERR_OUT_OF_MEMORY;
    }
    return ERR_OK;
}

void list_free(ListTable *table) {
    if (table == NULL) {
        return;
    }
    free(table->cells);
    table->cells = NULL;
    free(table->comments);
    table->comments = NULL;
    table->cell_count = 0;
    table->comment_count = 0;
}

// ===========================================================================
// Values
// ===========================================================================

static bool list_parse_number(StrSlice value, double *out) {
    char buf[LIST_MAX_CELL_BYTES + 1];
    if (value.len == 0 || value.len > LIST_MAX_CELL_BYTES) {
        return false;
    }
    memcpy(buf, value.ptr, value.len);
    buf[value.len] = '\0';
    errno = 0;
    char *end = NULL;
    double v = strtod(buf, &end);
    if (errno != 0 || end != buf + value.len || !isfinite(v)) {
        return false;
    }
    *out = v;
    return true;
}

static bool list_is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool list_is_date(StrSlice v) {
    if (v.len != 10u || v.ptr[4] != '-' || v.ptr[7] != '-') {
        return false;
    }
    for (size_t i = 0; i < v.len; i++) {
        if (i != 4u && i != 7u && !list_is_digit(v.ptr[i])) {
            return false;
        }
    }
    int month = (v.ptr[5] - '0') * 10 + (v.ptr[6] - '0');
    int day = (v.ptr[8] - '0') * 10 + (v.ptr[9] - '0');
    return month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

bool list_value_fits_type(ListColumnType type, StrSlice value) {
    double number = 0.0;
    switch (type) {
    case LIST_COL_TEXT:
        return true;
    case LIST_COL_NUMBER:
        return value.len == 0 || list_parse_number(value, &number);
    case LIST_COL_CHECKBOX:
        return value.len == 0 || (value.len == 1u && value.ptr[0] == '1');
    case LIST_COL_DATE:
        return value.len == 0 || list_is_date(value);
    case LIST_COL_TYPE_COUNT:
        return false;
    }
    return false;
}

static void list_copy(char *out, size_t cap, StrSlice text) {
    size_t n = (text.len < cap) ? text.len : cap - 1u;
    memcpy(out, text.ptr, n);
    out[n] = '\0';
}

// ===========================================================================
// Lookup
// ===========================================================================

static ListColumn *list_column_mut(ListTable *table, CrdtId id) {
    for (uint32_t i = 0; i < table->column_count; i++) {
        if (crdt_id_equal(table->columns[i].id, id)) {
            return &table->columns[i];
        }
    }
    return NULL;
}

const ListColumn *list_find_column(const ListTable *table, CrdtId id) {
    return list_column_mut((ListTable *)table, id);
}

static ListRow *list_row_mut(ListTable *table, CrdtId id) {
    for (uint32_t i = 0; i < table->row_count; i++) {
        if (crdt_id_equal(table->rows[i].id, id)) {
            return &table->rows[i];
        }
    }
    return NULL;
}

static ListCell *list_cell_mut(ListTable *table, CrdtId row_id, CrdtId column_id) {
    for (uint32_t i = 0; i < table->cell_count; i++) {
        ListCell *c = &table->cells[i];
        if (crdt_id_equal(c->row_id, row_id) && crdt_id_equal(c->column_id, column_id)) {
            return c;
        }
    }
    return NULL;
}

const char *list_cell_value(const ListTable *table, CrdtId row_id, CrdtId column_id) {
    const ListCell *c = list_cell_mut((ListTable *)table, row_id, column_id);
    return (c != NULL) ? c->value : "";
}

static void list_note_clock(ListTable *table, CrdtId ts) {
    if (ts.counter > table->clock) {
        table->clock = ts.counter;
    }
}

// ===========================================================================
// Applying records (each validated before any record is applied)
// ===========================================================================

typedef struct {
    uint8_t kind;
    CrdtId id;
    CrdtId row_id;
    CrdtId column_id;
    CrdtId ts;
    uint8_t type;
    bool is_deleted;
    StrSlice text;
} ListRecord;

static bool list_read_record(CrdtReader *r, ListRecord *rec) {
    memset(rec, 0, sizeof(*rec));
    rec->kind = crdt_get_u8(r);
    switch (rec->kind) {
    case LIST_REC_COLUMN:
        rec->id = crdt_get_id(r);
        rec->ts = crdt_get_id(r);
        rec->type = crdt_get_u8(r);
        rec->is_deleted = crdt_get_u8(r) != 0;
        rec->text = crdt_get_text(r, LIST_MAX_NAME_BYTES, false);
        return r->is_ok && rec->type < (uint8_t)LIST_COL_TYPE_COUNT && !crdt_id_is_zero(rec->id) &&
               !crdt_id_is_zero(rec->ts);
    case LIST_REC_ROW:
        rec->id = crdt_get_id(r);
        rec->ts = crdt_get_id(r);
        rec->is_deleted = crdt_get_u8(r) != 0;
        return r->is_ok && !crdt_id_is_zero(rec->id) && !crdt_id_is_zero(rec->ts);
    case LIST_REC_CELL:
        rec->row_id = crdt_get_id(r);
        rec->column_id = crdt_get_id(r);
        rec->ts = crdt_get_id(r);
        rec->text = crdt_get_text(r, LIST_MAX_CELL_BYTES, false);
        return r->is_ok && !crdt_id_is_zero(rec->ts);
    case LIST_REC_COMMENT:
        rec->id = crdt_get_id(r);
        rec->row_id = crdt_get_id(r);
        rec->text = crdt_get_text(r, LIST_MAX_COMMENT_BYTES, true);
        return r->is_ok && !crdt_id_is_zero(rec->id) && rec->text.len > 0;
    case LIST_REC_TITLE:
        rec->ts = crdt_get_id(r);
        rec->text = crdt_get_text(r, LIST_MAX_NAME_BYTES, false);
        return r->is_ok && !crdt_id_is_zero(rec->ts);
    default:
        return false;
    }
}

static void list_apply_column(ListTable *table, const ListRecord *rec) {
    ListColumn *col = list_column_mut(table, rec->id);
    if (col == NULL) {
        if (table->column_count >= LIST_MAX_COLUMNS) {
            return;
        }
        col = &table->columns[table->column_count];
        memset(col, 0, sizeof(*col));
        col->id = rec->id;
        table->column_count++;
    } else if (crdt_id_compare(rec->ts, col->ts) <= 0) {
        return;  // An older (or the same) write loses.
    }
    col->ts = rec->ts;
    col->type = (ListColumnType)rec->type;
    col->is_deleted = rec->is_deleted;
    list_copy(col->name, sizeof(col->name), rec->text);
}

static void list_apply_row(ListTable *table, const ListRecord *rec) {
    ListRow *row = list_row_mut(table, rec->id);
    if (row == NULL) {
        if (table->row_count >= LIST_MAX_ROWS) {
            return;
        }
        row = &table->rows[table->row_count];
        row->id = rec->id;
        table->row_count++;
    } else if (crdt_id_compare(rec->ts, row->ts) <= 0) {
        return;
    }
    row->ts = rec->ts;
    row->is_deleted = rec->is_deleted;
}

// A cell needs its row and column (causal order guarantees both arrived);
// its value must suit the column's type at the time of writing.
static void list_apply_cell(ListTable *table, const ListRecord *rec) {
    ListColumn *col = list_column_mut(table, rec->column_id);
    if (col == NULL || list_row_mut(table, rec->row_id) == NULL || !list_value_fits_type(col->type, rec->text)) {
        return;
    }
    ListCell *cell = list_cell_mut(table, rec->row_id, rec->column_id);
    if (cell == NULL) {
        if (table->cell_count >= LIST_MAX_CELLS) {
            return;
        }
        cell = &table->cells[table->cell_count];
        memset(cell, 0, sizeof(*cell));
        cell->row_id = rec->row_id;
        cell->column_id = rec->column_id;
        table->cell_count++;
    } else if (crdt_id_compare(rec->ts, cell->ts) <= 0) {
        return;
    }
    cell->ts = rec->ts;
    list_copy(cell->value, sizeof(cell->value), rec->text);
}

static void list_apply_comment(ListTable *table, const ListRecord *rec, uint64_t author_id, int64_t sent_at_ms) {
    if (list_row_mut(table, rec->row_id) == NULL || table->comment_count >= LIST_MAX_COMMENTS) {
        return;
    }
    for (uint32_t i = 0; i < table->comment_count; i++) {
        if (crdt_id_equal(table->comments[i].id, rec->id)) {
            return;  // Replayed.
        }
    }
    ListComment *c = &table->comments[table->comment_count];
    memset(c, 0, sizeof(*c));
    c->id = rec->id;
    c->row_id = rec->row_id;
    c->author_id = author_id;
    c->sent_at_ms = sent_at_ms;
    list_copy(c->body, sizeof(c->body), rec->text);
    table->comment_count++;
}

static void list_apply_title(ListTable *table, const ListRecord *rec) {
    if (crdt_id_compare(rec->ts, table->title_ts) > 0) {
        table->title_ts = rec->ts;
        list_copy(table->title, sizeof(table->title), rec->text);
    }
}

static bool list_op_is_well_formed(ByteSlice op) {
    CrdtReader r = crdt_reader(op);
    if (crdt_get_u8(&r) != LIST_OP_VERSION) {
        return false;
    }
    uint16_t records = crdt_get_u16(&r);
    if (records == 0 || records > LIST_MAX_RECORDS) {
        return false;
    }
    for (uint16_t i = 0; i < records; i++) {
        ListRecord rec;
        if (!list_read_record(&r, &rec)) {
            return false;
        }
    }
    return crdt_reader_done(&r);
}

ErrCode list_apply(ListTable *table, ByteSlice op, uint64_t author_id, int64_t sent_at_ms) {
    if (table == NULL || table->cells == NULL) {
        return ERR_INVALID_ARG;
    }
    if (!list_op_is_well_formed(op)) {
        return ERR_MALFORMED_PACKET;
    }
    CrdtReader r = crdt_reader(op);
    (void)crdt_get_u8(&r);
    uint16_t records = crdt_get_u16(&r);
    for (uint16_t i = 0; i < records; i++) {
        ListRecord rec;
        (void)list_read_record(&r, &rec);
        list_note_clock(table, rec.ts);
        list_note_clock(table, rec.id);
        switch (rec.kind) {
        case LIST_REC_COLUMN:  list_apply_column(table, &rec); break;
        case LIST_REC_ROW:     list_apply_row(table, &rec); break;
        case LIST_REC_CELL:    list_apply_cell(table, &rec); break;
        case LIST_REC_COMMENT: list_apply_comment(table, &rec, author_id, sent_at_ms); break;
        case LIST_REC_TITLE:   list_apply_title(table, &rec); break;
        default:               break;
        }
    }
    return ERR_OK;
}

// ===========================================================================
// Builders
// ===========================================================================

static CrdtId list_next_ts(ListTable *table, uint64_t replica) {
    table->clock++;
    CrdtId ts = {.counter = table->clock, .replica = replica};
    return ts;
}

static ErrCode list_finish(CrdtWriter *w, size_t *out_len) {
    if (!w->is_ok) {
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = w->len;
    return ERR_OK;
}

static void list_begin_op(CrdtWriter *w) {
    crdt_put_u8(w, LIST_OP_VERSION);
    crdt_put_u16(w, 1u);
}

ErrCode list_make_column(ListTable *table, uint64_t replica, CrdtId id, StrSlice name, ListColumnType type,
                         bool is_deleted, uint8_t *out, size_t cap, size_t *out_len, CrdtId *out_id) {
    if (table == NULL || replica == 0 || out == NULL || out_len == NULL || type >= LIST_COL_TYPE_COUNT ||
        name.len > LIST_MAX_NAME_BYTES || !utf8_is_valid(name.ptr, name.len) || str_has_control_chars(name, false)) {
        return ERR_INVALID_ARG;
    }
    CrdtId ts = list_next_ts(table, replica);
    CrdtId written = crdt_id_is_zero(id) ? ts : id;
    CrdtWriter w = crdt_writer(out, cap);
    list_begin_op(&w);
    crdt_put_u8(&w, LIST_REC_COLUMN);
    crdt_put_id(&w, written);
    crdt_put_id(&w, ts);
    crdt_put_u8(&w, (uint8_t)type);
    crdt_put_u8(&w, is_deleted ? 1u : 0u);
    crdt_put_text(&w, name);
    if (out_id != NULL) {
        *out_id = written;
    }
    return list_finish(&w, out_len);
}

ErrCode list_make_row(ListTable *table, uint64_t replica, CrdtId id, bool is_deleted, uint8_t *out, size_t cap,
                      size_t *out_len, CrdtId *out_id) {
    if (table == NULL || replica == 0 || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    CrdtId ts = list_next_ts(table, replica);
    CrdtId written = crdt_id_is_zero(id) ? ts : id;
    CrdtWriter w = crdt_writer(out, cap);
    list_begin_op(&w);
    crdt_put_u8(&w, LIST_REC_ROW);
    crdt_put_id(&w, written);
    crdt_put_id(&w, ts);
    crdt_put_u8(&w, is_deleted ? 1u : 0u);
    if (out_id != NULL) {
        *out_id = written;
    }
    return list_finish(&w, out_len);
}

ErrCode list_make_cell(ListTable *table, uint64_t replica, CrdtId row_id, CrdtId column_id, StrSlice value,
                       uint8_t *out, size_t cap, size_t *out_len) {
    const ListColumn *col = (table != NULL) ? list_find_column(table, column_id) : NULL;
    if (col == NULL || replica == 0 || out == NULL || out_len == NULL || value.len > LIST_MAX_CELL_BYTES ||
        !utf8_is_valid(value.ptr, value.len) || str_has_control_chars(value, false) ||
        !list_value_fits_type(col->type, value)) {
        return ERR_INVALID_ARG;
    }
    CrdtWriter w = crdt_writer(out, cap);
    list_begin_op(&w);
    crdt_put_u8(&w, LIST_REC_CELL);
    crdt_put_id(&w, row_id);
    crdt_put_id(&w, column_id);
    crdt_put_id(&w, list_next_ts(table, replica));
    crdt_put_text(&w, value);
    return list_finish(&w, out_len);
}

ErrCode list_make_title(ListTable *table, uint64_t replica, StrSlice title, uint8_t *out, size_t cap,
                        size_t *out_len) {
    if (table == NULL || replica == 0 || out == NULL || out_len == NULL || title.len > LIST_MAX_NAME_BYTES ||
        !utf8_is_valid(title.ptr, title.len) || str_has_control_chars(title, false)) {
        return ERR_INVALID_ARG;
    }
    CrdtWriter w = crdt_writer(out, cap);
    list_begin_op(&w);
    crdt_put_u8(&w, LIST_REC_TITLE);
    crdt_put_id(&w, list_next_ts(table, replica));
    crdt_put_text(&w, title);
    return list_finish(&w, out_len);
}

ErrCode list_make_comment(ListTable *table, uint64_t replica, CrdtId row_id, StrSlice body, uint8_t *out,
                          size_t cap, size_t *out_len) {
    if (table == NULL || replica == 0 || out == NULL || out_len == NULL || body.len == 0 ||
        body.len > LIST_MAX_COMMENT_BYTES || !utf8_is_valid(body.ptr, body.len) ||
        str_has_control_chars(body, true)) {
        return ERR_INVALID_ARG;
    }
    CrdtWriter w = crdt_writer(out, cap);
    list_begin_op(&w);
    crdt_put_u8(&w, LIST_REC_COMMENT);
    crdt_put_id(&w, list_next_ts(table, replica));
    crdt_put_id(&w, row_id);
    crdt_put_text(&w, body);
    return list_finish(&w, out_len);
}

// ===========================================================================
// Sorted, filtered view
// ===========================================================================

static char list_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static bool list_contains_ci(StrSlice hay, StrSlice needle) {
    if (needle.len == 0) {
        return true;
    }
    for (size_t i = 0; needle.len <= hay.len && i <= hay.len - needle.len; i++) {
        size_t j = 0;
        while (j < needle.len && list_lower(hay.ptr[i + j]) == list_lower(needle.ptr[j])) {
            j++;
        }
        if (j == needle.len) {
            return true;
        }
    }
    return false;
}

static int list_compare_ci(const char *a, const char *b) {
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0' && list_lower(a[i]) == list_lower(b[i])) {
        i++;
    }
    return (int)(unsigned char)list_lower(a[i]) - (int)(unsigned char)list_lower(b[i]);
}

typedef struct {
    uint32_t row;
    const char *value;
} ListSortKey;

// Empty values always sort last, whichever direction.
static int list_compare_values(ListColumnType type, const char *a, const char *b) {
    bool a_empty = a[0] == '\0';
    bool b_empty = b[0] == '\0';
    if (a_empty || b_empty) {
        return (int)a_empty - (int)b_empty;
    }
    double x = 0.0;
    double y = 0.0;
    if (type == LIST_COL_NUMBER && list_parse_number(str_from_cstr(a), &x) && list_parse_number(str_from_cstr(b), &y)) {
        if (x < y) {
            return -1;
        }
        return (x > y) ? 1 : 0;
    }
    return list_compare_ci(a, b);
}

// Insertion sort: at most LIST_MAX_ROWS rows, stable (ties keep creation order).
static void list_sort_keys(ListSortKey *keys, size_t n, ListColumnType type, bool is_descending) {
    for (size_t i = 1; i < n; i++) {
        ListSortKey k = keys[i];
        size_t j = i;
        while (j > 0) {
            int cmp = list_compare_values(type, keys[j - 1u].value, k.value);
            bool both_set = keys[j - 1u].value[0] != '\0' && k.value[0] != '\0';
            if (is_descending && both_set) {
                cmp = -cmp;
            }
            if (cmp <= 0) {
                break;
            }
            keys[j] = keys[j - 1u];
            j--;
        }
        keys[j] = k;
    }
}

size_t list_view(const ListTable *table, const ListViewSpec *spec, uint32_t *out_rows, size_t cap) {
    static ListSortKey keys[LIST_MAX_ROWS];  // UI thread only.
    if (table == NULL || spec == NULL || out_rows == NULL) {
        return 0;
    }
    const ListColumn *filter = list_find_column(table, spec->filter_column);
    const ListColumn *sort = list_find_column(table, spec->sort_column);
    size_t n = 0;
    for (uint32_t i = 0; i < table->row_count; i++) {
        const ListRow *row = &table->rows[i];
        if (row->is_deleted) {
            continue;
        }
        if (filter != NULL && !list_contains_ci(str_from_cstr(list_cell_value(table, row->id, filter->id)),
                                                spec->filter_text)) {
            continue;
        }
        keys[n].row = i;
        keys[n].value = (sort != NULL) ? list_cell_value(table, row->id, sort->id) : "";
        n++;
    }
    if (sort != NULL) {
        list_sort_keys(keys, n, sort->type, spec->is_descending);
    }
    size_t count = (n < cap) ? n : cap;
    for (size_t i = 0; i < count; i++) {
        out_rows[i] = keys[i].row;
    }
    return count;
}
