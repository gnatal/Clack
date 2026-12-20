#ifndef CLACK_UI_LIST_TABLE_H
#define CLACK_UI_LIST_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/model/sync/crdt.h"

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
    LIST_COL_NUMBER   = 1,
    LIST_COL_CHECKBOX = 2,
    LIST_COL_DATE     = 3,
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
    ListColumn columns[LIST_MAX_COLUMNS];
    uint32_t column_count;
    ListRow rows[LIST_MAX_ROWS];
    uint32_t row_count;
    ListCell *cells;
    uint32_t cell_count;
    ListComment *comments;
    uint32_t comment_count;
    uint64_t clock;
    char title[LIST_MAX_NAME_BYTES + 1];
    CrdtId title_ts;
} ListTable;

ErrCode list_init(ListTable *table);
void list_free(ListTable *table);

ErrCode list_apply(ListTable *table, ByteSlice op, uint64_t author_id, int64_t sent_at_ms);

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

const char *list_cell_value(const ListTable *table, CrdtId row_id, CrdtId column_id);
const ListColumn *list_find_column(const ListTable *table, CrdtId id);
bool list_value_fits_type(ListColumnType type, StrSlice value);

typedef struct {
    CrdtId sort_column;
    bool is_descending;
    CrdtId filter_column;
    StrSlice filter_text;
} ListViewSpec;

size_t list_view(const ListTable *table, const ListViewSpec *spec, uint32_t *out_rows, size_t cap);

#endif
