// Part 16: the list table (LWW CRDT with typed columns), its view, and the
// channel bookmarks bar.

#include <stdlib.h>
#include <string.h>

#include "test_util.h"
#include "ui/bookmarks_bar.h"
#include "ui/list_table.h"

typedef struct {
    uint8_t bytes[LIST_MAX_OP_BYTES];
    size_t len;
} Op;

static ListTable g_a;
static ListTable g_b;

// Builds nothing itself: applies an op made by `from` to both tables.
static bool share(const Op *op) {
    ByteSlice bytes = bytes_make(op->bytes, op->len);
    return list_apply(&g_a, bytes, 1, 100) == ERR_OK && list_apply(&g_b, bytes, 1, 100) == ERR_OK;
}

static CrdtId add_column(ListTable *from, uint64_t replica, const char *name, ListColumnType type) {
    Op op = {0};
    CrdtId zero = {0};
    CrdtId id = {0};
    CHECK(list_make_column(from, replica, zero, str_from_cstr(name), type, false, op.bytes, sizeof(op.bytes), &op.len,
                           &id) == ERR_OK);
    CHECK(share(&op));
    return id;
}

static CrdtId add_row(ListTable *from, uint64_t replica) {
    Op op = {0};
    CrdtId zero = {0};
    CrdtId id = {0};
    CHECK(list_make_row(from, replica, zero, false, op.bytes, sizeof(op.bytes), &op.len, &id) == ERR_OK);
    CHECK(share(&op));
    return id;
}

static void set_cell(ListTable *from, uint64_t replica, CrdtId row, CrdtId column, const char *value) {
    Op op = {0};
    CHECK(list_make_cell(from, replica, row, column, str_from_cstr(value), op.bytes, sizeof(op.bytes), &op.len) ==
          ERR_OK);
    CHECK(share(&op));
}

static void setup(void) {
    list_free(&g_a);
    list_free(&g_b);
    CHECK(list_init(&g_a) == ERR_OK && list_init(&g_b) == ERR_OK);
}

static void test_typed_columns_and_cells(void) {
    setup();
    CrdtId name = add_column(&g_a, 1, "Task", LIST_COL_TEXT);
    CrdtId points = add_column(&g_a, 1, "Points", LIST_COL_NUMBER);
    CrdtId done = add_column(&g_b, 2, "Done", LIST_COL_CHECKBOX);
    CrdtId due = add_column(&g_b, 2, "Due", LIST_COL_DATE);
    CrdtId row = add_row(&g_a, 1);
    set_cell(&g_a, 1, row, name, "Ship part 16");
    set_cell(&g_b, 2, row, points, "-3.5");
    set_cell(&g_a, 1, row, done, "1");
    set_cell(&g_b, 2, row, due, "2026-12-31");
    CHECK(g_a.column_count == 4 && g_b.column_count == 4 && g_a.row_count == 1);
    CHECK(strcmp(list_cell_value(&g_b, row, name), "Ship part 16") == 0);
    CHECK(strcmp(list_cell_value(&g_a, row, points), "-3.5") == 0);
    CHECK(strcmp(list_cell_value(&g_a, row, due), "2026-12-31") == 0);
    CHECK(list_find_column(&g_a, done) != NULL && list_find_column(&g_a, done)->type == LIST_COL_CHECKBOX);

    CHECK(list_value_fits_type(LIST_COL_NUMBER, str_from_cstr("")));
    CHECK(!list_value_fits_type(LIST_COL_NUMBER, str_from_cstr("abc")));
    CHECK(!list_value_fits_type(LIST_COL_NUMBER, str_from_cstr("inf")));
    CHECK(!list_value_fits_type(LIST_COL_NUMBER, str_from_cstr("nan")));
    CHECK(!list_value_fits_type(LIST_COL_CHECKBOX, str_from_cstr("yes")));
    CHECK(!list_value_fits_type(LIST_COL_DATE, str_from_cstr("2026-13-01")));
    CHECK(!list_value_fits_type(LIST_COL_DATE, str_from_cstr("26-1-1")));

    // A builder refuses a value its column rejects; a crafted op is dropped.
    Op op = {0};
    CHECK(list_make_cell(&g_a, 1, row, points, str_from_cstr("lots"), op.bytes, sizeof(op.bytes), &op.len) !=
          ERR_OK);
    CHECK(strcmp(list_cell_value(&g_a, row, points), "-3.5") == 0);
}

