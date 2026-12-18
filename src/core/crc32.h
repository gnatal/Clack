#ifndef CLACK_CORE_CRC32_H
#define CLACK_CORE_CRC32_H

#include <stddef.h>
#include <stdint.h>

uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len);

uint32_t crc32_compute(const uint8_t *data, size_t len);

#endif
