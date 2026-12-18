#ifndef CLACK_CRYPTO_DOC_KEYS_H
#define CLACK_CRYPTO_DOC_KEYS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "crypto/e2ee.h"

#define DOC_KEY_BYTES          32u
#define DOC_SHARE_SEALED_BYTES (1u + 24u + 4u + 4u + DOC_KEY_BYTES + 16u)
#define DOC_OP_OVERHEAD        (1u + 24u + 64u + 16u)
#define DOC_OP_MAX_PLAIN_BYTES (16384u - DOC_OP_OVERHEAD)
#define DOC_SIDEBAR_OVERHEAD   (1u + 24u + 16u)

typedef struct {
    uint32_t key_id;
    uint32_t epoch;
    uint8_t key[DOC_KEY_BYTES];
} DocKey;

typedef struct {
    uint64_t channel_id;
    uint64_t doc_id;
    uint8_t doc_kind;
    uint64_t author_id;
} DocOpContext;

void doc_key_generate(uint32_t epoch, DocKey *out_key);
void doc_key_wipe(DocKey *key);

ErrCode doc_share_seal(const E2eeIdentity *self, uint64_t self_id, const E2eePublicBundle *recipient,
                       uint64_t recipient_id, uint64_t channel_id, const DocKey *key, uint8_t *out, size_t out_cap,
                       size_t *out_len);
ErrCode doc_share_open(const E2eeIdentity *self, uint64_t self_id, const E2eePublicBundle *sender,
                       uint64_t sender_id, uint64_t channel_id, uint32_t key_id, ByteSlice sealed,
                       DocKey *out_key);

ErrCode doc_op_seal(const E2eeIdentity *author, const DocOpContext *ctx, const DocKey *key, ByteSlice plain,
                    uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode doc_op_open(const E2eePublicBundle *author, const DocOpContext *ctx, const DocKey *key, ByteSlice sealed,
                    uint8_t *out, size_t out_cap, size_t *out_len);

ErrCode doc_sidebar_seal(const E2eeIdentity *self, uint64_t self_id, uint64_t version, ByteSlice plain,
                         uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode doc_sidebar_open(const E2eeIdentity *self, uint64_t self_id, uint64_t version, ByteSlice sealed,
                         uint8_t *out, size_t out_cap, size_t *out_len);

#endif
