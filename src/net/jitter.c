#include "net/jitter.h"

#include <string.h>

// Wrap-safe signed comparison for 32-bit sequence numbers.
static int32_t seq_diff(uint32_t a, uint32_t b) {
    return (int32_t)(a - b);
}

void jitter_init(JitterBuffer *jb) {
    if (jb == NULL) {
        return;
    }
    memset(jb, 0, sizeof(*jb));
    jb->is_priming = true;
    jb->target_delay_ms = JITTER_MIN_DELAY_MS;
}

void jitter_reset(JitterBuffer *jb) {
    jitter_init(jb);
}

static uint32_t jitter_queued_count(const JitterBuffer *jb) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < JITTER_SLOT_COUNT; i++) {
        if (jb->slots[i].is_occupied && seq_diff(jb->slots[i].seq, jb->playout_seq) >= 0) {
            count++;
        }
    }
    return count;
}

static void jitter_record_outcome(JitterBuffer *jb, bool was_present) {
    if (jb->loss_count < JITTER_LOSS_WINDOW) {
        jb->loss_count++;
    } else if (jb->loss_ring[jb->loss_pos] == 0) {
        jb->loss_missing--;
    }
    jb->loss_ring[jb->loss_pos] = was_present ? 1u : 0u;
    if (!was_present) {
        jb->loss_missing++;
    }
    jb->loss_pos = (jb->loss_pos + 1u) % JITTER_LOSS_WINDOW;
}

static void jitter_update_estimate(JitterBuffer *jb, uint32_t timestamp_ms, int64_t now_ms) {
    int64_t transit = now_ms - (int64_t)timestamp_ms;
    if (!jb->has_transit) {
        jb->has_transit = true;
        jb->prev_transit_ms = transit;
        return;
    }
    int64_t delta = transit - jb->prev_transit_ms;
    jb->prev_transit_ms = transit;
    if (delta < 0) {
        delta = -delta;
    }
    // RFC 3550 §A.8 exponential moving average.
    jb->jitter_est_ms += ((double)delta - jb->jitter_est_ms) / 16.0;
    // Target delay = 2 * jitter + 1 frame, clamped to [40, 240] ms.
    double target = jb->jitter_est_ms * 2.0 + (double)JITTER_FRAME_MS;
    if (target < (double)JITTER_MIN_DELAY_MS) {
        target = (double)JITTER_MIN_DELAY_MS;
    } else if (target > (double)JITTER_MAX_DELAY_MS) {
        target = (double)JITTER_MAX_DELAY_MS;
    }
    jb->target_delay_ms = (uint32_t)target;
}

ErrCode jitter_push(JitterBuffer *jb, uint32_t seq, uint32_t timestamp_ms,
                    const uint8_t *data, size_t len, int64_t now_ms) {
    if (jb == NULL || data == NULL || len == 0 || len > JITTER_MAX_PACKET_BYTES) {
        return ERR_INVALID_ARG;
    }
    jb->packets_received++;
    jitter_update_estimate(jb, timestamp_ms, now_ms);

    if (!jb->is_started) {
        jb->is_started = true;
        jb->is_priming = true;
        jb->playout_seq = seq;
        jb->highest_seq = seq;
    } else if (seq_diff(seq, jb->playout_seq) < 0) {
        jb->packets_late++;
        return ERR_OK;  // Arrived after playout already moved past it.
    }

    int32_t ahead = seq_diff(seq, jb->playout_seq);
    if (ahead >= (int32_t)JITTER_SLOT_COUNT) {
        // Huge jump (e.g., long silence or stall): re-anchor playout near seq.
        uint32_t keep = jb->target_delay_ms / JITTER_FRAME_MS;
        if (keep < 1u) {
            keep = 1u;
        }
        if (keep >= JITTER_SLOT_COUNT - 1u) {
            keep = JITTER_SLOT_COUNT - 2u;
        }
        uint32_t new_playout = seq - keep;
        for (uint32_t i = 0; i < JITTER_SLOT_COUNT; i++) {
            if (jb->slots[i].is_occupied && seq_diff(jb->slots[i].seq, new_playout) < 0) {
                jb->slots[i].is_occupied = false;
                jb->packets_dropped_overrun++;
            }
        }
        jb->playout_seq = new_playout;
    }

    if (seq_diff(seq, jb->highest_seq) > 0) {
        jb->highest_seq = seq;
    }

    JitterSlot *slot = &jb->slots[seq % JITTER_SLOT_COUNT];
    if (slot->is_occupied && slot->seq == seq) {
        return ERR_OK;  // Duplicate packet.
    }
    slot->is_occupied = true;
    slot->seq = seq;
    slot->timestamp_ms = timestamp_ms;
    slot->len = (uint16_t)len;
    memcpy(slot->bytes, data, len);
    return ERR_OK;
}