// Last writer wins whatever order the two writes arrive in.
static void test_concurrent_writes_converge(void) {
    setup();
    CrdtId column = add_column(&g_a, 1, "Owner", LIST_COL_TEXT);
    CrdtId row = add_row(&g_a, 1);
    Op from_a = {0};
    Op from_b = {0};
    CHECK(list_make_cell(&g_a, 1, row, column, str_from_cstr("ana"), from_a.bytes, sizeof(from_a.bytes),
                         &from_a.len) == ERR_OK);
    CHECK(list_make_cell(&g_b, 2, row, column, str_from_cstr("bo"), from_b.bytes, sizeof(from_b.bytes),
                         &from_b.len) == ERR_OK);
    CHECK(list_apply(&g_a, bytes_make(from_a.bytes, from_a.len), 1, 1) == ERR_OK);
    CHECK(list_apply(&g_a, bytes_make(from_b.bytes, from_b.len), 2, 2) == ERR_OK);
    CHECK(list_apply(&g_b, bytes_make(from_b.bytes, from_b.len), 2, 2) == ERR_OK);
    CHECK(list_apply(&g_b, bytes_make(from_a.bytes, from_a.len), 1, 1) == ERR_OK);
    CHECK(strcmp(list_cell_value(&g_a, row, column), list_cell_value(&g_b, row, column)) == 0);
    // Re-applying an old write changes nothing.
    const char *winner = list_cell_value(&g_a, row, column);
    char kept[8];
    memcpy(kept, winner, strlen(winner) + 1u);
    CHECK(list_apply(&g_a, bytes_make(from_a.bytes, from_a.len), 1, 1) == ERR_OK);
    CHECK(list_apply(&g_a, bytes_make(from_b.bytes, from_b.len), 2, 2) == ERR_OK);
    CHECK(strcmp(list_cell_value(&g_a, row, column), kept) == 0);
}

static void test_view_sorts_and_filters(void) {
    setup();
    CrdtId name = add_column(&g_a, 1, "Name", LIST_COL_TEXT);
    CrdtId size = add_column(&g_a, 1, "Size", LIST_COL_NUMBER);
    static const char *const names[] = {"beta", "Alpha", "gamma", "delta"};
    static const char *const sizes[] = {"10", "9", "", "100"};
    CrdtId rows[4];
    for (size_t i = 0; i < 4u; i++) {
        rows[i] = add_row(&g_a, 1);
        set_cell(&g_a, 1, rows[i], name, names[i]);
        set_cell(&g_a, 1, rows[i], size, sizes[i]);
    }
    uint32_t out[8];
    ListViewSpec spec = {.sort_column = size};
    size_t n = list_view(&g_a, &spec, out, 8);
    CHECK(n == 4 && out[0] == 1 && out[1] == 0 && out[2] == 3 && out[3] == 2);  // 9, 10, 100, empty last.
    spec.sort_column = name;
    n = list_view(&g_a, &spec, out, 8);
    CHECK(n == 4 && out[0] == 1 && out[1] == 0 && out[2] == 3 && out[3] == 2);  // Case-insensitive.
    spec.is_descending = true;
    n = list_view(&g_a, &spec, out, 8);
    CHECK(n == 4 && out[0] == 2 && out[3] == 1);
    ListViewSpec filter = {.filter_column = name, .filter_text = str_from_cstr("ALP")};
    n = list_view(&g_a, &filter, out, 8);
    CHECK(n == 1 && out[0] == 1);

    // A deleted row leaves the view.
    Op op = {0};
    CHECK(list_make_row(&g_a, 1, rows[1], true, op.bytes, sizeof(op.bytes), &op.len, NULL) == ERR_OK);
    CHECK(share(&op));
    ListViewSpec all = {0};
    CHECK(list_view(&g_a, &all, out, 8) == 3 && list_view(&g_b, &all, out, 8) == 3);
}

