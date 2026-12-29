#ifndef CLACK_UI_CANVAS_CRDT_H
#define CLACK_UI_CANVAS_CRDT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/model/sync/crdt.h"

#define CANVAS_MAX_ELEMS          65536u
#define CANVAS_MAX_INSERT_BYTES   8000u
#define CANVAS_MAX_DELETE_IDS     400u
#define CANVAS_MAX_OP_BYTES       16000u
#define CANVAS_CHECKLIST_MAX_ITEMS 100u

typedef enum {
    CANVAS_BLOCK_PARAGRAPH  = 0,
    CANVAS_BLOCK_HEADING    = 1,
    CANVAS_BLOCK_CHECKLIST  = 2,
    CANVAS_BLOCK_CODE       = 3,
    CANVAS_BLOCK_EMBED_MSG  = 4,
    CANVAS_BLOCK_EMBED_FILE = 5,
} CanvasBlockKind;

typedef struct {
    CanvasBlockKind kind;
    size_t start;
    size_t len;
    StrSlice content;
    StrSlice meta;
    uint8_t heading_level;
    bool is_checked;
} CanvasBlock;

typedef struct {
    CanvasBlock items[CANVAS_CHECKLIST_MAX_ITEMS];
    size_t count;
    size_t total;
    size_t done;
} CanvasChecklist;

typedef struct {
    CrdtId id;
    uint8_t bytes[4];
    uint8_t len;
    bool is_deleted;
} CanvasElem;

typedef struct {
    CanvasElem *elems;
    uint32_t count;
    uint32_t visible_count;
    size_t visible_bytes;
    uint64_t clock;
} CanvasDoc;

ErrCode canvas_init(CanvasDoc *doc);
void canvas_free(CanvasDoc *doc);

ErrCode canvas_apply(CanvasDoc *doc, ByteSlice op);

ErrCode canvas_text(const CanvasDoc *doc, char *out, size_t cap, size_t *out_len);

bool canvas_text_equals(const CanvasDoc *doc, StrSlice head, StrSlice tail);

size_t canvas_editor_head(StrSlice text, size_t editor_cap, size_t head_bytes);

ErrCode canvas_make_edit(CanvasDoc *doc, uint64_t replica, StrSlice target, uint8_t *out, size_t cap,
                         size_t *out_len, bool *out_has_op);

size_t canvas_parse_blocks(StrSlice text, CanvasBlock *out, size_t cap);

void canvas_checklist(StrSlice text, CanvasChecklist *out);

ErrCode canvas_toggle_checklist(CanvasDoc *doc, uint64_t replica, size_t block_start, uint8_t *out, size_t cap,
                                size_t *out_len);

#endif
