#ifndef CLACK_CORE_QR_H
#define CLACK_CORE_QR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define QR_MAX_VERSION 10u
#define QR_MAX_SIZE    (17u + 4u * QR_MAX_VERSION)
#define QR_MAX_BYTES   213u

typedef struct {
    uint32_t version;
    uint32_t size;
    uint32_t mask;
    uint8_t modules[QR_MAX_SIZE * QR_MAX_SIZE];
} QrCode;

ErrCode qr_encode_bytes(ByteSlice data, QrCode *out);
bool qr_is_dark(const QrCode *qr, uint32_t x, uint32_t y);

#endif
