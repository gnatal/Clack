#ifndef CLACK_NET_JITTER_H
#define CLACK_NET_JITTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

// Adaptive jitter buffer for fixed-duration (20 ms) Opus audio frames.
// Pure C11 with zero per-packet heap allocation: safe to run on a real-time
// audio/network thread and unit-test headlessly under simulated packet loss
// and jitter.
//
// Behaviour under degradation:
//   * Reorders out-of-order packets by monotonic audio sequence number.
//   * Tracks RFC 3550 interarrival jitter and adapts target playout depth
//     between JITTER_MIN_DELAY_MS (40 ms) and JITTER_MAX_DELAY_MS (240 ms).
//   * Emits JITTER_POP_PLC when the next expected frame is missing so the
//     Opus decoder synthesizes smooth Packet Loss Concealment audio.
//   * Drops excess queued frames when depth drifts above target + headroom so
//     latency stays bounded even after severe network stalls.

#define JITTER_FRAME_MS        20u
#define JITTER_SLOT_COUNT      32u   // 640 ms ring capacity.
#define JITTER_MAX_PACKET_BYTES 512u
#define JITTER_MIN_DELAY_MS    40u
#define JITTER_MAX_DELAY_MS    240u
#define JITTER_LOSS_WINDOW     100u

typedef enum {
    JITTER_POP_EMPTY,  // Still priming / no audio received yet: output silence.
    JITTER_POP_FRAME,  // Valid Opus frame copied to out_buf.
    JITTER_POP_PLC,    // Expected frame missing: invoke Opus PLC.
} JitterPopResult;

typedef struct {
    bool is_occupied;
    uint32_t seq;
    uint32_t timestamp_ms;
    uint16_t len;
    uint8_t bytes[JITTER_MAX_PACKET_BYTES];
} JitterSlot;

typedef struct {
    uint32_t jitter_ms;       // Smoothed RFC 3550 interarrival jitter (ms).
    uint32_t target_delay_ms; // Current adaptive playout target (ms).
    uint32_t buffered_frames; // Frames currently queued >= playout_seq.
    uint32_t loss_permille;   // Recent packet loss in 0..1000 (100 = 10.0%).
    uint64_t packets_received;
    uint64_t packets_late;
    uint64_t packets_plc;
    uint64_t packets_dropped_overrun;
} JitterStats;

typedef struct {
    JitterSlot slots[JITTER_SLOT_COUNT];
    bool is_started;
    bool is_priming;
    uint32_t playout_seq;
    uint32_t highest_seq;
    // RFC 3550 jitter tracking.
    bool has_transit;
    int64_t prev_transit_ms;
    double jitter_est_ms;
    uint32_t target_delay_ms;
    // Sliding loss window: 1 = received, 0 = missing (PLC).
    uint8_t loss_ring[JITTER_LOSS_WINDOW];
    uint32_t loss_pos;
    uint32_t loss_count;
    uint32_t loss_missing;
    // Counters.
    uint64_t packets_received;
    uint64_t packets_late;
    uint64_t packets_plc;
    uint64_t packets_dropped_overrun;
} JitterBuffer;

void jitter_init(JitterBuffer *jb);
void jitter_reset(JitterBuffer *jb);

// Inserts one received Opus frame. `now_ms` is a monotonic clock in ms.
// Late or duplicate frames are counted and safely ignored.
ErrCode jitter_push(JitterBuffer *jb, uint32_t seq, uint32_t timestamp_ms,
                    const uint8_t *data, size_t len, int64_t now_ms);

// Pops the next 20 ms playout frame. Call once every 20 ms on the audio clock.
JitterPopResult jitter_pop(JitterBuffer *jb, uint8_t *out_buf, size_t out_cap, size_t *out_len);

JitterStats jitter_stats(const JitterBuffer *jb);

// ===========================================================================
// Part 19: Multi-Stream Jitter Pool (Group Huddles)
// ===========================================================================
// Manages up to MULTI_JITTER_MAX_STREAMS independent per-participant jitter
// buffers plus active-speaker tracking with hold hysteresis.

#define MULTI_JITTER_MAX_STREAMS      16u
#define MULTI_JITTER_SPEAK_THRESHOLD  0.015f
#define MULTI_JITTER_SPEAK_HOLD_MS    600

typedef struct MultiJitterPool MultiJitterPool;

ErrCode multi_jitter_create(MultiJitterPool **out_pool);
void multi_jitter_destroy(MultiJitterPool **pool);
void multi_jitter_reset(MultiJitterPool *pool);

ErrCode multi_jitter_push(MultiJitterPool *pool, uint64_t user_id, uint32_t seq,
                          uint32_t timestamp_ms, const uint8_t *data, size_t len, int64_t now_ms);
JitterPopResult multi_jitter_pop(MultiJitterPool *pool, uint64_t user_id, uint8_t *out_buf,
                                 size_t out_cap, size_t *out_len);
void multi_jitter_remove(MultiJitterPool *pool, uint64_t user_id);

void multi_jitter_set_level(MultiJitterPool *pool, uint64_t user_id, float rms_level,
                            int64_t now_ms);
uint64_t multi_jitter_active_speaker(MultiJitterPool *pool, int64_t now_ms);
uint32_t multi_jitter_stream_count(const MultiJitterPool *pool);
uint64_t multi_jitter_stream_user_id(const MultiJitterPool *pool, uint32_t index);
bool multi_jitter_stream_stats(const MultiJitterPool *pool, uint64_t user_id,
                               JitterStats *out_stats);

#endif
