# `src/ui/model/sync/` Notes

Conflict-free data types behind shared canvases and lists.

## `canvas_crdt.c`
- **File overview:** Part 16: the Canvas RGA (see canvas_crdt.h).
- `static int64_t canvas_find(const CanvasDoc *doc, CrdtId id) {` — Index of the element with this id, or -1. Linear: ops are small and the common case (a typed run) finds its origin without a lookup.
- `static int64_t canvas_find_near(const CanvasDoc *doc, CrdtId id, int64_t origin) {` — Whether an inserted code point is already here, without a full scan in the common cases: an id past the clock is new (the clock covers every applied id), and a repeated run sits right after its origin.
- `static uint32_t canvas_insert_after(CanvasDoc *doc, int64_t origin_index, const CanvasElem *e...` — RGA integration: right after the origin, skipping every element with a greater id (those were inserted concurrently, or later, at the same spot and win the left position). Returns the new element's index.
- `typedef struct {` — Applying ops
- `size_t cp_len = utf8_decode(ins->text.ptr, ins->text.len, pos, &cp);` — 1..4 (validated text).
- `origin = existing;` — Already applied (a replay): keep walking the run.
- `return;` — Unknown (its insert never reached us) or already gone.
- `bool is_sane = out->first.counter != 0 && out->first.replica != 0 && out->text.len > 0 &&` — Ids are never zero, and a run must not wrap its counter.
- `static bool canvas_op_is_well_formed(ByteSlice op) {` — Parses the whole op first so a malformed one changes nothing.
- `static uint32_t canvas_visible_index(const CanvasDoc *doc, uint32_t k) {` — Local edits
- `static uint32_t canvas_visible_index(const CanvasDoc *doc, uint32_t k) {` — Index of the k-th visible element, or doc->count when k is past the end.
- `uint32_t prefix;` — Code points kept at the start.
- `uint32_t old_mid;` — Visible code points to delete after the prefix.
- `size_t new_mid_start;` — Byte range of target to insert.
- `static void canvas_diff(const CanvasDoc *doc, StrSlice target, CanvasDiff *out) {` — Common prefix and suffix in code points between the visible text and target.
- `static void canvas_encode_insert(const CanvasDoc *doc, uint64_t replica, const CanvasDiff *di...` — Inserts at most CANVAS_MAX_INSERT_BYTES (on a code point boundary).
- `bool does_insert = has_insert && diff.old_mid <= CANVAS_MAX_DELETE_IDS;` — Deletes go first; inserts only once every delete of the edit fits in this op (so the insert's origin is final).
- `static bool canvas_starts_with(StrSlice s, const char *prefix) {` — Part 20: Canvas structured blocks (checklists, fenced code, embeds)
- `static size_t canvas_parse_code(StrSlice text, StrSlice line, size_t body_start, CanvasBlock *blk) {` — Fenced code block: ```lang ... ```. A fence that is never closed runs to the end of the text, so checklist lines being typed inside it are not items.
- `static size_t canvas_checklist_marker_len(StrSlice line, bool *out_is_checked) {` — Length of "- [ ]" / "- [x]" / "- [X]", or 0. Members who toggle the same item concurrently each delete the old mark and insert their own, leaving "[xx]" or "[  ]": a run of marks (up to CANVAS_MARKER_MAX_BYTES) counts as one, checked if any is an x, so the line stays an item on every replica.
- `static bool canvas_parse_heading_line(StrSlice line, CanvasBlock *blk) {` — Heading: #, ##, ###
- `static bool canvas_next_block(StrSlice text, size_t *pos, CanvasBlock *blk) {` — Reads the block at `*pos` and advances past it; false at the end. A line that matches nothing else is a paragraph.

## `canvas_crdt.h`
- **File overview:** Part 16: a Canvas is a markdown document edited by several people at once. Its text is a replicated growable array (RGA) of code points: every code point has a unique Lamport id and remembers the element it was typed after (its origin). Deleted code points stay as invisible tombstones so later inserts can still find their origin. Applying the same ops in any order that respects causality (the hub's per-channel log does) gives every member the same text.
- `#include <stdbool.h>` — Op plaintext (inside a sealed DOC_OP), big-endian: u8 version (1), u16 record count, then records: INSERT (1): CrdtId first, CrdtId origin, u16 len, UTF-8 bytes. Code point k gets id (first.counter + k, first.replica) and origin (k == 0 ? origin : the previous code point). DELETE (2): u16 count, count x CrdtId.
- `#include <stdbool.h>` — Pure and SDL-free (apart from crdt_new_replica).
- `#define CANVAS_MAX_ELEMS          65536u` — Code points, tombstones included.
- `#define CANVAS_MAX_INSERT_BYTES   8000u` — Per op (a long paste takes several ops).
- `#define CANVAS_MAX_DELETE_IDS     400u` — Per op.
- `CANVAS_BLOCK_CHECKLIST  = 2,` — "- [ ] item" or "- [x] item"
- `CANVAS_BLOCK_CODE       = 3,` — Fenced ```lang ... ```
- `CANVAS_BLOCK_EMBED_MSG  = 4,` — clack://msg/<channel>/<msg>
- `CANVAS_BLOCK_EMBED_FILE = 5,` — clack://file/<sha256>
- `size_t start;` — Byte offset in the canvas text.
- `size_t len;` — Byte length in the canvas text.
- `StrSlice content;` — Inner text (code body, checklist label, heading text, or embed URL).
- `StrSlice meta;` — Language tag for CODE, or empty.
- `uint8_t heading_level;` — 1..3 for HEADING.
- `bool is_checked;` — CHECKLIST only.
- `uint8_t bytes[4];` — One UTF-8 code point.
- `CanvasElem *elems;` — Document order.
- `uint64_t clock;` — Highest counter seen (Lamport).
- `ErrCode canvas_apply(CanvasDoc *doc, ByteSlice op);` — Applies one op (ours or anyone's). Already-applied inserts and deletes are ignored (idempotent). ERR_MALFORMED_PACKET for a malformed op (nothing applied); ERR_NOT_FOUND when an insert's origin is unknown (a causality gap: nothing applied); ERR_LIMIT_REACHED when the canvas is full.
- `ErrCode canvas_text(const CanvasDoc *doc, char *out, size_t cap, size_t *out_len);` — The visible text (NUL-terminated). ERR_BUFFER_TOO_SMALL if it does not fit.
- `ErrCode canvas_make_edit(CanvasDoc *doc, uint64_t replica, StrSlice target, uint8_t *out, siz...` — Makes the document read `target` (valid UTF-8): diffs it against the current text (common prefix and suffix), applies the change locally and encodes it as one op into out. A large change may need several ops: call again until *out_has_op is false.
- `bool canvas_text_equals(const CanvasDoc *doc, StrSlice head, StrSlice tail);` — The visible text is head followed by tail (split on a code point boundary).
- `size_t canvas_editor_head(StrSlice text, size_t editor_cap, size_t head_bytes);` — How much of a canvas to show: all of it if it fits in editor_cap, else up to head_bytes cut after a newline (or a code point).
- `static bool canvas_has_room(const CanvasDoc *doc, StrSlice inserted) {` — Checked before the first delete of a replacement: ERR_LIMIT_REACHED then changes nothing, instead of deleting the old text and failing to insert the new.
- `size_t canvas_parse_blocks(StrSlice text, CanvasBlock *out, size_t cap);` — Part 20: parses canvas markdown into structured blocks (headings, checklists, fenced code blocks, embedded messages/files, and paragraphs). Returns number of blocks written (up to `cap`).
- `void canvas_checklist(StrSlice text, CanvasChecklist *out);` — The checklist items of a canvas: the first CANVAS_CHECKLIST_MAX_ITEMS in `items` (slices into `text`), and counts over all of them. The bound keeps the per-frame layout inside Clay's element budget. The UI and the click handler both use it, so an item index means the same line in both.
- `ErrCode canvas_toggle_checklist(CanvasDoc *doc, uint64_t replica, size_t block_start, uint8_t...` — Part 20: toggles the checklist item starting at `block_start` ("- [ ]" <-> "- [x]"), applies the CRDT op to `doc`, and writes the encoded op to `out`. Rewrites a run of marks as one. ERR_INVALID_ARG when no item starts there.

## `crdt.c`
- **File overview:** Part 16: Lamport ids and the bounded big-endian codec shared by the document CRDTs.
- `uint64_t id = 0;` — Not a secret: it only has to differ between concurrent writers.
- `CrdtWriter crdt_writer(uint8_t *buf, size_t cap) {` — Writer
- `CrdtReader crdt_reader(ByteSlice data) {` — Reader

## `crdt.h`
- **File overview:** Part 16: shared pieces of the document CRDTs (canvas_crdt, list_table, bookmarks_bar) and of the sidebar layout codec. Pure, SDL-free.
- `#include <stdbool.h>` — Every op plaintext is decrypted network input: it is parsed with a bounded reader that fails closed (any overrun sets is_ok = false and every later read returns zero), and validated before it touches a document.
- `typedef struct {` — A Lamport timestamp: (counter, replica). Replica ids are random per editing session, so two writers never mint the same id. (0, 0) means "none" (e.g. the head of a canvas).
- `int crdt_id_compare(CrdtId a, CrdtId b);` — Total order: counter first, then replica.
- `uint64_t crdt_new_replica(void);` — A random non-zero replica id for this editing session.
- `bool is_ok;` — False once anything did not fit.
- `bool is_ok;` — False once a read overran or a check failed.
- `void crdt_put_text(CrdtWriter *w, StrSlice text);` — u16 length + bytes.
- `StrSlice crdt_get_text(CrdtReader *r, size_t max_len, bool allow_newline_tab);` — Reads u16 length + bytes; the text must be valid UTF-8 of at most max_len bytes without control characters (newlines and tabs allowed when allow_newline_tab), else is_ok turns false. Borrows the reader's bytes.
- `bool crdt_reader_done(const CrdtReader *r);` — True when everything was read and every check passed.

## `list_table.c`
- **File overview:** Part 16: the List LWW table (see list_table.h).
- `static bool list_parse_number(StrSlice value, double *out) {` — Values
- `!(fabs(v) <= DBL_MAX)` — Rejects NaN and infinities. MinGW's `isfinite` macro narrows to `float` internally, which `-Wconversion` refuses.
- `static ListColumn *list_column_mut(ListTable *table, CrdtId id) {` — Lookup
- `typedef struct {` — Applying records (each validated before any record is applied)
- `return;` — An older (or the same) write loses.
- `static void list_apply_cell(ListTable *table, const ListRecord *rec) {` — A cell needs its row and column (causal order guarantees both arrived); its value must suit the column's type at the time of writing.
- `return;` — Replayed.
- `static CrdtId list_next_ts(ListTable *table, uint64_t replica) {` — Builders
- `static char list_lower(char c) {` — Sorted, filtered view
- `static int list_compare_values(ListColumnType type, const char *a, const char *b) {` — Empty values always sort last, whichever direction.
- `static void list_sort_keys(ListSortKey *keys, size_t n, ListColumnType type, bool is_descendi...` — Insertion sort: at most LIST_MAX_ROWS rows, stable (ties keep creation order).
- `static ListSortKey keys[LIST_MAX_ROWS];` — UI thread only.

## `list_table.h`
- **File overview:** Part 16: a List is a small shared table (typed columns, rows, cells and per-row comments) kept as a last-writer-wins CRDT: every column, row and cell carries the Lamport timestamp of its last write and a newer write wins, whatever order ops arrive in. Deletions are tombstones (a newer write can bring a row back, as in every LWW map). Comments only grow.
- `#include <stdbool.h>` — Op plaintext (inside a sealed DOC_OP), big-endian: u8 version (1), u16 record count, then records: COLUMN (1): CrdtId id, CrdtId ts, u8 type, u8 is_deleted, text name ROW (2): CrdtId id, CrdtId ts, u8 is_deleted CELL (3): CrdtId row, CrdtId column, CrdtId ts, text value COMMENT (4): CrdtId id, CrdtId row, text body TITLE (5): CrdtId ts, text title (the list's name) A comment's author and time come from the DOC_OP that carried it (the hub stamps them; the author's signature covers the op).
- `#include <stdbool.h>` — Pure and SDL-free.
- `LIST_COL_NUMBER   = 1,` — Empty, or a decimal number.
- `LIST_COL_CHECKBOX = 2,` — "" (unchecked) or "1".
- `LIST_COL_DATE     = 3,` — Empty, or YYYY-MM-DD.
- `ListColumn columns[LIST_MAX_COLUMNS];` — First-write order (the log's: the same everywhere).
- `ListRow rows[LIST_MAX_ROWS];` — First-write order.
- `ListCell *cells;` — Heap: LIST_MAX_CELLS.
- `ListComment *comments;` — Heap: LIST_MAX_COMMENTS, arrival order.
- `ErrCode list_apply(ListTable *table, ByteSlice op, uint64_t author_id, int64_t sent_at_ms);` — Applies one op. author_id / sent_at_ms: from its DOC_OP. Malformed ops (bad codec, invalid UTF-8, a cell value its column type rejects) change nothing: ERR_MALFORMED_PACKET. Writes past a cap are dropped.
- `ErrCode list_make_column(ListTable *table, uint64_t replica, CrdtId id, StrSlice name, ListCo...` — Builders for local edits: each encodes one op into out (the caller then applies it through list_apply like anyone else's). A zero id mints a new one; *out_id (may be NULL) receives the id written.
- `const char *list_cell_value(const ListTable *table, CrdtId row_id, CrdtId column_id);` — The value of a cell ("" when never written).
- `CrdtId sort_column;` — Zero: creation order.
- `CrdtId filter_column;` — Zero: no filter.
- `StrSlice filter_text;` — Case-insensitive (ASCII) substring; for a checkbox "1" or "".
- `size_t list_view(const ListTable *table, const ListViewSpec *spec, uint32_t *out_rows, size_t...` — Indexes into table->rows of the live rows the spec keeps, sorted by the column's type (numbers numerically, dates by day, text case-insensitively; empty values last). Returns the count written (at most cap).
