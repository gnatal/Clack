#include <stdio.h>
#include <string.h>

#include "core/endian.h"
#include "core/ringbuf.h"
#include "core/slab_ring.h"
#include "net/protocol.h"
#include "test_util.h"

static void test_ringbuf_wrap_and_spans(void) {
    RingBuf rb = {0};
    CHECK(ringbuf_init(&rb, 60) == ERR_OK);
    CHECK(rb.capacity == 64);

    uint8_t src[48];
    for (size_t i = 0; i < sizeof(src); i++) {
        src[i] = (uint8_t)i;
    }
    CHECK(ringbuf_write(&rb, src, 48) == ERR_OK);
    CHECK(ringbuf_readable(&rb) == 48 && ringbuf_writable(&rb) == 16);
    uint8_t out[48] = {0};
    CHECK(ringbuf_peek(&rb, out, 40));
    ringbuf_consume(&rb, 40);
    CHECK(memcmp(out, src, 40) == 0);
    CHECK(ringbuf_readable(&rb) == 8);

    CHECK(ringbuf_write(&rb, src, 40) == ERR_OK);
    CHECK(ringbuf_readable(&rb) == 48);
    CHECK(ringbuf_peek(&rb, out, 48));
    CHECK(memcmp(out, &src[40], 8) == 0 && memcmp(&out[8], src, 40) == 0);
    CHECK(ringbuf_readable(&rb) == 48);

    uint8_t scratch[64];
    ByteSlice slice = {0};
    CHECK(ringbuf_take_slice(&rb, 8, scratch, sizeof(scratch), &slice));
    CHECK(slice.len == 8 && slice.ptr == &rb.buf[40]);
    CHECK(ringbuf_take_slice(&rb, 40, scratch, sizeof(scratch), &slice));
    CHECK(slice.len == 40 && memcmp(slice.ptr, src, 40) == 0);
    CHECK(ringbuf_readable(&rb) == 0);
    ringbuf_destroy(&rb);
}

static void test_ringbuf_frame_wrap_and_overflow_guard(void) {
    RingBuf rb = {0};
    CHECK(ringbuf_init(&rb, 128) == ERR_OK);

    uint8_t pad[110] = {0};
    CHECK(ringbuf_write(&rb, pad, sizeof(pad)) == ERR_OK);
    ringbuf_consume(&rb, sizeof(pad));

    ProtoFrameHeader in_hdr = {
        .payload_len = 20,
        .opcode = (uint8_t)PACKET_MESSAGE,
        .flags = (uint8_t)PROTO_FLAG_E2EE,
        .channel_id = 42,
        .message_id = 999,
    };
    uint8_t raw_hdr[PROTO_FRAME_HEADER_BYTES];
    CHECK(proto_frame_encode_header(&in_hdr, raw_hdr) == ERR_OK);
    const uint8_t body[] = "0123456789abcdefghij";
    const size_t body_len = 20u;
    CHECK(ringbuf_write(&rb, raw_hdr, sizeof(raw_hdr)) == ERR_OK);
    size_t head_before = rb.head;
    ProtoFrameHeader out_hdr = {0};
    ByteSlice payload = {0};
    uint8_t scratch[64];
    bool ready = true;
    CHECK(proto_ringbuf_read_frame(&rb, &out_hdr, scratch, sizeof(scratch), &payload, &ready) == ERR_OK);
    CHECK(!ready && rb.head == head_before);

    CHECK(ringbuf_write(&rb, body, body_len) == ERR_OK);
    CHECK(proto_ringbuf_read_frame(&rb, &out_hdr, scratch, sizeof(scratch), &payload, &ready) == ERR_OK);
    CHECK(ready && payload.len == body_len && memcmp(payload.ptr, body, body_len) == 0);
    CHECK(out_hdr.opcode == PACKET_MESSAGE && out_hdr.flags == PROTO_FLAG_E2EE);
    CHECK(out_hdr.channel_id == 42 && out_hdr.message_id == 999);

    uint8_t evil[PROTO_FRAME_HEADER_BYTES] = {0};
    clack_write_u32_le(evil, CLACK_MAX_FRAME_SIZE + 1u);
    CHECK(ringbuf_write(&rb, evil, sizeof(evil)) == ERR_OK);
    head_before = rb.head;
    CHECK(proto_ringbuf_read_frame(&rb, &out_hdr, scratch, sizeof(scratch), &payload, &ready) ==
          ERR_FRAME_TOO_LARGE);
    CHECK(!ready && rb.head == head_before);
    ringbuf_destroy(&rb);
}