static void jitter_trim_overrun(JitterBuffer *jb) {
    // Keep latency from drifting upwards after bursts: if queued span exceeds
    // target + 4 frames (80 ms), skip the oldest frame(s) smoothly.
    uint32_t target_frames = (jb->target_delay_ms + JITTER_FRAME_MS - 1u) / JITTER_FRAME_MS;
    if (target_frames < 2u) {
        target_frames = 2u;
    }
    uint32_t max_frames = target_frames + 4u;
    if (max_frames >= JITTER_SLOT_COUNT - 1u) {
        max_frames = JITTER_SLOT_COUNT - 2u;
    }
    while (jitter_queued_count(jb) > max_frames) {
        JitterSlot *old = &jb->slots[jb->playout_seq % JITTER_SLOT_COUNT];
        if (old->is_occupied && old->seq == jb->playout_seq) {
            old->is_occupied = false;
        }
        jb->playout_seq++;
        jb->packets_dropped_overrun++;
    }
}

JitterPopResult jitter_pop(JitterBuffer *jb, uint8_t *out_buf, size_t out_cap, size_t *out_len) {
    if (out_len != NULL) {
        *out_len = 0;
    }
    if (jb == NULL || !jb->is_started) {
        return JITTER_POP_EMPTY;
    }

    uint32_t target_frames = (jb->target_delay_ms + JITTER_FRAME_MS - 1u) / JITTER_FRAME_MS;
    if (target_frames < 2u) {
        target_frames = 2u;
    }
    if (jb->is_priming) {
        uint32_t queued = jitter_queued_count(jb);
        int32_t span = seq_diff(jb->highest_seq, jb->playout_seq) + 1;
        if (queued < target_frames && span < (int32_t)target_frames) {
            return JITTER_POP_EMPTY;
        }
        jb->is_priming = false;
    }

    jitter_trim_overrun(jb);

    // If nothing at or ahead of playout_seq exists, we ran dry -> re-prime
    // after emitting one PLC frame if we just lost the tip, or silence if idle.
    if (jitter_queued_count(jb) == 0) {
        if (seq_diff(jb->playout_seq, jb->highest_seq) > 3) {
            jb->is_priming = true;
            return JITTER_POP_EMPTY;
        }
        jb->playout_seq++;
        jb->packets_plc++;
        jitter_record_outcome(jb, false);
        return JITTER_POP_PLC;
    }

    JitterSlot *slot = &jb->slots[jb->playout_seq % JITTER_SLOT_COUNT];
    if (slot->is_occupied && slot->seq == jb->playout_seq) {
        size_t copy_len = slot->len;
        slot->is_occupied = false;
        jb->playout_seq++;
        jitter_record_outcome(jb, true);
        if (out_buf != NULL && copy_len <= out_cap) {
            memcpy(out_buf, slot->bytes, copy_len);
            if (out_len != NULL) {
                *out_len = copy_len;
            }
            return JITTER_POP_FRAME;
        }
        return JITTER_POP_PLC;
    }

    // Expected frame missing while newer frames are buffered -> PLC!
    jb->playout_seq++;
    jb->packets_plc++;
    jitter_record_outcome(jb, false);
    return JITTER_POP_PLC;
}

JitterStats jitter_stats(const JitterBuffer *jb) {
    JitterStats s = {0};
    if (jb == NULL) {
        return s;
    }
    s.jitter_ms = (uint32_t)(jb->jitter_est_ms + 0.5);
    s.target_delay_ms = jb->target_delay_ms;
    s.buffered_frames = jitter_queued_count(jb);
    s.loss_permille = (jb->loss_count > 0) ? (jb->loss_missing * 1000u) / jb->loss_count : 0u;
    s.packets_received = jb->packets_received;
    s.packets_late = jb->packets_late;
    s.packets_plc = jb->packets_plc;
    s.packets_dropped_overrun = jb->packets_dropped_overrun;
    return s;
}