static void test_comments_and_title(void) {
    setup();
    CrdtId row = add_row(&g_a, 1);
    Op op = {0};
    CHECK(list_make_comment(&g_a, 1, row, str_from_cstr("Looks good"), op.bytes, sizeof(op.bytes), &op.len) ==
          ERR_OK);
    CHECK(list_apply(&g_b, bytes_make(op.bytes, op.len), 42, 1234) == ERR_OK);
    CHECK(g_b.comment_count == 1 && g_b.comments[0].author_id == 42 && g_b.comments[0].sent_at_ms == 1234);
    CHECK(strcmp(g_b.comments[0].body, "Looks good") == 0);
    CHECK(list_make_title(&g_a, 1, str_from_cstr("Launch"), op.bytes, sizeof(op.bytes), &op.len) == ERR_OK);
    CHECK(share(&op));
    CHECK(strcmp(g_a.title, "Launch") == 0 && strcmp(g_b.title, "Launch") == 0);
    CHECK(list_make_comment(&g_a, 1, row, str_from_cstr(""), op.bytes, sizeof(op.bytes), &op.len) != ERR_OK);
}

static void test_hostile_ops_change_nothing(void) {
    setup();
    Op op = {0};
    CrdtId zero = {0};
    CHECK(list_make_column(&g_a, 1, zero, str_from_cstr("Col"), LIST_COL_TEXT, false, op.bytes, sizeof(op.bytes),
                           &op.len, NULL) == ERR_OK);
    for (size_t cut = 0; cut < op.len; cut++) {
        CHECK(list_apply(&g_b, bytes_make(op.bytes, cut), 1, 1) != ERR_OK);
    }
    uint8_t bad[LIST_MAX_OP_BYTES];
    memcpy(bad, op.bytes, op.len);
    bad[0] = 9;  // Unknown version.
    CHECK(list_apply(&g_b, bytes_make(bad, op.len), 1, 1) == ERR_MALFORMED_PACKET);
    CHECK(g_b.column_count == 0);
    srand(16);
    for (int i = 0; i < 4000; i++) {
        size_t len = (size_t)(rand() % 96);
        for (size_t k = 0; k < len; k++) {
            bad[k] = (uint8_t)rand();
        }
        (void)list_apply(&g_b, bytes_make(bad, len), 1, 1);
    }
}

static void test_bookmarks_bar(void) {
    BookmarksBar a;
    BookmarksBar b;
    bar_init(&a);
    bar_init(&b);
    CHECK(bar_url_is_valid(str_from_cstr("https://example.com/spec")));
    CHECK(bar_url_is_valid(str_from_cstr("clack://channel/5")));
    CHECK(!bar_url_is_valid(str_from_cstr("javascript:alert(1)")));
    CHECK(!bar_url_is_valid(str_from_cstr("file:///etc/passwd")));
    CHECK(!bar_url_is_valid(str_from_cstr("https://a b")));
    uint8_t op[BAR_MAX_OP_BYTES];
    size_t len = 0;
    CrdtId zero = {0};
    CHECK(bar_make_item(&a, 1, zero, str_from_cstr("Spec"), str_from_cstr("https://example.com/spec"), false, op,
                        sizeof(op), &len) == ERR_OK);
    CHECK(bar_apply(&a, bytes_make(op, len)) == ERR_OK && bar_apply(&b, bytes_make(op, len)) == ERR_OK);
    CHECK(bar_make_item(&a, 1, zero, str_from_cstr("Bad"), str_from_cstr("ftp://x"), false, op, sizeof(op), &len) !=
          ERR_OK);
    uint32_t visible[BAR_MAX_ITEMS];
    CHECK(bar_visible(&b, visible, BAR_MAX_ITEMS) == 1 && strcmp(b.items[visible[0]].title, "Spec") == 0);
    CHECK(bar_make_item(&b, 2, b.items[0].id, str_from_cstr("Spec"), str_from_cstr("https://example.com/spec"), true,
                        op, sizeof(op), &len) == ERR_OK);
    CHECK(bar_apply(&a, bytes_make(op, len)) == ERR_OK && bar_apply(&b, bytes_make(op, len)) == ERR_OK);
    CHECK(bar_visible(&a, visible, BAR_MAX_ITEMS) == 0 && bar_visible(&b, visible, BAR_MAX_ITEMS) == 0);
    CHECK(bar_apply(&a, bytes_make(op, len - 1u)) == ERR_MALFORMED_PACKET);
}

int main(void) {
    RUN_TEST(test_typed_columns_and_cells);
    RUN_TEST(test_concurrent_writes_converge);
    RUN_TEST(test_view_sorts_and_filters);
    RUN_TEST(test_comments_and_title);
    RUN_TEST(test_hostile_ops_change_nothing);
    RUN_TEST(test_bookmarks_bar);
    list_free(&g_a);
    list_free(&g_b);
    return test_finish("lists_table");
}
