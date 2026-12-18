#ifndef CLACK_CRYPTO_DEVICE_LINK_H
#define CLACK_CRYPTO_DEVICE_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "crypto/e2ee.h"

#define DLINK_KEY_BYTES 32u
#define DLINK_SAS_CHARS 8u
#define DLINK_PAYLOAD_BYTES (E2EE_NONCE_BYTES + E2EE_IDENTITY_SECRETS_BYTES + E2EE_TAG_BYTES)
#define DLINK_RECOVERY_RAW_BYTES   20u
#define DLINK_RECOVERY_CANON_CHARS 32u
#define DLINK_RECOVERY_KEY_CHARS   40u
#define DLINK_BACKUP_BYTES         E2EE_SEALED_IDENTITY_BYTES

typedef struct {
    uint64_t link_id;
    bool is_requester;
    uint8_t my_sk[DLINK_KEY_BYTES];
    uint8_t my_pk[DLINK_KEY_BYTES];
    uint8_t peer_pk[DLINK_KEY_BYTES];
    bool has_peer_pk;
    uint8_t commitment[DLINK_KEY_BYTES];
    uint8_t session_key[DLINK_KEY_BYTES];
    uint32_t sas;
    bool has_session;
} DeviceLink;

ErrCode dlink_request_begin(uint64_t link_id, DeviceLink *out, uint8_t out_commitment[DLINK_KEY_BYTES]);
ErrCode dlink_offer_begin(uint64_t link_id, const uint8_t commitment[DLINK_KEY_BYTES], DeviceLink *out,
                          uint8_t out_pk[DLINK_KEY_BYTES]);
ErrCode dlink_on_offer(DeviceLink *link, const uint8_t offer_pk[DLINK_KEY_BYTES], uint8_t out_pk[DLINK_KEY_BYTES]);
ErrCode dlink_on_reveal(DeviceLink *link, const uint8_t reveal_pk[DLINK_KEY_BYTES]);
void dlink_sas_format(const DeviceLink *link, char out[DLINK_SAS_CHARS]);
ErrCode dlink_seal_identity(const DeviceLink *link, const E2eeIdentity *id, uint8_t out[DLINK_PAYLOAD_BYTES]);
ErrCode dlink_open_identity(const DeviceLink *link, ByteSlice payload, E2eeIdentity *out_id);
void dlink_wipe(DeviceLink *link);

void dlink_recovery_key_generate(char out[DLINK_RECOVERY_KEY_CHARS]);
bool dlink_recovery_key_normalize(StrSlice typed, char out[DLINK_RECOVERY_CANON_CHARS + 1]);
ErrCode dlink_backup_seal(const E2eeIdentity *id, StrSlice recovery_key, E2eeKdfCost cost,
                          uint8_t out[DLINK_BACKUP_BYTES]);
ErrCode dlink_backup_open(ByteSlice blob, StrSlice recovery_key, E2eeIdentity *out_id);

#endif
