#include "core/ringbuf.h"

#include <stdlib.h>
#include <string.h>

static bool ringbuf_is_pow2(size_t n) {
    return n != 0 && (n & (n - 1u)) == 0;
}

static size_t ringbuf_next_pow2(size_t n) {
    if (n == 0) {
        return 0;
    }
    if (ringbuf_is_pow2(n)) {
        return n;
    }
    size_t p = 1u;
    while (p < n) {
        if (p > SIZE_MAX / 2u) {
            return 0;
        }
        p <<= 1u;
    }
    return p;
}

ErrCode ringbuf_init(RingBuf *rb, size_t min_capacity) {
    if (rb == NULL || min_capacity == 0) {
        return ERR_INVALID_ARG;
    }
    size_t cap = ringbuf_next_pow2(min_capacity);
    if (cap == 0) {
        return ERR_OUT_OF_MEMORY;
    }
    uint8_t *buf = calloc(1, cap);
    if (buf == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    RingBuf fresh = {0};
    fresh.buf = buf;
    fresh.capacity = cap;
    fresh.mask = cap - 1u;
    fresh.owns_buf = true;
    *rb = fresh;
    return ERR_OK;
}

ErrCode ringbuf_init_external(RingBuf *rb, uint8_t *buf, size_t capacity) {
    if (rb == NULL || buf == NULL || !ringbuf_is_pow2(capacity)) {
        return ERR_INVALID_ARG;
    }
    RingBuf fresh = {0};
    fresh.buf = buf;
    fresh.capacity = capacity;
    fresh.mask = capacity - 1u;
    fresh.owns_buf = false;
    *rb = fresh;
    return ERR_OK;
}

void ringbuf_destroy(RingBuf *rb) {
    if (rb == NULL) {
        return;
    }
    if (rb->owns_buf) {
        free(rb->buf);
    }
    memset(rb, 0, sizeof(*rb));
}

void ringbuf_reset(RingBuf *rb) {
    if (rb == NULL) {
        return;
    }
    rb->head = 0;
    rb->tail = 0;
}

size_t ringbuf_readable(const RingBuf *rb) {
    return rb->tail - rb->head;
}

size_t ringbuf_writable(const RingBuf *rb) {
    return rb->capacity - (rb->tail - rb->head);
}

ErrCode ringbuf_write(RingBuf *rb, const uint8_t *data, size_t len) {
    if (rb == NULL || (data == NULL && len > 0)) {
        return ERR_INVALID_ARG;
    }
    if (len == 0) {
        return ERR_OK;
    }
    if (len > ringbuf_writable(rb)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    size_t pos = rb->tail & rb->mask;
    size_t first = rb->capacity - pos;
    if (first >= len) {
        memcpy(&rb->buf[pos], data, len);
    } else {
        memcpy(&rb->buf[pos], data, first);
        memcpy(rb->buf, &data[first], len - first);
    }
    rb->tail += len;
    return ERR_OK;
}

bool ringbuf_peek_at(const RingBuf *rb, size_t skip, uint8_t *out, size_t len) {
    size_t avail = ringbuf_readable(rb);
    if (skip > avail || len > avail - skip) {
        return false;
    }
    if (len == 0) {
        return true;
    }
    size_t pos = (rb->head + skip) & rb->mask;
    size_t first = rb->capacity - pos;
    if (first >= len) {
        memcpy(out, &rb->buf[pos], len);
    } else {
        memcpy(out, &rb->buf[pos], first);
        memcpy(&out[first], rb->buf, len - first);
    }
    return true;
}

bool ringbuf_peek(const RingBuf *rb, uint8_t *out, size_t len) {
    return ringbuf_peek_at(rb, 0, out, len);
}

bool ringbuf_read(RingBuf *rb, uint8_t *out, size_t len) {
    if (!ringbuf_peek(rb, out, len)) {
        return false;
    }
    rb->head += len;
    return true;
}

void ringbuf_consume(RingBuf *rb, size_t len) {
    size_t avail = ringbuf_readable(rb);
    rb->head += (len <= avail) ? len : avail;
}

void ringbuf_read_span(const RingBuf *rb, const uint8_t **out_ptr, size_t *out_len) {
    size_t avail = ringbuf_readable(rb);
    size_t pos = rb->head & rb->mask;
    size_t to_end = rb->capacity - pos;
    *out_ptr = &rb->buf[pos];
    *out_len = (avail < to_end) ? avail : to_end;
}

void ringbuf_read_spans(const RingBuf *rb, const uint8_t **p1, size_t *l1, const uint8_t **p2,
                        size_t *l2) {
    size_t avail = ringbuf_readable(rb);
    size_t pos = rb->head & rb->mask;
    size_t to_end = rb->capacity - pos;
    *p1 = &rb->buf[pos];
    if (avail <= to_end) {
        *l1 = avail;
        *p2 = rb->buf;
        *l2 = 0u;
    } else {
        *l1 = to_end;
        *p2 = rb->buf;
        *l2 = avail - to_end;
    }
}

void ringbuf_write_span(RingBuf *rb, uint8_t **out_ptr, size_t *out_len) {
    size_t free_bytes = ringbuf_writable(rb);
    size_t pos = rb->tail & rb->mask;
    size_t to_end = rb->capacity - pos;
    *out_ptr = &rb->buf[pos];
    *out_len = (free_bytes < to_end) ? free_bytes : to_end;
}

void ringbuf_commit_write(RingBuf *rb, size_t len) {
    size_t free_bytes = ringbuf_writable(rb);
    rb->tail += (len <= free_bytes) ? len : free_bytes;
}

bool ringbuf_take_slice(RingBuf *rb, size_t len, uint8_t *wrap_scratch, size_t scratch_cap,
                        ByteSlice *out_slice) {
    if (len > ringbuf_readable(rb)) {
        return false;
    }
    if (len == 0) {
        *out_slice = bytes_make(rb->buf, 0);
        return true;
    }
    size_t pos = rb->head & rb->mask;
    size_t to_end = rb->capacity - pos;
    if (to_end >= len) {
        // Common path: contiguous in the ring buffer (zero-copy).
        *out_slice = bytes_make(&rb->buf[pos], len);
        rb->head += len;
        return true;
    }
    if (wrap_scratch == NULL || scratch_cap < len) {
        return false;
    }
    memcpy(wrap_scratch, &rb->buf[pos], to_end);
    memcpy(&wrap_scratch[to_end], rb->buf, len - to_end);
    rb->head += len;
    *out_slice = bytes_make(wrap_scratch, len);
    return true;
}
