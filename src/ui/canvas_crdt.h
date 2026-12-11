#ifndef CLACK_UI_CANVAS_CRDT_H
#define CLACK_UI_CANVAS_CRDT_H

// Part 16: a Canvas is a markdown document edited by several people at once.
// Its text is a replicated growable array (RGA) of code points: every code
// point has a unique Lamport id and remembers the element it was typed after
// (its origin). Deleted code points stay as invisible tombstones so later
// inserts can still find their origin. Applying the same ops in any order
// that respects causality (the hub's per-channel log does) gives every
// member the same text.
//
// Op plaintext (inside a sealed DOC_OP), big-endian:
//   u8 version (1), u16 record count, then records:
//     INSERT (1): CrdtId first, CrdtId origin, u16 len, UTF-8 bytes.
//                 Code point k gets id (first.counter + k, first.replica)
//                 and origin (k == 0 ? origin : the previous code point).
//     DELETE (2): u16 count, count x CrdtId.
//
// Pure and SDL-free (apart from crdt_new_replica).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/crdt.h"

#define CANVAS_MAX_ELEMS          65536u  // Code points, tombstones included.
#define CANVAS_MAX_INSERT_BYTES   8000u   // Per op (a long paste takes several ops).
#define CANVAS_MAX_DELETE_IDS     400u    // Per op.
#define CANVAS_MAX_OP_BYTES       16000u

typedef struct {
    CrdtId id;
    uint8_t bytes[4];  // One UTF-8 code point.
    uint8_t len;
    bool is_deleted;
} CanvasElem;

typedef struct {
    CanvasElem *elems;     // Document order.
    uint32_t count;
    uint32_t visible_count;
    size_t visible_bytes;
    uint64_t clock;        // Highest counter seen (Lamport).
} CanvasDoc;

ErrCode canvas_init(CanvasDoc *doc);
void canvas_free(CanvasDoc *doc);

// Applies one op (ours or anyone's). Already-applied inserts and deletes are
// ignored (idempotent). ERR_MALFORMED_PACKET for a malformed op (nothing
// applied); ERR_NOT_FOUND when an insert's origin is unknown (a causality
// gap: nothing applied); ERR_LIMIT_REACHED when the canvas is full.
ErrCode canvas_apply(CanvasDoc *doc, ByteSlice op);

// The visible text (NUL-terminated). ERR_BUFFER_TOO_SMALL if it does not fit.
ErrCode canvas_text(const CanvasDoc *doc, char *out, size_t cap, size_t *out_len);

// Makes the document read `target` (valid UTF-8): diffs it against the
// current text (common prefix and suffix), applies the change locally and
// encodes it as one op into out. A large change may need several ops: call
// again until *out_has_op is false.
ErrCode canvas_make_edit(CanvasDoc *doc, uint64_t replica, StrSlice target, uint8_t *out, size_t cap,
                         size_t *out_len, bool *out_has_op);

#endif
