#include "crypto/crypto.h"

#include <sodium.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(CRYPTO_PUBLIC_KEY_BYTES == crypto_kx_PUBLICKEYBYTES, "kx key size");
_Static_assert(CRYPTO_STREAM_HEADER_BYTES == crypto_secretstream_xchacha20poly1305_HEADERBYTES,
               "secretstream header size");
_Static_assert(CRYPTO_STREAM_ABYTES == crypto_secretstream_xchacha20poly1305_ABYTES,
               "secretstream overhead");

_Static_assert(CRYPTO_SHA256_BYTES == crypto_hash_sha256_BYTES, "sha256 size");

struct CryptoSha256 {
    crypto_hash_sha256_state state;
};

struct CryptoSession {
    CryptoRole role;
    bool has_derived;
    bool has_inbound;
    uint8_t public_key[crypto_kx_PUBLICKEYBYTES];
    uint8_t secret_key[crypto_kx_SECRETKEYBYTES];
    uint8_t peer_key[crypto_kx_PUBLICKEYBYTES];
    uint8_t rx_key[crypto_kx_SESSIONKEYBYTES];
    uint8_t tx_key[crypto_kx_SESSIONKEYBYTES];
    crypto_secretstream_xchacha20poly1305_state tx_state;
    crypto_secretstream_xchacha20poly1305_state rx_state;
};

ErrCode crypto_init(void) {
    return (sodium_init() < 0) ? ERR_CRYPTO : ERR_OK;
}

