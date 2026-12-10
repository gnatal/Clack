#include "crypto/device_link.h"

#include <sodium.h>
#include <string.h>

#include "crypto/crypto.h"
#include "crypto/totp.h"

static const char DLINK_COMMIT_DOMAIN[] = "clack-link-commit-v1";
static const char DLINK_SESSION_DOMAIN[] = "clack-link-session-v1";
static const char DLINK_PAYLOAD_DOMAIN[] = "clack-link-payload-v1";

static void dlink_put_u64_be(uint8_t out[8], uint64_t value) {
    for (size_t i = 0; i < 8u; i++) {
        out[i] = (uint8_t)(value >> (56u - 8u * i));
    }
}

static void dlink_commit(const uint8_t pk[DLINK_KEY_BYTES], uint8_t out[DLINK_KEY_BYTES]) {
    crypto_generichash_state st;
    crypto_generichash_init(&st, NULL, 0, DLINK_KEY_BYTES);
    crypto_generichash_update(&st, (const uint8_t *)DLINK_COMMIT_DOMAIN, sizeof(DLINK_COMMIT_DOMAIN) - 1u);
    crypto_generichash_update(&st, pk, DLINK_KEY_BYTES);
    crypto_generichash_final(&st, out, DLINK_KEY_BYTES);
}

static void dlink_keypair(DeviceLink *link) {
    crypto_random_bytes(link->my_sk, DLINK_KEY_BYTES);
    crypto_scalarmult_curve25519_base(link->my_pk, link->my_sk);
}

// K and the SAS both come from one transcript hash, so the digits commit to
// exactly the keys that will protect the payload.
static ErrCode dlink_derive(DeviceLink *link) {
    uint8_t shared[DLINK_KEY_BYTES];
    ErrCode err = e2ee_x25519_shared_secret(link->my_sk, link->peer_pk, shared);
    if (err != ERR_OK) {
        return err;
    }
    const uint8_t *pk_new = link->is_requester ? link->my_pk : link->peer_pk;
    const uint8_t *pk_existing = link->is_requester ? link->peer_pk : link->my_pk;
    uint8_t id_be[8];
    dlink_put_u64_be(id_be, link->link_id);
    uint8_t out[64];
    crypto_generichash_state st;
    crypto_generichash_init(&st, NULL, 0, sizeof(out));
    crypto_generichash_update(&st, (const uint8_t *)DLINK_SESSION_DOMAIN, sizeof(DLINK_SESSION_DOMAIN) - 1u);
    crypto_generichash_update(&st, shared, sizeof(shared));
    crypto_generichash_update(&st, pk_new, DLINK_KEY_BYTES);
    crypto_generichash_update(&st, pk_existing, DLINK_KEY_BYTES);
    crypto_generichash_update(&st, id_be, sizeof(id_be));
    crypto_generichash_final(&st, out, sizeof(out));
    memcpy(link->session_key, out, DLINK_KEY_BYTES);
    uint32_t raw = ((uint32_t)out[32] << 24) | ((uint32_t)out[33] << 16) | ((uint32_t)out[34] << 8) | out[35];
    link->sas = raw % 1000000u;
    link->has_session = true;
    crypto_wipe(shared, sizeof(shared));
    crypto_wipe(out, sizeof(out));
    return ERR_OK;
}

ErrCode dlink_request_begin(uint64_t link_id, DeviceLink *out, uint8_t out_commitment[DLINK_KEY_BYTES]) {
    if (out == NULL || out_commitment == NULL || link_id == 0) {
        return ERR_INVALID_ARG;
    }
    DeviceLink link = {0};
    link.link_id = link_id;
    link.is_requester = true;
    dlink_keypair(&link);
    dlink_commit(link.my_pk, link.commitment);
    memcpy(out_commitment, link.commitment, DLINK_KEY_BYTES);
    *out = link;
    crypto_wipe(&link, sizeof(link));
    return ERR_OK;
}

ErrCode dlink_offer_begin(uint64_t link_id, const uint8_t commitment[DLINK_KEY_BYTES], DeviceLink *out,
                          uint8_t out_pk[DLINK_KEY_BYTES]) {
    if (out == NULL || commitment == NULL || out_pk == NULL || link_id == 0) {
        return ERR_INVALID_ARG;
    }
    DeviceLink link = {0};
    link.link_id = link_id;
    link.is_requester = false;
    dlink_keypair(&link);
    memcpy(link.commitment, commitment, DLINK_KEY_BYTES);
    memcpy(out_pk, link.my_pk, DLINK_KEY_BYTES);
    *out = link;
    crypto_wipe(&link, sizeof(link));
    return ERR_OK;
}

