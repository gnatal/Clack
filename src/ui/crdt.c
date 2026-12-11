// Part 16: Lamport ids and the bounded big-endian codec shared by the
// document CRDTs.

#include "ui/crdt.h"

#include <SDL3/SDL.h>
#include <string.h>

int crdt_id_compare(CrdtId a, CrdtId b) {
    if (a.counter != b.counter) {
        return (a.counter < b.counter) ? -1 : 1;
    }
    if (a.replica != b.replica) {
        return (a.replica < b.replica) ? -1 : 1;
    }
    return 0;
}

bool crdt_id_is_zero(CrdtId id) {
    return id.counter == 0 && id.replica == 0;
}

bool crdt_id_equal(CrdtId a, CrdtId b) {
    return a.counter == b.counter && a.replica == b.replica;
}

uint64_t crdt_new_replica(void) {
    // Not a secret: it only has to differ between concurrent writers.
    uint64_t id = 0;
    while (id == 0) {
        uint64_t hi = (uint64_t)SDL_rand_bits();
        uint64_t lo = (uint64_t)SDL_rand_bits();
        id = (hi << 32) | lo;
    }
    return id;
}

// ===========================================================================
// Writer
// ===========================================================================

CrdtWriter crdt_writer(uint8_t *buf, size_t cap) {
    CrdtWriter w = {.buf = buf, .cap = cap, .len = 0, .is_ok = buf != NULL};
    return w;
}

static bool crdt_reserve(CrdtWriter *w, size_t n) {
    if (!w->is_ok || n > w->cap - w->len) {
        w->is_ok = false;
        return false;
    }
    return true;
}

void crdt_put_u8(CrdtWriter *w, uint8_t v) {
    if (crdt_reserve(w, 1u)) {
        w->buf[w->len] = v;
        w->len++;
    }
}

void crdt_put_u16(CrdtWriter *w, uint16_t v) {
    if (crdt_reserve(w, 2u)) {
        w->buf[w->len] = (uint8_t)(v >> 8);
        w->buf[w->len + 1u] = (uint8_t)v;
        w->len += 2u;
    }
}

void crdt_put_u64(CrdtWriter *w, uint64_t v) {
    if (crdt_reserve(w, 8u)) {
        for (size_t i = 0; i < 8u; i++) {
            w->buf[w->len + i] = (uint8_t)(v >> (56u - 8u * i));
        }
        w->len += 8u;
    }
}

void crdt_put_id(CrdtWriter *w, CrdtId id) {
    crdt_put_u64(w, id.counter);
    crdt_put_u64(w, id.replica);
}

void crdt_put_bytes(CrdtWriter *w, const uint8_t *bytes, size_t len) {
    if (len > 0 && crdt_reserve(w, len)) {
        memcpy(w->buf + w->len, bytes, len);
        w->len += len;
    }
}

void crdt_put_text(CrdtWriter *w, StrSlice text) {
    if (text.len > UINT16_MAX) {
        w->is_ok = false;
        return;
    }
    crdt_put_u16(w, (uint16_t)text.len);
    crdt_put_bytes(w, (const uint8_t *)text.ptr, text.len);
}

// ===========================================================================
// Reader
// ===========================================================================

CrdtReader crdt_reader(ByteSlice data) {
    CrdtReader r = {.data = data, .pos = 0, .is_ok = data.ptr != NULL};
    return r;
}

static bool crdt_take(CrdtReader *r, size_t n) {
    if (!r->is_ok || n > r->data.len - r->pos) {
        r->is_ok = false;
        return false;
    }
    return true;
}

uint8_t crdt_get_u8(CrdtReader *r) {
    if (!crdt_take(r, 1u)) {
        return 0;
    }
    uint8_t v = r->data.ptr[r->pos];
    r->pos++;
    return v;
}

uint16_t crdt_get_u16(CrdtReader *r) {
    if (!crdt_take(r, 2u)) {
        return 0;
    }
    uint16_t v = (uint16_t)(((uint16_t)r->data.ptr[r->pos] << 8) | r->data.ptr[r->pos + 1u]);
    r->pos += 2u;
    return v;
}

uint64_t crdt_get_u64(CrdtReader *r) {
    if (!crdt_take(r, 8u)) {
        return 0;
    }
    uint64_t v = 0;
    for (size_t i = 0; i < 8u; i++) {
        v = (v << 8) | r->data.ptr[r->pos + i];
    }
    r->pos += 8u;
    return v;
}

CrdtId crdt_get_id(CrdtReader *r) {
    CrdtId id = {0};
    id.counter = crdt_get_u64(r);
    id.replica = crdt_get_u64(r);
    return id;
}

StrSlice crdt_get_text(CrdtReader *r, size_t max_len, bool allow_newline_tab) {
    size_t len = crdt_get_u16(r);
    if (len > max_len || !crdt_take(r, len)) {
        r->is_ok = false;
        return str_make("", 0);
    }
    StrSlice text = str_make((const char *)r->data.ptr + r->pos, len);
    if (!utf8_is_valid(text.ptr, text.len) || str_has_control_chars(text, allow_newline_tab)) {
        r->is_ok = false;
        return str_make("", 0);
    }
    r->pos += len;
    return text;
}

bool crdt_reader_done(const CrdtReader *r) {
    return r->is_ok && r->pos == r->data.len;
}
