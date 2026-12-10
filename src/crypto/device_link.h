#ifndef CLACK_CRYPTO_DEVICE_LINK_H
#define CLACK_CRYPTO_DEVICE_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "crypto/e2ee.h"

// Multi-device E2EE (Part 15). Every device of an account holds the SAME
// identity key pair, so peers, DMs and Sender Keys need no changes. A new
// device gets the identity in one of two ways:
//
//   1. Pairing with a signed-in device (short authentication string):
//        new      -> REQUEST  commitment = H(pk_new)
//        existing -> OFFER    pk_existing
//        new      -> REVEAL   pk_new          (existing checks the commitment)
//      Both sides derive K = BLAKE2b(X25519 || pk_new || pk_existing || link_id)
//      and show 6 digits taken from it. Only when the person confirms that
//      both screens show the same digits does the existing device send
//      PAYLOAD = XChaCha20-Poly1305_K(identity secrets). The commitment
//      stops a relay (the hub) from picking its key after seeing the other's,
//      so a man in the middle shows two different codes.
//
//   2. A recovery-key backup: the identity sealed (Argon2id +
//      XChaCha20-Poly1305) under a random 160-bit recovery key that the
//      person writes down. The hub stores the opaque blob (KEY_BACKUP).
//
// Every buffer holding a secret is wiped by dlink_wipe / on error.

#define DLINK_KEY_BYTES 32u
#define DLINK_SAS_CHARS 8u  // "123 456" + NUL.
// nonce(24) + identity secrets(96) + tag(16).
#define DLINK_PAYLOAD_BYTES (E2EE_NONCE_BYTES + E2EE_IDENTITY_SECRETS_BYTES + E2EE_TAG_BYTES)
// A recovery key: 20 random bytes as base32, shown in 8 groups of 4.
#define DLINK_RECOVERY_RAW_BYTES   20u
#define DLINK_RECOVERY_CANON_CHARS 32u
#define DLINK_RECOVERY_KEY_CHARS   40u  // "XXXX-XXXX-...-XXXX" (39) + NUL.
#define DLINK_BACKUP_BYTES         E2EE_SEALED_IDENTITY_BYTES

typedef struct {
    uint64_t link_id;
    bool is_requester;  // The new device.
    uint8_t my_sk[DLINK_KEY_BYTES];  // SECRET.
    uint8_t my_pk[DLINK_KEY_BYTES];
    uint8_t peer_pk[DLINK_KEY_BYTES];
    bool has_peer_pk;
    uint8_t commitment[DLINK_KEY_BYTES];  // Requester: its own. Responder: received.
    uint8_t session_key[DLINK_KEY_BYTES];  // SECRET, valid once has_session.
    uint32_t sas;  // 0..999999.
    bool has_session;
} DeviceLink;

// New device: fresh key pair; *out_commitment goes in REQUEST.
ErrCode dlink_request_begin(uint64_t link_id, DeviceLink *out, uint8_t out_commitment[DLINK_KEY_BYTES]);
// Signed-in device: answers a REQUEST; *out_pk goes in OFFER.
ErrCode dlink_offer_begin(uint64_t link_id, const uint8_t commitment[DLINK_KEY_BYTES], DeviceLink *out,
                          uint8_t out_pk[DLINK_KEY_BYTES]);
// New device: got OFFER. Derives the session; *out_pk goes in REVEAL.
ErrCode dlink_on_offer(DeviceLink *link, const uint8_t offer_pk[DLINK_KEY_BYTES], uint8_t out_pk[DLINK_KEY_BYTES]);
// Signed-in device: got REVEAL. ERR_AUTH_FAILED when it does not match the commitment.
ErrCode dlink_on_reveal(DeviceLink *link, const uint8_t reveal_pk[DLINK_KEY_BYTES]);
// The digits both people compare ("123 456").
void dlink_sas_format(const DeviceLink *link, char out[DLINK_SAS_CHARS]);
// Signed-in device, after the person confirmed the codes match.
ErrCode dlink_seal_identity(const DeviceLink *link, const E2eeIdentity *id, uint8_t out[DLINK_PAYLOAD_BYTES]);
// New device: opens PAYLOAD into a full identity.
ErrCode dlink_open_identity(const DeviceLink *link, ByteSlice payload, E2eeIdentity *out_id);
void dlink_wipe(DeviceLink *link);

// Recovery keys and backups.
void dlink_recovery_key_generate(char out[DLINK_RECOVERY_KEY_CHARS]);
// Accepts any case, spaces and dashes; writes the 32-char canonical form.
bool dlink_recovery_key_normalize(StrSlice typed, char out[DLINK_RECOVERY_CANON_CHARS + 1]);
ErrCode dlink_backup_seal(const E2eeIdentity *id, StrSlice recovery_key, E2eeKdfCost cost,
                          uint8_t out[DLINK_BACKUP_BYTES]);
// ERR_CRYPTO for a wrong key or a damaged blob.
ErrCode dlink_backup_open(ByteSlice blob, StrSlice recovery_key, E2eeIdentity *out_id);

#endif
