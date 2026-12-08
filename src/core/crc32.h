#ifndef CLACK_CORE_CRC32_H
#define CLACK_CORE_CRC32_H

#include <stddef.h>
#include <stdint.h>

// Standard IEEE 802.3 CRC-32 (reflected polynomial 0xEDB88320) for append-only
// storage integrity and crash-tail recovery. Non-cryptographic checksum only;
// never use for authentication or tamper resistance.

// Updates a running CRC-32 (pass 0 for the first chunk).
uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len);

// Computes the CRC-32 of a single contiguous buffer.
uint32_t crc32_compute(const uint8_t *data, size_t len);

#endif
