// Part 7 Benchmarks & ASan Stress Tests:
//   1. Binary frame serialization/deserialization throughput (target: > 1,000,000 frames/sec
//      single-threaded in Release builds).
//   2. 10,000 rapid channel switches + 50,000 incoming messages through MessageWindow,
//      SlabRing, and RingBuf under AddressSanitizer/UBSan with sub-ms switching and
//      bounded (< 15 MB) memory footprint.

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "core/ringbuf.h"
#include "core/slab_ring.h"
#include "net/protocol.h"
#include "test_util.h"
#include "ui/message_window.h"

static int64_t now_ns(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

static void test_benchmark_wire_framing_throughput(void) {
    RingBuf rb = {0};
    CHECK(ringbuf_init(&rb, 64u * 1024u) == ERR_OK);

    Packet in = {0};
    in.type = PACKET_MESSAGE;
    in.data.message.message_id = 123456789ull;
    in.data.message.channel_id = 42ull;
    in.data.message.author_id = 7ull;
    in.data.message.sent_at_ms = 1765000000000LL;
    in.data.message.text = str_from_cstr("Sub-millisecond binary wire framing benchmark!");

    uint8_t body_buf[256];
    uint8_t raw_hdr[PROTO_FRAME_HEADER_BYTES];
    uint8_t wrap_scratch[512];

    // Use a smaller iteration count under ASan/Debug so ctest stays fast;
    // Release runs the full 1,000,000 frames to measure true throughput.
#if defined(__OPTIMIZE__)
    const uint32_t iterations = 1000000u;
#else
    const uint32_t iterations = 100000u;
#endif

    int64_t t0 = now_ns();
    for (uint32_t i = 0; i < iterations; i++) {
        in.data.message.message_id = (uint64_t)i + 1u;
        size_t body_len = 0;
        CHECK(proto_packet_encode(&in, body_buf, sizeof(body_buf), &body_len) == ERR_OK);
        ProtoFrameHeader hdr = proto_packet_frame_header(&in, body_len, PROTO_FLAG_E2EE);
        CHECK(proto_frame_encode_header(&hdr, raw_hdr) == ERR_OK);
        CHECK(ringbuf_write(&rb, raw_hdr, sizeof(raw_hdr)) == ERR_OK);
        CHECK(ringbuf_write(&rb, body_buf, body_len) == ERR_OK);

        ProtoFrameHeader decoded_hdr = {0};
        ByteSlice payload = {0};
        bool ready = false;
        CHECK(proto_ringbuf_read_frame(&rb, &decoded_hdr, wrap_scratch, sizeof(wrap_scratch),
                                       &payload, &ready) == ERR_OK);
        CHECK(ready && decoded_hdr.message_id == (uint64_t)i + 1u);

        Packet out = {0};
        CHECK(proto_packet_decode(payload, PROTO_DIR_TO_CLIENT, &out) == ERR_OK);
        CHECK(out.data.message.message_id == (uint64_t)i + 1u);
    }
    int64_t elapsed_ns = now_ns() - t0;
    double secs = (double)elapsed_ns / 1e9;
    double fps = (secs > 0.0) ? ((double)iterations / secs) : 0.0;
    fprintf(stderr, "    wire framing throughput: %.0f frames/sec (%u frames in %.2f ms)\n",
            fps, (unsigned)iterations, secs * 1000.0);
#if defined(__OPTIMIZE__)
    CHECK(fps >= 1000000.0);
#else
    CHECK(fps > 10000.0);
#endif
    ringbuf_destroy(&rb);
}

static void test_stress_10k_switches_and_50k_messages(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    SlabRing *slab = NULL;
    CHECK(slab_ring_create(256u * 1024u, &slab) == ERR_OK);

    // 1. 10,000 rapid channel switches (target: sub-millisecond per switch).
    int64_t sw_start = now_ns();
    for (uint64_t ch = 1; ch <= 10000u; ch++) {
        mw_reset(&w, (ch % 20u) + 1u);
        ChatMessageInput m = {
            .id = ch,
            .author_id = 1,
            .author = str_from_cstr("alice"),
            .body = str_from_cstr("channel switch probe message"),
            .sent_at_ms = (int64_t)ch * 1000LL,
        };
        CHECK(mw_insert(&w, &m, MW_TRIM_OLDEST) == MW_INSERTED);
    }
    double sw_ms = (double)(now_ns() - sw_start) / 1e6;
    double avg_sw_us = (sw_ms * 1000.0) / 10000.0;
    fprintf(stderr, "    10,000 channel switches: %.2f ms total (%.3f us/switch)\n", sw_ms, avg_sw_us);
    CHECK(avg_sw_us < 1000.0);  // Sub-millisecond switching.

    // 2. 50,000 incoming messages + periodic optimistic sends + ACK reconciliation.
    mw_reset(&w, 1u);
    uint64_t next_nonce = 1u;
    int64_t msg_start = now_ns();
    for (uint64_t id = 1; id <= 50000u; id++) {
        char raw[96];
        int n = snprintf(raw, sizeof(raw), "Incoming high-throughput message #%llu in arena",
                         (unsigned long long)id);
        CHECK(n > 0);

        // Route every message through the zero-malloc SlabRing first.
        char *slab_ptr = NULL;
        uint32_t slab_off = SLAB_RING_INVALID_OFFSET;
        CHECK(slab_ring_alloc_str(slab, str_make(raw, (size_t)n), &slab_ptr, &slab_off) == ERR_OK);

        ChatMessageInput m = {
            .id = id,
            .author_id = (id % 5u) + 1u,
            .author = str_from_cstr("alice"),
            .body = str_make(slab_ptr, (size_t)n),
            .sent_at_ms = 1765000000000LL + (int64_t)id,
        };
        if ((id % 100u) == 0u) {
            uint64_t nonce = next_nonce++;
            CHECK(mw_insert_pending(&w, nonce, &m) == MW_INSERTED);
            CHECK(mw_reconcile_ack(&w, nonce, id, m.sent_at_ms));
            // Server broadcast echo must deduplicate cleanly.
            CHECK(mw_insert(&w, &m, MW_TRIM_OLDEST) == MW_DUPLICATE);
        } else {
            CHECK(mw_insert(&w, &m, MW_TRIM_OLDEST) == MW_INSERTED);
        }
        slab_ring_release(slab, slab_off);
    }
    double msg_ms = (double)(now_ns() - msg_start) / 1e6;
    size_t arena_bytes = w.arenas[0].capacity + w.arenas[1].capacity;
    fprintf(stderr, "    50,000 messages processed in %.2f ms; window arenas = %.2f KiB (count=%zu)\n",
            msg_ms, (double)arena_bytes / 1024.0, w.count);
    CHECK(w.count <= MW_CAPACITY);
    CHECK(mw_last_id(&w) == 50000u);
    CHECK(slab_ring_used(slab) == 0);
    // Growable arenas stay tiny (~128 KiB), far below the 15 MB client budget.
    CHECK(arena_bytes < 1024u * 1024u);

    // Verify last message slice integrity.
    int64_t last_idx = mw_find(&w, 50000u);
    CHECK(last_idx >= 0);
    CHECK(str_equals(mw_msg_body(&w, &w.items[last_idx]),
                     str_from_cstr("Incoming high-throughput message #50000 in arena")));

    slab_ring_destroy(&slab);
    mw_destroy(&w);
}

int main(void) {
    RUN_TEST(test_benchmark_wire_framing_throughput);
    RUN_TEST(test_stress_10k_switches_and_50k_messages);
    return test_finish("bench_part7");
}
