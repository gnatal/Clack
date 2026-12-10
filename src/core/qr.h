#ifndef CLACK_CORE_QR_H
#define CLACK_CORE_QR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// A small QR Code encoder (ISO/IEC 18004): byte mode, error correction
// level M, versions 1..10 (up to 213 bytes), automatic mask choice. Enough
// for an otpauth:// provisioning URI (Part 15 2FA setup). No allocation.

#define QR_MAX_VERSION 10u
#define QR_MAX_SIZE    (17u + 4u * QR_MAX_VERSION)  // 57 modules.
#define QR_MAX_BYTES   213u                          // Byte-mode capacity of 10-M.

typedef struct {
    uint32_t version;  // 1..QR_MAX_VERSION.
    uint32_t size;     // 17 + 4 * version modules per side.
    uint32_t mask;     // 0..7, the one with the lowest penalty.
    uint8_t modules[QR_MAX_SIZE * QR_MAX_SIZE];  // 1 = dark, row-major.
} QrCode;

// Smallest version that fits; ERR_FRAME_TOO_LARGE above QR_MAX_BYTES.
ErrCode qr_encode_bytes(ByteSlice data, QrCode *out);
// Dark module at column x, row y? (false outside the symbol).
bool qr_is_dark(const QrCode *qr, uint32_t x, uint32_t y);

#endif