ErrCode crypto_session_create(CryptoRole role, CryptoSession **out_session) {
    if (out_session == NULL) {
        return ERR_INVALID_ARG;
    }
    CryptoSession *session = sodium_malloc(sizeof(*session));
    if (session == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memset(session, 0, sizeof(*session));
    session->role = role;
    crypto_kx_keypair(session->public_key, session->secret_key);
    *out_session = session;
    return ERR_OK;
}

void crypto_session_destroy(CryptoSession **session) {
    if (session == NULL || *session == NULL) {
        return;
    }
    sodium_free(*session);
    *session = NULL;
}

void crypto_session_public_key(const CryptoSession *session,
                               uint8_t out_key[CRYPTO_PUBLIC_KEY_BYTES]) {
    memcpy(out_key, session->public_key, CRYPTO_PUBLIC_KEY_BYTES);
}

static ErrCode crypto_derive_session_keys(CryptoSession *session) {
    int rc = 0;
    switch (session->role) {
    case CRYPTO_ROLE_CLIENT:
        rc = crypto_kx_client_session_keys(session->rx_key, session->tx_key, session->public_key,
                                           session->secret_key, session->peer_key);
        break;
    case CRYPTO_ROLE_SERVER:
        rc = crypto_kx_server_session_keys(session->rx_key, session->tx_key, session->public_key,
                                           session->secret_key, session->peer_key);
        break;
    }
    return (rc == 0) ? ERR_OK : ERR_CRYPTO;
}

ErrCode crypto_session_derive(CryptoSession *session,
                              const uint8_t peer_key[CRYPTO_PUBLIC_KEY_BYTES],
                              uint8_t out_header[CRYPTO_STREAM_HEADER_BYTES]) {
    if (session == NULL || peer_key == NULL || out_header == NULL || session->has_derived) {
        return ERR_INVALID_ARG;
    }
    memcpy(session->peer_key, peer_key, CRYPTO_PUBLIC_KEY_BYTES);
    ErrCode err = crypto_derive_session_keys(session);
    if (err != ERR_OK) {
        return err;
    }
    if (crypto_secretstream_xchacha20poly1305_init_push(&session->tx_state, out_header,
                                                        session->tx_key) != 0) {
        return ERR_CRYPTO;
    }
    sodium_memzero(session->secret_key, sizeof(session->secret_key));
    session->has_derived = true;
    return ERR_OK;
}

ErrCode crypto_session_accept_header(CryptoSession *session,
                                     const uint8_t header[CRYPTO_STREAM_HEADER_BYTES]) {
    if (session == NULL || header == NULL || !session->has_derived || session->has_inbound) {
        return ERR_INVALID_ARG;
    }
    if (crypto_secretstream_xchacha20poly1305_init_pull(&session->rx_state, header,
                                                        session->rx_key) != 0) {
        return ERR_CRYPTO;
    }
    session->has_inbound = true;
    return ERR_OK;
}

ErrCode crypto_session_encrypt(CryptoSession *session, ByteSlice plain,
                               uint8_t *out, size_t out_cap, size_t *out_len) {
    if (session == NULL || out == NULL || out_len == NULL || !session->has_derived) {
        return ERR_INVALID_ARG;
    }
    if (plain.len > SIZE_MAX - CRYPTO_STREAM_ABYTES || out_cap < plain.len + CRYPTO_STREAM_ABYTES) {
        return ERR_BUFFER_TOO_SMALL;
    }
    unsigned long long cipher_len = 0;
    int rc = crypto_secretstream_xchacha20poly1305_push(&session->tx_state, out, &cipher_len,
                                                        plain.ptr, plain.len, NULL, 0,
                                                        crypto_secretstream_xchacha20poly1305_TAG_MESSAGE);
    if (rc != 0) {
        return ERR_CRYPTO;
    }
    *out_len = (size_t)cipher_len;
    return ERR_OK;
}

ErrCode crypto_session_decrypt(CryptoSession *session, ByteSlice cipher,
                               uint8_t *out, size_t out_cap, size_t *out_len) {
    if (session == NULL || out == NULL || out_len == NULL || !session->has_inbound) {
        return ERR_INVALID_ARG;
    }
    if (cipher.len < CRYPTO_STREAM_ABYTES) {
        return ERR_CRYPTO;
    }
    if (out_cap < cipher.len - CRYPTO_STREAM_ABYTES) {
        return ERR_BUFFER_TOO_SMALL;
    }
    unsigned long long plain_len = 0;
    unsigned char tag = 0;
    int rc = crypto_secretstream_xchacha20poly1305_pull(&session->rx_state, out, &plain_len, &tag,
                                                        cipher.ptr, cipher.len, NULL, 0);
    if (rc != 0 || tag != crypto_secretstream_xchacha20poly1305_TAG_MESSAGE) {
        return ERR_CRYPTO;
    }
    *out_len = (size_t)plain_len;
    return ERR_OK;
}

void crypto_session_safety_code(const CryptoSession *session, char out[CRYPTO_SAFETY_CODE_CHARS]) {
    const uint8_t *client_key = session->public_key;
    const uint8_t *server_key = session->peer_key;
    if (session->role == CRYPTO_ROLE_SERVER) {
        client_key = session->peer_key;
        server_key = session->public_key;
    }
    uint8_t digest[12] = {0};
    crypto_generichash_state state;
    crypto_generichash_init(&state, NULL, 0, sizeof(digest));
    crypto_generichash_update(&state, (const uint8_t *)"clack-safety-v1", 15);
    crypto_generichash_update(&state, client_key, CRYPTO_PUBLIC_KEY_BYTES);
    crypto_generichash_update(&state, server_key, CRYPTO_PUBLIC_KEY_BYTES);
    crypto_generichash_final(&state, digest, sizeof(digest));

    size_t pos = 0;
    for (size_t group = 0; group < 6; group++) {
        unsigned value = ((unsigned)digest[group * 2] << 8) | digest[group * 2 + 1];
        const char *separator = (group == 0) ? "" : " ";
        int n = snprintf(&out[pos], CRYPTO_SAFETY_CODE_CHARS - pos, "%s%04u", separator, value % 10000u);
        if (n < 0) {
            break;
        }
        pos += (size_t)n;
    }
}

void crypto_random_bytes(uint8_t *out, size_t len) {
    if (out != NULL && len > 0) {
        randombytes_buf(out, len);
    }
}

void crypto_token_hash(const uint8_t token[CRYPTO_TOKEN_BYTES],
                       uint8_t out_hash[CRYPTO_TOKEN_HASH_BYTES]) {
    static const uint8_t context[] = "clack-token-hash-v1";
    _Static_assert(sizeof(context) - 1 >= crypto_generichash_KEYBYTES_MIN, "context too short");
    crypto_generichash(out_hash, CRYPTO_TOKEN_HASH_BYTES, token, CRYPTO_TOKEN_BYTES,
                       context, sizeof(context) - 1);
}

bool crypto_bytes_equal(const uint8_t *a, const uint8_t *b, size_t len) {
    if (a == NULL || b == NULL) {
        return false;
    }
    return sodium_memcmp(a, b, len) == 0;
}

void crypto_wipe(void *ptr, size_t len) {
    if (ptr != NULL && len > 0) {
        sodium_memzero(ptr, len);
    }
}

static ErrCode crypto_encode_base64(ByteSlice data, int variant, char *out, size_t cap) {
    if (data.ptr == NULL || out == NULL || data.len > SIZE_MAX / 2u) {
        return ERR_INVALID_ARG;
    }
    if (cap < sodium_base64_encoded_len(data.len, variant)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    sodium_bin2base64(out, cap, data.ptr, data.len, variant);
    return ERR_OK;
}

ErrCode crypto_base64url_encode(ByteSlice data, char *out, size_t cap) {
    return crypto_encode_base64(data, sodium_base64_VARIANT_URLSAFE_NO_PADDING, out, cap);
}

ErrCode crypto_base64_encode(ByteSlice data, char *out, size_t cap) {
    return crypto_encode_base64(data, sodium_base64_VARIANT_ORIGINAL, out, cap);
}

ErrCode crypto_base64_decode(StrSlice text, uint8_t *out, size_t cap, size_t *out_len) {
    if (text.ptr == NULL || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    const char *end = NULL;
    int rc = sodium_base642bin(out, cap, text.ptr, text.len, " \t\r\n", out_len, &end, sodium_base64_VARIANT_ORIGINAL);
    return (rc == 0 && end == text.ptr + text.len) ? ERR_OK : ERR_MALFORMED_PACKET;
}

void crypto_sha256(ByteSlice data, uint8_t out[CRYPTO_SHA256_BYTES]) {
    static const uint8_t EMPTY[1] = {0};
    const uint8_t *ptr = (data.ptr != NULL) ? data.ptr : EMPTY;
    crypto_hash_sha256(out, ptr, (unsigned long long)data.len);
}

ErrCode crypto_sha256_create(CryptoSha256 **out_state) {
    if (out_state == NULL) {
        return ERR_INVALID_ARG;
    }
    CryptoSha256 *state = malloc(sizeof(*state));
    if (state == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    crypto_hash_sha256_init(&state->state);
    *out_state = state;
    return ERR_OK;
}

void crypto_sha256_update(CryptoSha256 *state, ByteSlice data) {
    if (state != NULL && data.ptr != NULL && data.len > 0) {
        crypto_hash_sha256_update(&state->state, data.ptr, (unsigned long long)data.len);
    }
}

void crypto_sha256_final(CryptoSha256 *state, uint8_t out[CRYPTO_SHA256_BYTES]) {
    if (state != NULL) {
        crypto_hash_sha256_final(&state->state, out);
    }
}

void crypto_sha256_destroy(CryptoSha256 **state) {
    if (state == NULL || *state == NULL) {
        return;
    }
    free(*state);
    *state = NULL;
}
