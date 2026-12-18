#ifndef CLACK_CORE_ATTACHMENT_H
#define CLACK_CORE_ATTACHMENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

#define ATTACH_SHA256_BYTES   32u
#define ATTACH_HEX_CHARS      (ATTACH_SHA256_BYTES * 2u)
#define ATTACH_MAX_BYTES      (25u * 1024u * 1024u)
#define ATTACH_MAX_NAME_BYTES 128u
#define ATTACH_MAX_PER_MESSAGE 10u
#define ATTACH_MAX_DIMENSION  16384u
#define ATTACH_MAX_DURATION_MS (24u * 60u * 60u * 1000u)
#define ATTACH_FILE_KEY_BYTES    32u
#define ATTACH_FILE_HEADER_BYTES 24u

typedef enum {
    ATTACH_KIND_FILE  = 0,
    ATTACH_KIND_IMAGE = 1,
    ATTACH_KIND_AUDIO = 2,
    ATTACH_KIND_VIDEO = 3,
} AttachKind;

typedef struct {
    bool is_encrypted;
    uint8_t cipher_sha256[ATTACH_SHA256_BYTES];
    uint64_t cipher_size;
    uint8_t file_key[ATTACH_FILE_KEY_BYTES];
    uint8_t file_header[ATTACH_FILE_HEADER_BYTES];
} AttachmentCrypto;

typedef struct {
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;
    AttachKind kind;
    uint16_t width;
    uint16_t height;
    uint32_t duration_ms;
    uint8_t name_len;
    char name[ATTACH_MAX_NAME_BYTES + 1];
    AttachmentCrypto e2ee;
} Attachment;

bool attach_kind_is_valid(uint8_t value);

bool attachment_name_is_valid(StrSlice name);
bool attachment_is_valid(const Attachment *att);

void attachment_set_name_from_path(Attachment *att, StrSlice path);
bool attachment_set_name(Attachment *att, StrSlice name);
StrSlice attachment_name(const Attachment *att);

void attachment_hex(const uint8_t sha256[ATTACH_SHA256_BYTES], char out[ATTACH_HEX_CHARS + 1]);
bool attachment_sha_equal(const uint8_t a[ATTACH_SHA256_BYTES], const uint8_t b[ATTACH_SHA256_BYTES]);

#endif
