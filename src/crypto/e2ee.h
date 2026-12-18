#ifndef CLACK_CRYPTO_E2EE_H
#define CLACK_CRYPTO_E2EE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/str.h"

#define E2EE_ED25519_PK_BYTES       32u
#define E2EE_ED25519_SK_BYTES       64u
#define E2EE_X25519_PK_BYTES        32u
#define E2EE_X25519_SK_BYTES        32u
#define E2EE_SIG_BYTES              64u
#define E2EE_KEY_BYTES              32u
#define E2EE_NONCE_BYTES            24u
#define E2EE_TAG_BYTES              16u
#define E2EE_SALT_BYTES             16u
#define E2EE_FILE_HEADER_BYTES      ATTACH_FILE_HEADER_BYTES
#define E2EE_FILE_CHUNK_BYTES       65536u
#define E2EE_FILE_CHUNK_ABYTES      17u

#define E2EE_SEALED_IDENTITY_BYTES  (1u + 1u + E2EE_SALT_BYTES + E2EE_NONCE_BYTES + \
                                     E2EE_ED25519_SK_BYTES + E2EE_X25519_SK_BYTES + E2EE_TAG_BYTES)

#define E2EE_AAD_BYTES              43u
#define E2EE_AAD_V2_BYTES           52u

#define E2EE_ENVELOPE_HEADER_BYTES  (1u + 1u + 8u + 8u + E2EE_NONCE_BYTES + E2EE_SIG_BYTES)
#define E2EE_ENVELOPE_OVERHEAD      (E2EE_ENVELOPE_HEADER_BYTES + E2EE_TAG_BYTES)

#define E2EE_ENVELOPE_V2_HEADER_BYTES (1u + 1u + 8u + 8u + 8u + E2EE_NONCE_BYTES + E2EE_SIG_BYTES)
#define E2EE_ENVELOPE_V2_OVERHEAD     (E2EE_ENVELOPE_V2_HEADER_BYTES + E2EE_TAG_BYTES)

#define E2EE_MAX_TEXT_BYTES         8192u
#define E2EE_ATTACHMENT_INNER_MAX   (32u + 24u + 32u + 32u + 8u + 8u + 1u + 2u + 2u + 4u + 1u + \
                                     ATTACH_MAX_NAME_BYTES)
#define E2EE_MAX_INNER_PAYLOAD      (22u + E2EE_MAX_TEXT_BYTES + \
                                     ATTACH_MAX_PER_MESSAGE * E2EE_ATTACHMENT_INNER_MAX)
#define E2EE_MAX_ENVELOPE_BYTES     (E2EE_ENVELOPE_V2_OVERHEAD + E2EE_MAX_INNER_PAYLOAD)

#define E2EE_SAFETY_NUMBER_CHARS    72u
#define E2EE_FINGERPRINT_CHARS      40u

typedef enum {
    E2EE_KDF_INTERACTIVE = 0,
    E2EE_KDF_MIN         = 1,
} E2eeKdfCost;

typedef struct {
    uint8_t ed25519_pk[E2EE_ED25519_PK_BYTES];
    uint8_t x25519_pk[E2EE_X25519_PK_BYTES];
    uint8_t signature[E2EE_SIG_BYTES];
} E2eePublicBundle;

typedef struct {
    E2eePublicBundle pub;
    uint8_t ed25519_sk[E2EE_ED25519_SK_BYTES];
    uint8_t x25519_sk[E2EE_X25519_SK_BYTES];
} E2eeIdentity;

typedef enum {
    E2EE_MSG_POST   = 0,
    E2EE_MSG_EDIT   = 1,
    E2EE_MSG_DELETE = 2,
} E2eeMsgKind;

typedef struct {
    E2eeMsgKind kind;
    uint64_t parent_id;
    bool broadcast_to_channel;
    uint64_t target_message_id;
    StrSlice text;
    const Attachment *attachment;
    const Attachment *extra_attachments;
    uint8_t extra_attachment_count;
} E2eePayloadInput;

typedef struct {
    E2eeMsgKind kind;
    uint64_t parent_id;
    bool broadcast_to_channel;
    uint64_t target_message_id;
    StrSlice text;
    bool has_attachment;
    Attachment attachment;
    uint8_t attachment_count;
    Attachment extra_attachments[ATTACH_MAX_PER_MESSAGE - 1u];
} E2eeDmPayload;

const Attachment *e2ee_payload_attachment(const E2eeDmPayload *p, uint8_t index);

#define E2EE_REPLAY_WINDOW_SIZE 64u
typedef struct {
    uint64_t seen[E2EE_REPLAY_WINDOW_SIZE];
    uint32_t count;
    uint32_t cursor;
} E2eeReplayWindow;

ErrCode e2ee_identity_generate(E2eeIdentity *out_id);
bool    e2ee_bundle_verify(const E2eePublicBundle *bundle);
void    e2ee_identity_wipe(E2eeIdentity *id);

ErrCode e2ee_argon2id_derive(ByteSlice passphrase, const uint8_t salt[E2EE_SALT_BYTES],
                             uint64_t opslimit, size_t memlimit,
                             uint8_t out_key[E2EE_KEY_BYTES]);

