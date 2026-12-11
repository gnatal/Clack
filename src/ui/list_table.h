#ifndef CLACK_UI_LIST_TABLE_H
#define CLACK_UI_LIST_TABLE_H

// Part 16: a List is a small shared table (typed columns, rows, cells and
// per-row comments) kept as a last-writer-wins CRDT: every column, row and
// cell carries the Lamport timestamp of its last write and a newer write
// wins, whatever order ops arrive in. Deletions are tombstones (a newer
// write can bring a row back, as in every LWW map). Comments only grow.
//
// Op plaintext (inside a sealed DOC_OP), big-endian:
//   u8 version (1), u16 record count, then records:
//     COLUMN  (1): CrdtId id, CrdtId ts, u8 type, u8 is_deleted, text name
//     ROW     (2): CrdtId id, CrdtId ts, u8 is_deleted
//     CELL    (3): CrdtId row, CrdtId column, CrdtId ts, text value
//     COMMENT (4): CrdtId id, CrdtId row, text body
//     TITLE   (5): CrdtId ts, text title (the list's name)
// A comment's author and time come from the DOC_OP that carried it (the
// hub stamps them; the author's signature covers the op).
//
// Pure and SDL-free.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/crdt.h"

#define LIST_MAX_COLUMNS        16u
#define LIST_MAX_ROWS           500u
#define LIST_MAX_CELLS          (LIST_MAX_COLUMNS * LIST_MAX_ROWS)
#define LIST_MAX_COMMENTS       1000u
#define LIST_MAX_NAME_BYTES     64u
#define LIST_MAX_CELL_BYTES     256u
#define LIST_MAX_COMMENT_BYTES  1000u
#define LIST_MAX_OP_BYTES       4096u

typedef enum {
    LIST_COL_TEXT     = 0,
    LIST_COL_NUMBER   = 1,  // Empty, or a decimal number.
    LIST_COL_CHECKBOX = 2,  // "" (unchecked) or "1".
    LIST_COL_DATE     = 3,  // Empty, or YYYY-MM-DD.
    LIST_COL_TYPE_COUNT,
} ListColumnType;

typedef struct {
    CrdtId id;
    CrdtId ts;
    ListColumnType type;
    bool is_deleted;
    char name[LIST_MAX_NAME_BYTES + 1];
} ListColumn;

typedef struct {
    CrdtId id;
    CrdtId ts;
    bool is_deleted;
} ListRow;

typedef struct {
    CrdtId row_id;
    CrdtId column_id;
    CrdtId ts;
    char value[LIST_MAX_CELL_BYTES + 1];
} ListCell;

typedef struct {
    CrdtId id;
    CrdtId row_id;
    uint64_t author_id;
    int64_t sent_at_ms;
    char body[LIST_MAX_COMMENT_BYTES + 1];
} ListComment;

typedef struct {
    ListColumn columns[LIST_MAX_COLUMNS];  // First-write order (the log's: the same everywhere).
    uint32_t column_count;
    ListRow rows[LIST_MAX_ROWS];            // First-write order.
    uint32_t row_count;
    ListCell *cells;                        // Heap: LIST_MAX_CELLS.
    uint32_t cell_count;
    ListComment *comments;                  // Heap: LIST_MAX_COMMENTS, arrival order.
    uint32_t comment_count;
    uint64_t clock;
    char title[LIST_MAX_NAME_BYTES + 1];
    CrdtId title_ts;
} ListTable;

ErrCode list_init(ListTable *table);
void list_free(ListTable *table);

// Applies one op. author_id / sent_at_ms: from its DOC_OP. Malformed ops
// (bad codec, invalid UTF-8, a cell value its column type rejects) change
// nothing: ERR_MALFORMED_PACKET. Writes past a cap are dropped.
ErrCode list_apply(ListTable *table, ByteSlice op, uint64_t author_id, int64_t sent_at_ms);

// Builders for local edits: each encodes one op into out (the caller then
// applies it through list_apply like anyone else's). A zero id mints a new
// one; *out_id (may be NULL) receives the id written.
ErrCode list_make_column(ListTable *table, uint64_t replica, CrdtId id, StrSlice name, ListColumnType type,
                         bool is_deleted, uint8_t *out, size_t cap, size_t *out_len, CrdtId *out_id);
ErrCode list_make_row(ListTable *table, uint64_t replica, CrdtId id, bool is_deleted, uint8_t *out, size_t cap,
                      size_t *out_len, CrdtId *out_id);
ErrCode list_make_cell(ListTable *table, uint64_t replica, CrdtId row_id, CrdtId column_id, StrSlice value,
                       uint8_t *out, size_t cap, size_t *out_len);
ErrCode list_make_title(ListTable *table, uint64_t replica, StrSlice title, uint8_t *out, size_t cap,
                        size_t *out_len);
ErrCode list_make_comment(ListTable *table, uint64_t replica, CrdtId row_id, StrSlice body, uint8_t *out,
                          size_t cap, size_t *out_len);

// The value of a cell ("" when never written).
const char *list_cell_value(const ListTable *table, CrdtId row_id, CrdtId column_id);
const ListColumn *list_find_column(const ListTable *table, CrdtId id);
bool list_value_fits_type(ListColumnType type, StrSlice value);

typedef struct {
    CrdtId sort_column;     // Zero: creation order.
    bool is_descending;
    CrdtId filter_column;   // Zero: no filter.
    StrSlice filter_text;   // Case-insensitive (ASCII) substring; for a checkbox "1" or "".
} ListViewSpec;

// Indexes into table->rows of the live rows the spec keeps, sorted by the
// column's type (numbers numerically, dates by day, text case-insensitively;
// empty values last). Returns the count written (at most cap).
size_t list_view(const ListTable *table, const ListViewSpec *spec, uint32_t *out_rows, size_t cap);

#endif
