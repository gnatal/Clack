#include "net/jitter.h"

#include <stdlib.h>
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

// ===========================================================================
// Part 19: Multi-Stream Jitter Pool
// ===========================================================================

typedef struct {
    bool is_used;
    uint64_t user_id;
    JitterBuffer jb;
    float audio_level;
    int64_t last_speak_ms;
    bool is_speaking;
} MultiJitterStream;

struct MultiJitterPool {
    MultiJitterStream streams[MULTI_JITTER_MAX_STREAMS];
    uint64_t active_speaker_id;
    int64_t active_speaker_until_ms;
};

static MultiJitterStream *multi_find_stream(MultiJitterPool *pool, uint64_t user_id) {
    if (pool == NULL || user_id == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < MULTI_JITTER_MAX_STREAMS; i++) {
        if (pool->streams[i].is_used && pool->streams[i].user_id == user_id) {
            return &pool->streams[i];
        }
    }
    return NULL;
}

static MultiJitterStream *multi_find_or_alloc(MultiJitterPool *pool, uint64_t user_id) {
    MultiJitterStream *existing = multi_find_stream(pool, user_id);
    if (existing != NULL) {
        return existing;
    }
    for (uint32_t i = 0; i < MULTI_JITTER_MAX_STREAMS; i++) {
        if (!pool->streams[i].is_used) {
            memset(&pool->streams[i], 0, sizeof(pool->streams[i]));
            pool->streams[i].is_used = true;
            pool->streams[i].user_id = user_id;
            jitter_init(&pool->streams[i].jb);
            return &pool->streams[i];
        }
    }
    return NULL;
}

ErrCode multi_jitter_create(MultiJitterPool **out_pool) {
    if (out_pool == NULL) {
        return ERR_INVALID_ARG;
    }
    MultiJitterPool *pool = calloc(1u, sizeof(*pool));
    if (pool == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    *out_pool = pool;
    return ERR_OK;
}

void multi_jitter_destroy(MultiJitterPool **pool) {
    if (pool == NULL || *pool == NULL) {
        return;
    }
    free(*pool);
    *pool = NULL;
}

void multi_jitter_reset(MultiJitterPool *pool) {
    if (pool == NULL) {
        return;
    }
    memset(pool, 0, sizeof(*pool));
}

ErrCode multi_jitter_push(MultiJitterPool *pool, uint64_t user_id, uint32_t seq,
                          uint32_t timestamp_ms, const uint8_t *data, size_t len, int64_t now_ms) {
    if (pool == NULL || user_id == 0) {
        return ERR_INVALID_ARG;
    }
    MultiJitterStream *s = multi_find_or_alloc(pool, user_id);
    if (s == NULL) {
        return ERR_LIMIT_REACHED;
    }
    return jitter_push(&s->jb, seq, timestamp_ms, data, len, now_ms);
}

JitterPopResult multi_jitter_pop(MultiJitterPool *pool, uint64_t user_id, uint8_t *out_buf,
                                 size_t out_cap, size_t *out_len) {
    if (out_len != NULL) {
        *out_len = 0;
    }
    MultiJitterStream *s = multi_find_stream(pool, user_id);
    if (s == NULL) {
        return JITTER_POP_EMPTY;
    }
    return jitter_pop(&s->jb, out_buf, out_cap, out_len);
}

void multi_jitter_remove(MultiJitterPool *pool, uint64_t user_id) {
    if (pool == NULL || user_id == 0) {
        return;
    }
    for (uint32_t i = 0; i < MULTI_JITTER_MAX_STREAMS; i++) {
        if (pool->streams[i].is_used && pool->streams[i].user_id == user_id) {
            memset(&pool->streams[i], 0, sizeof(pool->streams[i]));
            break;
        }
    }
    if (pool->active_speaker_id == user_id) {
        pool->active_speaker_id = 0;
        pool->active_speaker_until_ms = 0;
    }
}

void multi_jitter_set_level(MultiJitterPool *pool, uint64_t user_id, float rms_level,
                            int64_t now_ms) {
    if (pool == NULL || user_id == 0) {
        return;
    }
    MultiJitterStream *s = multi_find_or_alloc(pool, user_id);
    if (s == NULL) {
        return;
    }
    s->audio_level = (rms_level < 0.0f) ? 0.0f : (rms_level > 1.0f ? 1.0f : rms_level);
    if (s->audio_level >= MULTI_JITTER_SPEAK_THRESHOLD) {
        s->is_speaking = true;
        s->last_speak_ms = now_ms;
    } else if (now_ms - s->last_speak_ms >= MULTI_JITTER_SPEAK_HOLD_MS) {
        s->is_speaking = false;
    }
}

uint64_t multi_jitter_active_speaker(MultiJitterPool *pool, int64_t now_ms) {
    if (pool == NULL) {
        return 0;
    }
    uint64_t loudest_id = 0;
    float loudest_level = MULTI_JITTER_SPEAK_THRESHOLD;
    for (uint32_t i = 0; i < MULTI_JITTER_MAX_STREAMS; i++) {
        MultiJitterStream *s = &pool->streams[i];
        if (!s->is_used) {
            continue;
        }
        if (s->is_speaking && now_ms - s->last_speak_ms >= MULTI_JITTER_SPEAK_HOLD_MS) {
            s->is_speaking = false;
        }
        if (s->is_speaking && s->audio_level >= loudest_level) {
            loudest_level = s->audio_level;
            loudest_id = s->user_id;
        }
    }
    if (loudest_id != 0) {
        if (pool->active_speaker_id == 0 || pool->active_speaker_id == loudest_id ||
            now_ms >= pool->active_speaker_until_ms) {
            pool->active_speaker_id = loudest_id;
            pool->active_speaker_until_ms = now_ms + MULTI_JITTER_SPEAK_HOLD_MS;
        }
        return pool->active_speaker_id;
    }
    if (pool->active_speaker_id != 0 && now_ms < pool->active_speaker_until_ms) {
        return pool->active_speaker_id;
    }
    pool->active_speaker_id = 0;
    return 0;
}

uint32_t multi_jitter_stream_count(const MultiJitterPool *pool) {
    if (pool == NULL) {
        return 0;
    }
    uint32_t count = 0;
    for (uint32_t i = 0; i < MULTI_JITTER_MAX_STREAMS; i++) {
        if (pool->streams[i].is_used) {
            count++;
        }
    }
    return count;
}

uint64_t multi_jitter_stream_user_id(const MultiJitterPool *pool, uint32_t index) {
    if (pool == NULL) {
        return 0;
    }
    uint32_t seen = 0;
    for (uint32_t i = 0; i < MULTI_JITTER_MAX_STREAMS; i++) {
        if (pool->streams[i].is_used) {
            if (seen == index) {
                return pool->streams[i].user_id;
            }
            seen++;
        }
    }
    return 0;
}

bool multi_jitter_stream_stats(const MultiJitterPool *pool, uint64_t user_id,
                               JitterStats *out_stats) {
    if (pool == NULL || user_id == 0 || out_stats == NULL) {
        return false;
    }
    for (uint32_t i = 0; i < MULTI_JITTER_MAX_STREAMS; i++) {
        if (pool->streams[i].is_used && pool->streams[i].user_id == user_id) {
            *out_stats = jitter_stats(&pool->streams[i].jb);
            return true;
        }
    }
    return false;
}