ErrCode dlink_on_offer(DeviceLink *link, const uint8_t offer_pk[DLINK_KEY_BYTES], uint8_t out_pk[DLINK_KEY_BYTES]) {
    if (link == NULL || offer_pk == NULL || out_pk == NULL || !link->is_requester || link->has_peer_pk) {
        return ERR_INVALID_ARG;
    }
    memcpy(link->peer_pk, offer_pk, DLINK_KEY_BYTES);
    link->has_peer_pk = true;
    ErrCode err = dlink_derive(link);
    if (err == ERR_OK) {
        memcpy(out_pk, link->my_pk, DLINK_KEY_BYTES);
    }
    return err;
}

ErrCode dlink_on_reveal(DeviceLink *link, const uint8_t reveal_pk[DLINK_KEY_BYTES]) {
    if (link == NULL || reveal_pk == NULL || link->is_requester || link->has_peer_pk) {
        return ERR_INVALID_ARG;
    }
    uint8_t expected[DLINK_KEY_BYTES];
    dlink_commit(reveal_pk, expected);
    bool is_match = crypto_bytes_equal(expected, link->commitment, DLINK_KEY_BYTES);
    if (!is_match) {
        return ERR_AUTH_FAILED;
    }
    memcpy(link->peer_pk, reveal_pk, DLINK_KEY_BYTES);
    link->has_peer_pk = true;
    return dlink_derive(link);
}

void dlink_sas_format(const DeviceLink *link, char out[DLINK_SAS_CHARS]) {
    uint32_t value = (link != NULL && link->has_session) ? link->sas : 0u;
    uint32_t divisor = 100000u;
    size_t pos = 0;
    for (uint32_t i = 0; i < 6u; i++) {
        if (i == 3u) {
            out[pos++] = ' ';
        }
        out[pos++] = (char)('0' + (value / divisor) % 10u);
        divisor /= 10u;
    }
    out[pos] = '\0';
}

static void dlink_payload_aad(uint64_t link_id, uint8_t out[sizeof(DLINK_PAYLOAD_DOMAIN) - 1u + 8u]) {
    memcpy(out, DLINK_PAYLOAD_DOMAIN, sizeof(DLINK_PAYLOAD_DOMAIN) - 1u);
    dlink_put_u64_be(out + sizeof(DLINK_PAYLOAD_DOMAIN) - 1u, link_id);
}

ErrCode dlink_seal_identity(const DeviceLink *link, const E2eeIdentity *id, uint8_t out[DLINK_PAYLOAD_BYTES]) {
    if (link == NULL || id == NULL || out == NULL || !link->has_session || link->is_requester) {
        return ERR_INVALID_ARG;
    }
    uint8_t secrets[E2EE_IDENTITY_SECRETS_BYTES];
    memcpy(secrets, id->ed25519_sk, E2EE_ED25519_SK_BYTES);
    memcpy(secrets + E2EE_ED25519_SK_BYTES, id->x25519_sk, E2EE_X25519_SK_BYTES);
    uint8_t aad[sizeof(DLINK_PAYLOAD_DOMAIN) - 1u + 8u];
    dlink_payload_aad(link->link_id, aad);
    crypto_random_bytes(out, E2EE_NONCE_BYTES);
    size_t written = 0;
    ErrCode err = e2ee_aead_seal(link->session_key, out, bytes_make(aad, sizeof(aad)),
                                 bytes_make(secrets, sizeof(secrets)), out + E2EE_NONCE_BYTES,
                                 DLINK_PAYLOAD_BYTES - E2EE_NONCE_BYTES, &written);
    crypto_wipe(secrets, sizeof(secrets));
    if (err == ERR_OK && written != DLINK_PAYLOAD_BYTES - E2EE_NONCE_BYTES) {
        err = ERR_CRYPTO;
    }
    return err;
}

