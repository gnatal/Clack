#ifndef CLACK_UI_CRDT_H
#define CLACK_UI_CRDT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

typedef struct {
    uint64_t counter;
    uint64_t replica;
} CrdtId;

int crdt_id_compare(CrdtId a, CrdtId b);
bool crdt_id_is_zero(CrdtId id);
bool crdt_id_equal(CrdtId a, CrdtId b);
uint64_t crdt_new_replica(void);

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t len;
    bool is_ok;
} CrdtWriter;

typedef struct {
    ByteSlice data;
    size_t pos;
    bool is_ok;
} CrdtReader;

CrdtWriter crdt_writer(uint8_t *buf, size_t cap);
void crdt_put_u8(CrdtWriter *w, uint8_t v);
void crdt_put_u16(CrdtWriter *w, uint16_t v);
void crdt_put_u64(CrdtWriter *w, uint64_t v);
void crdt_put_id(CrdtWriter *w, CrdtId id);
void crdt_put_text(CrdtWriter *w, StrSlice text);
void crdt_put_bytes(CrdtWriter *w, const uint8_t *bytes, size_t len);

CrdtReader crdt_reader(ByteSlice data);
uint8_t crdt_get_u8(CrdtReader *r);
uint16_t crdt_get_u16(CrdtReader *r);
uint64_t crdt_get_u64(CrdtReader *r);
CrdtId crdt_get_id(CrdtReader *r);
StrSlice crdt_get_text(CrdtReader *r, size_t max_len, bool allow_newline_tab);
bool crdt_reader_done(const CrdtReader *r);

#endif
