#ifndef CLACK_CORE_RINGBUF_H
#define CLACK_CORE_RINGBUF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Power-of-two circular byte buffer for zero-memmove socket I/O (Part 7).
//
// Invariants:
//   * capacity is a power of two; mask == capacity - 1.
//   * head and tail are monotonically increasing byte counters (unsigned wrap
//     modulo 2^64 is well-defined); readable == tail - head <= capacity.
//   * Not thread-safe: owned by a single I/O thread per connection.
typedef struct {
    uint8_t *buf;
    size_t capacity;
    size_t mask;
    size_t head;  // Next byte to read.
    size_t tail;  // Next byte to write.
    bool owns_buf;
} RingBuf;

// Allocates a power-of-two ring buffer of at least `min_capacity` bytes.
ErrCode ringbuf_init(RingBuf *rb, size_t min_capacity);
// Wraps a caller-owned buffer whose capacity must be a power of two.
ErrCode ringbuf_init_external(RingBuf *rb, uint8_t *buf, size_t capacity);
void ringbuf_destroy(RingBuf *rb);
void ringbuf_reset(RingBuf *rb);

size_t ringbuf_readable(const RingBuf *rb);
size_t ringbuf_writable(const RingBuf *rb);

// Copies `len` bytes into the ring buffer. Fails with ERR_BUFFER_TOO_SMALL if
// not enough free space exists (never partially writes).
ErrCode ringbuf_write(RingBuf *rb, const uint8_t *data, size_t len);

// Copies `len` bytes from offset `skip` ahead of head without consuming them.
bool ringbuf_peek_at(const RingBuf *rb, size_t skip, uint8_t *out, size_t len);
bool ringbuf_peek(const RingBuf *rb, uint8_t *out, size_t len);

// Copies `len` bytes out and advances head. Fails if fewer than `len` readable.
bool ringbuf_read(RingBuf *rb, uint8_t *out, size_t len);

// Advances head by `len` bytes (must be <= ringbuf_readable(rb)).
void ringbuf_consume(RingBuf *rb, size_t len);

// Contiguous readable span starting at head (up to wrap boundary).
// Useful for send() or zero-copy frame inspection.
void ringbuf_read_span(const RingBuf *rb, const uint8_t **out_ptr, size_t *out_len);
// Returns both readable spans (second span is len 0 when data does not wrap)
// for single-syscall scatter-gather sendmsg() flushes.
void ringbuf_read_spans(const RingBuf *rb, const uint8_t **p1, size_t *l1, const uint8_t **p2,
                        size_t *l2);

// Contiguous writable span starting at tail (up to wrap boundary).
// Useful for recv() directly into the ring buffer without an intermediate copy.
void ringbuf_write_span(RingBuf *rb, uint8_t **out_ptr, size_t *out_len);
void ringbuf_commit_write(RingBuf *rb, size_t len);

// Returns a zero-copy view of `len` bytes at head when they do not wrap;
// otherwise copies the split payload into `wrap_scratch` (must hold >= len).
// Consumes `len` bytes on success.
bool ringbuf_take_slice(RingBuf *rb, size_t len, uint8_t *wrap_scratch, size_t scratch_cap,
                        ByteSlice *out_slice);

#endif
