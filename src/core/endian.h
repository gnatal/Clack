#ifndef CLACK_CORE_ENDIAN_H
#define CLACK_CORE_ENDIAN_H

#include <stdint.h>

// Alignment-safe, endian-explicit byte readers and writers (little-endian).
// Never casts raw network buffers to multi-byte integer or struct pointers,
// avoiding undefined behavior on strict-alignment architectures.

static inline uint16_t clack_read_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8u));
}

static inline uint32_t clack_read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8u) | ((uint32_t)p[2] << 16u) |
           ((uint32_t)p[3] << 24u);
}

static inline uint64_t clack_read_u64_le(const uint8_t *p) {
    return (uint64_t)p[0] | ((uint64_t)p[1] << 8u) | ((uint64_t)p[2] << 16u) |
           ((uint64_t)p[3] << 24u) | ((uint64_t)p[4] << 32u) | ((uint64_t)p[5] << 40u) |
           ((uint64_t)p[6] << 48u) | ((uint64_t)p[7] << 56u);
}

static inline void clack_write_u16_le(uint8_t *out, uint16_t v) {
    out[0] = (uint8_t)(v & 0xFFu);
    out[1] = (uint8_t)((v >> 8u) & 0xFFu);
}

static inline void clack_write_u32_le(uint8_t *out, uint32_t v) {
    out[0] = (uint8_t)(v & 0xFFu);
    out[1] = (uint8_t)((v >> 8u) & 0xFFu);
    out[2] = (uint8_t)((v >> 16u) & 0xFFu);
    out[3] = (uint8_t)((v >> 24u) & 0xFFu);
}

static inline void clack_write_u64_le(uint8_t *out, uint64_t v) {
    out[0] = (uint8_t)(v & 0xFFu);
    out[1] = (uint8_t)((v >> 8u) & 0xFFu);
    out[2] = (uint8_t)((v >> 16u) & 0xFFu);
    out[3] = (uint8_t)((v >> 24u) & 0xFFu);
    out[4] = (uint8_t)((v >> 32u) & 0xFFu);
    out[5] = (uint8_t)((v >> 40u) & 0xFFu);
    out[6] = (uint8_t)((v >> 48u) & 0xFFu);
    out[7] = (uint8_t)((v >> 56u) & 0xFFu);
}

#endif