static void test_slab_ring_fifo_and_out_of_order(void) {
    SlabRing *slab = NULL;
    CHECK(slab_ring_create(256, &slab) == ERR_OK);

    char *p[4] = {0};
    uint32_t off[4] = {0};
    for (int i = 0; i < 4; i++) {
        char tmp[32];
        int n = snprintf(tmp, sizeof(tmp), "entry-%d-payload", i);
        CHECK(slab_ring_alloc_str(slab, str_make(tmp, (size_t)n), &p[i], &off[i]) == ERR_OK);
        CHECK(strcmp(p[i], tmp) == 0);
    }
    slab_ring_release(slab, off[1]);
    slab_ring_release(slab, off[3]);
    CHECK(slab_ring_used(slab) > 0);
    slab_ring_release(slab, off[0]);
    CHECK(slab_ring_used(slab) > 0);
    slab_ring_release(slab, off[2]);
    CHECK(slab_ring_used(slab) == 0);

    for (uint32_t i = 0; i < 10000; i++) {
        char tmp[48];
        int n = snprintf(tmp, sizeof(tmp), "msg #%u wraps cleanly", (unsigned)i);
        char *ptr = NULL;
        uint32_t o = SLAB_RING_INVALID_OFFSET;
        CHECK(slab_ring_alloc_str(slab, str_make(tmp, (size_t)n), &ptr, &o) == ERR_OK);
        CHECK(strcmp(ptr, tmp) == 0);
        slab_ring_release(slab, o);
    }
    CHECK(slab_ring_used(slab) == 0);
    slab_ring_destroy(&slab);
}

static void test_ringbuf_read_spans_wrap(void) {
    RingBuf rb = {0};
    CHECK(ringbuf_init(&rb, 64) == ERR_OK);
    uint8_t fill[48];
    memset(fill, 'X', sizeof(fill));
    CHECK(ringbuf_write(&rb, fill, sizeof(fill)) == ERR_OK);
    ringbuf_consume(&rb, 48);

    uint8_t msg[32];
    for (size_t i = 0; i < sizeof(msg); i++) {
        msg[i] = (uint8_t)('A' + (i % 26u));
    }
    CHECK(ringbuf_write(&rb, msg, sizeof(msg)) == ERR_OK);

    const uint8_t *p1 = NULL;
    const uint8_t *p2 = NULL;
    size_t l1 = 0;
    size_t l2 = 0;
    ringbuf_read_spans(&rb, &p1, &l1, &p2, &l2);
    CHECK(l1 == 16u && l2 == 16u);
    CHECK(memcmp(p1, msg, 16) == 0);
    CHECK(memcmp(p2, msg + 16, 16) == 0);

    ringbuf_consume(&rb, 20);
    ringbuf_read_spans(&rb, &p1, &l1, &p2, &l2);
    CHECK(l1 == 12u && l2 == 0u);
    CHECK(memcmp(p1, msg + 20, 12) == 0);
    ringbuf_destroy(&rb);
}

int main(void) {
    RUN_TEST(test_ringbuf_wrap_and_spans);
    RUN_TEST(test_ringbuf_read_spans_wrap);
    RUN_TEST(test_ringbuf_frame_wrap_and_overflow_guard);
    RUN_TEST(test_slab_ring_fifo_and_out_of_order);
    return test_finish("ringbuf");
}