ErrCode e2ee_identity_seal(const E2eeIdentity *id, ByteSlice passphrase, E2eeKdfCost cost,
                           uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode e2ee_identity_open(ByteSlice sealed, ByteSlice passphrase, E2eeIdentity *out_id);
#define E2EE_IDENTITY_SECRETS_BYTES (E2EE_ED25519_SK_BYTES + E2EE_X25519_SK_BYTES)
ErrCode e2ee_identity_from_secrets(const uint8_t secrets[E2EE_IDENTITY_SECRETS_BYTES], E2eeIdentity *out_id);

ErrCode e2ee_x25519_shared_secret(const uint8_t my_sk[E2EE_X25519_SK_BYTES],
                                  const uint8_t peer_pk[E2EE_X25519_PK_BYTES],
                                  uint8_t out_shared[E2EE_KEY_BYTES]);

ErrCode e2ee_derive_dm_key(const E2eeIdentity *self_id, uint64_t self_user_id,
                           const E2eePublicBundle *peer_bundle, uint64_t peer_user_id,
                           uint64_t channel_id, uint8_t out_key[E2EE_KEY_BYTES]);

void e2ee_safety_number(uint64_t user_a, const uint8_t ed25519_a[E2EE_ED25519_PK_BYTES],
                        uint64_t user_b, const uint8_t ed25519_b[E2EE_ED25519_PK_BYTES],
                        char out[E2EE_SAFETY_NUMBER_CHARS]);

void e2ee_key_fingerprint(const uint8_t ed25519_pk[E2EE_ED25519_PK_BYTES],
                          char out[E2EE_FINGERPRINT_CHARS]);

void e2ee_aad_build(uint64_t channel_id, uint64_t sender_id, uint64_t message_id,
                    int64_t timestamp_ms, uint8_t out_aad[E2EE_AAD_BYTES]);

ErrCode e2ee_aead_seal(const uint8_t key[E2EE_KEY_BYTES], const uint8_t nonce[E2EE_NONCE_BYTES],
                       ByteSlice aad, ByteSlice plain,
                       uint8_t *out, size_t out_cap, size_t *out_len);

ErrCode e2ee_aead_open(const uint8_t key[E2EE_KEY_BYTES], const uint8_t nonce[E2EE_NONCE_BYTES],
                       ByteSlice aad, ByteSlice cipher,
                       uint8_t *out, size_t out_cap, size_t *out_len);

ErrCode e2ee_dm_payload_encode(StrSlice text, const Attachment *encrypted_att_or_null,
                               uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode e2ee_payload_encode_v2(const E2eePayloadInput *input,
                               uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode e2ee_dm_payload_decode(ByteSlice data, E2eeDmPayload *out_payload);

void e2ee_aad_v2_build(uint64_t channel_id, uint64_t author_id, uint64_t message_id,
                       int64_t timestamp_ms, E2eeMsgKind kind, uint64_t target_message_id,
                       uint8_t out_aad[E2EE_AAD_V2_BYTES]);

ErrCode e2ee_dm_seal(const E2eeIdentity *sender_keys, const uint8_t dm_key[E2EE_KEY_BYTES],
                     uint64_t channel_id, uint64_t sender_id, uint64_t sender_msg_id,
                     int64_t sender_ts_ms, ByteSlice plain_payload,
                     uint8_t *out, size_t out_cap, size_t *out_len);

ErrCode e2ee_dm_seal_v2(const E2eeIdentity *sender_keys, const uint8_t dm_key[E2EE_KEY_BYTES],
                        uint64_t channel_id, uint64_t author_id, uint64_t sender_msg_id,
                        int64_t sender_ts_ms, E2eeMsgKind kind, uint64_t target_message_id,
                        ByteSlice plain_payload, uint8_t *out, size_t out_cap, size_t *out_len);

ErrCode e2ee_dm_open(const E2eePublicBundle *sender_bundle, const uint8_t dm_key[E2EE_KEY_BYTES],
                     uint64_t channel_id, uint64_t sender_id, ByteSlice envelope,
                     uint8_t *out_plain, size_t out_cap, size_t *out_len,
                     uint64_t *out_sender_msg_id, int64_t *out_sender_ts_ms);

ErrCode e2ee_dm_open_v2(const E2eePublicBundle *sender_bundle, const uint8_t dm_key[E2EE_KEY_BYTES],
                        uint64_t channel_id, uint64_t author_id, E2eeMsgKind expected_kind,
                        uint64_t expected_target_id, ByteSlice envelope,
                        uint8_t *out_plain, size_t out_cap, size_t *out_len,
                        uint64_t *out_sender_msg_id, int64_t *out_sender_ts_ms);

bool e2ee_replay_check(E2eeReplayWindow *win, uint64_t sender_msg_id);

#define E2EE_PERSONAL_OVERHEAD (1u + E2EE_NONCE_BYTES + E2EE_TAG_BYTES)

ErrCode e2ee_personal_seal(const E2eeIdentity *self_id, uint64_t user_id, uint64_t sync_version,
                           ByteSlice plain, uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode e2ee_personal_open(const E2eeIdentity *self_id, uint64_t user_id, uint64_t sync_version,
                           ByteSlice sealed, uint8_t *out, size_t out_cap, size_t *out_len);

size_t e2ee_file_encrypted_size(size_t plain_len);

ErrCode e2ee_file_encrypt(ByteSlice plain, uint8_t out_key[E2EE_KEY_BYTES],
                          uint8_t out_header[E2EE_FILE_HEADER_BYTES],
                          uint8_t *out, size_t out_cap, size_t *out_len);

ErrCode e2ee_file_decrypt(ByteSlice cipher, const uint8_t key[E2EE_KEY_BYTES],
                          const uint8_t header[E2EE_FILE_HEADER_BYTES],
                          uint8_t *out, size_t out_cap, size_t *out_len);

#endif