ErrCode dlink_open_identity(const DeviceLink *link, ByteSlice payload, E2eeIdentity *out_id) {
    if (link == NULL || out_id == NULL || !link->has_session || !link->is_requester ||
        payload.ptr == NULL || payload.len != DLINK_PAYLOAD_BYTES) {
        return ERR_INVALID_ARG;
    }
    uint8_t aad[sizeof(DLINK_PAYLOAD_DOMAIN) - 1u + 8u];
    dlink_payload_aad(link->link_id, aad);
    uint8_t secrets[E2EE_IDENTITY_SECRETS_BYTES];
    size_t len = 0;
    ErrCode err = e2ee_aead_open(link->session_key, payload.ptr, bytes_make(aad, sizeof(aad)),
                                 bytes_make(payload.ptr + E2EE_NONCE_BYTES, payload.len - E2EE_NONCE_BYTES),
                                 secrets, sizeof(secrets), &len);
    if (err == ERR_OK && len != sizeof(secrets)) {
        err = ERR_CRYPTO;
    }
    if (err == ERR_OK) {
        err = e2ee_identity_from_secrets(secrets, out_id);
    }
    crypto_wipe(secrets, sizeof(secrets));
    return (err == ERR_OK) ? ERR_OK : ERR_CRYPTO;
}

void dlink_wipe(DeviceLink *link) {
    if (link != NULL) {
        crypto_wipe(link, sizeof(*link));
    }
}

// ===========================================================================
// Recovery keys
// ===========================================================================

void dlink_recovery_key_generate(char out[DLINK_RECOVERY_KEY_CHARS]) {
    uint8_t raw[DLINK_RECOVERY_RAW_BYTES];
    char canon[DLINK_RECOVERY_CANON_CHARS + 1];
    crypto_random_bytes(raw, sizeof(raw));
    if (totp_base32_encode(raw, sizeof(raw), canon, sizeof(canon)) != ERR_OK) {
        out[0] = '\0';  // Unreachable: the buffer is exactly sized.
        return;
    }
    size_t pos = 0;
    for (size_t i = 0; i < DLINK_RECOVERY_CANON_CHARS; i++) {
        if (i > 0 && i % 4u == 0) {
            out[pos++] = '-';
        }
        out[pos++] = canon[i];
    }
    out[pos] = '\0';
    crypto_wipe(raw, sizeof(raw));
    crypto_wipe(canon, sizeof(canon));
}

static bool dlink_is_base32(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= '2' && c <= '7');
}

bool dlink_recovery_key_normalize(StrSlice typed, char out[DLINK_RECOVERY_CANON_CHARS + 1]) {
    if (out == NULL || (typed.len > 0 && typed.ptr == NULL) || typed.len > 128u) {
        return false;
    }
    size_t count = 0;
    for (size_t i = 0; i < typed.len; i++) {
        char c = typed.ptr[i];
        if (c == ' ' || c == '-') {
            continue;
        }
        if (c >= 'a' && c <= 'z') {
            c = (char)(c - 'a' + 'A');
        }
        if (!dlink_is_base32(c) || count >= DLINK_RECOVERY_CANON_CHARS) {
            crypto_wipe(out, DLINK_RECOVERY_CANON_CHARS + 1u);
            return false;
        }
        out[count++] = c;
    }
    out[count] = '\0';
    return count == DLINK_RECOVERY_CANON_CHARS;
}

ErrCode dlink_backup_seal(const E2eeIdentity *id, StrSlice recovery_key, E2eeKdfCost cost,
                          uint8_t out[DLINK_BACKUP_BYTES]) {
    char canon[DLINK_RECOVERY_CANON_CHARS + 1];
    if (id == NULL || out == NULL || !dlink_recovery_key_normalize(recovery_key, canon)) {
        return ERR_INVALID_ARG;
    }
    size_t len = 0;
    ErrCode err = e2ee_identity_seal(id, bytes_make((const uint8_t *)canon, DLINK_RECOVERY_CANON_CHARS), cost, out,
                                     DLINK_BACKUP_BYTES, &len);
    crypto_wipe(canon, sizeof(canon));
    return (err == ERR_OK && len != DLINK_BACKUP_BYTES) ? ERR_CRYPTO : err;
}

ErrCode dlink_backup_open(ByteSlice blob, StrSlice recovery_key, E2eeIdentity *out_id) {
    char canon[DLINK_RECOVERY_CANON_CHARS + 1];
    if (out_id == NULL || !dlink_recovery_key_normalize(recovery_key, canon)) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = e2ee_identity_open(blob, bytes_make((const uint8_t *)canon, DLINK_RECOVERY_CANON_CHARS), out_id);
    crypto_wipe(canon, sizeof(canon));
    return err;
}
