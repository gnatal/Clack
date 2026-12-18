#ifndef CLACK_CORE_RINGBUF_H
#define CLACK_CORE_RINGBUF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

typedef struct {
    uint8_t *buf;
    size_t capacity;
    size_t mask;
    size_t head;
    size_t tail;
    bool owns_buf;
} RingBuf;

ErrCode ringbuf_init(RingBuf *rb, size_t min_capacity);
void ringbuf_destroy(RingBuf *rb);

size_t ringbuf_readable(const RingBuf *rb);
size_t ringbuf_writable(const RingBuf *rb);

ErrCode ringbuf_write(RingBuf *rb, const uint8_t *data, size_t len);

bool ringbuf_peek_at(const RingBuf *rb, size_t skip, uint8_t *out, size_t len);
bool ringbuf_peek(const RingBuf *rb, uint8_t *out, size_t len);

bool ringbuf_read(RingBuf *rb, uint8_t *out, size_t len);

void ringbuf_consume(RingBuf *rb, size_t len);

void ringbuf_read_spans(const RingBuf *rb, const uint8_t **p1, size_t *l1, const uint8_t **p2,
                        size_t *l2);

void ringbuf_write_span(RingBuf *rb, uint8_t **out_ptr, size_t *out_len);
void ringbuf_commit_write(RingBuf *rb, size_t len);

bool ringbuf_take_slice(RingBuf *rb, size_t len, uint8_t *wrap_scratch, size_t scratch_cap,
                        ByteSlice *out_slice);

#endif
