#ifndef CLACK_UI_CRDT_H
#define CLACK_UI_CRDT_H

// Part 16: shared pieces of the document CRDTs (canvas_crdt, list_table,
// bookmarks_bar) and of the sidebar layout codec. Pure, SDL-free.
//
// Every op plaintext is decrypted network input: it is parsed with a bounded
// reader that fails closed (any overrun sets is_ok = false and every later
// read returns zero), and validated before it touches a document.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

// A Lamport timestamp: (counter, replica). Replica ids are random per
// editing session, so two writers never mint the same id. (0, 0) means
// "none" (e.g. the head of a canvas).
typedef struct {
    uint64_t counter;
    uint64_t replica;
} CrdtId;

// Total order: counter first, then replica.
int crdt_id_compare(CrdtId a, CrdtId b);
bool crdt_id_is_zero(CrdtId id);
bool crdt_id_equal(CrdtId a, CrdtId b);
// A random non-zero replica id for this editing session.
uint64_t crdt_new_replica(void);

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t len;
    bool is_ok;  // False once anything did not fit.
} CrdtWriter;

typedef struct {
    ByteSlice data;
    size_t pos;
    bool is_ok;  // False once a read overran or a check failed.
} CrdtReader;

CrdtWriter crdt_writer(uint8_t *buf, size_t cap);
void crdt_put_u8(CrdtWriter *w, uint8_t v);
void crdt_put_u16(CrdtWriter *w, uint16_t v);
void crdt_put_u64(CrdtWriter *w, uint64_t v);
void crdt_put_id(CrdtWriter *w, CrdtId id);
// u16 length + bytes.
void crdt_put_text(CrdtWriter *w, StrSlice text);
void crdt_put_bytes(CrdtWriter *w, const uint8_t *bytes, size_t len);

CrdtReader crdt_reader(ByteSlice data);
uint8_t crdt_get_u8(CrdtReader *r);
uint16_t crdt_get_u16(CrdtReader *r);
uint64_t crdt_get_u64(CrdtReader *r);
CrdtId crdt_get_id(CrdtReader *r);
// Reads u16 length + bytes; the text must be valid UTF-8 of at most
// max_len bytes without control characters (newlines and tabs allowed when
// allow_newline_tab), else is_ok turns false. Borrows the reader's bytes.
StrSlice crdt_get_text(CrdtReader *r, size_t max_len, bool allow_newline_tab);
// True when everything was read and every check passed.
bool crdt_reader_done(const CrdtReader *r);

#endif
