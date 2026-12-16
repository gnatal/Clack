#include "crypto/auth.h"

#include <sodium.h>
#include <string.h>

_Static_assert(AUTH_PASSWORD_HASH_CHARS == crypto_pwhash_STRBYTES, "pwhash string size");
_Static_assert(AUTH_TOKEN_KEY_BYTES == crypto_auth_hmacsha512256_KEYBYTES, "token key size");
_Static_assert(AUTH_IDENTITY_PUBLIC_BYTES == crypto_sign_PUBLICKEYBYTES, "identity key size");
_Static_assert(AUTH_IDENTITY_SECRET_BYTES == crypto_sign_SECRETKEYBYTES, "identity secret size");
_Static_assert(AUTH_SIGNATURE_BYTES == crypto_sign_BYTES, "signature size");

// Byte offsets of the token fields.
enum {
    TOKEN_OFF_VERSION = 0,
    TOKEN_OFF_SESSION = 1,
    TOKEN_OFF_USER = 9,
    TOKEN_OFF_EXPIRES = 17,
    TOKEN_OFF_SECRET = 25,
    TOKEN_OFF_MAC = 41,
};
_Static_assert(TOKEN_OFF_MAC + crypto_auth_hmacsha512256_BYTES == AUTH_TOKEN_BYTES, "token layout");

static const char HELLO_DOMAIN[] = "clack-hello-v5";

// --- Passwords -------------------------------------------------------------

static void auth_cost_limits(AuthCost cost, unsigned long long *ops, size_t *mem) {
    switch (cost) {
    case AUTH_COST_INTERACTIVE:
        *ops = crypto_pwhash_OPSLIMIT_INTERACTIVE;
        *mem = crypto_pwhash_MEMLIMIT_INTERACTIVE;
        return;
    case AUTH_COST_MIN:
        *ops = crypto_pwhash_OPSLIMIT_MIN;
        *mem = crypto_pwhash_MEMLIMIT_MIN;
        return;
    }
    *ops = crypto_pwhash_OPSLIMIT_INTERACTIVE;
    *mem = crypto_pwhash_MEMLIMIT_INTERACTIVE;
}

ErrCode auth_password_hash(StrSlice password, AuthCost cost, char out_hash[AUTH_PASSWORD_HASH_CHARS]) {
    if (password.ptr == NULL || out_hash == NULL) {
        return ERR_INVALID_ARG;
    }
    unsigned long long ops = 0;
    size_t mem = 0;
    auth_cost_limits(cost, &ops, &mem);
    // crypto_pwhash_str is Argon2id (the libsodium default since 1.0.15).
    if (crypto_pwhash_str_alg(out_hash, password.ptr, password.len, ops, mem, crypto_pwhash_ALG_ARGON2ID13) != 0) {
        return ERR_OUT_OF_MEMORY;  // The only failure: the memory limit could not be met.
    }
    return ERR_OK;
}

ErrCode auth_password_verify(const char *hash, StrSlice password) {
    if (hash == NULL || password.ptr == NULL) {
        return ERR_AUTH_FAILED;
    }
    // The stored string must be NUL-terminated within its buffer size.
    if (memchr(hash, '\0', AUTH_PASSWORD_HASH_CHARS) == NULL) {
        return ERR_AUTH_FAILED;
    }
    if (crypto_pwhash_str_verify(hash, password.ptr, password.len) != 0) {
        return ERR_AUTH_FAILED;
    }
    return ERR_OK;
}

// --- Session tokens --------------------------------------------------------

static void put_u64(uint8_t *out, uint64_t value) {
    for (size_t i = 0; i < 8; i++) {
        out[i] = (uint8_t)(value >> (56u - 8u * i));
    }
}

static uint64_t get_u64(const uint8_t *in) {
    uint64_t value = 0;
    for (size_t i = 0; i < 8; i++) {
        value = (value << 8) | in[i];
    }
    return value;
}

void auth_token_key_generate(uint8_t out_key[AUTH_TOKEN_KEY_BYTES]) {
    crypto_auth_hmacsha512256_keygen(out_key);
}

void auth_token_sign(const uint8_t key[AUTH_TOKEN_KEY_BYTES], const AuthTokenClaims *claims,
                     uint8_t out_token[AUTH_TOKEN_BYTES]) {
    out_token[TOKEN_OFF_VERSION] = AUTH_TOKEN_VERSION;
    put_u64(out_token + TOKEN_OFF_SESSION, claims->session_id);
    put_u64(out_token + TOKEN_OFF_USER, claims->user_id);
    put_u64(out_token + TOKEN_OFF_EXPIRES, claims->expires_ms);
    memcpy(out_token + TOKEN_OFF_SECRET, claims->secret, AUTH_TOKEN_SECRET_BYTES);
    crypto_auth_hmacsha512256(out_token + TOKEN_OFF_MAC, out_token, TOKEN_OFF_MAC, key);
}

ErrCode auth_token_verify(const uint8_t key[AUTH_TOKEN_KEY_BYTES], const uint8_t token[AUTH_TOKEN_BYTES],
                          uint64_t now_ms, AuthTokenClaims *out_claims) {
    if (key == NULL || token == NULL || out_claims == NULL) {
        return ERR_INVALID_ARG;
    }
    // Constant-time mac check before trusting a single field.
    if (token[TOKEN_OFF_VERSION] != AUTH_TOKEN_VERSION ||
        crypto_auth_hmacsha512256_verify(token + TOKEN_OFF_MAC, token, TOKEN_OFF_MAC, key) != 0) {
        return ERR_AUTH_FAILED;
    }
    AuthTokenClaims claims = {0};
    claims.session_id = get_u64(token + TOKEN_OFF_SESSION);
    claims.user_id = get_u64(token + TOKEN_OFF_USER);
    claims.expires_ms = get_u64(token + TOKEN_OFF_EXPIRES);
    memcpy(claims.secret, token + TOKEN_OFF_SECRET, AUTH_TOKEN_SECRET_BYTES);
    if (now_ms >= claims.expires_ms) {
        sodium_memzero(&claims, sizeof(claims));
        return ERR_SESSION_EXPIRED;
    }
    *out_claims = claims;
    sodium_memzero(&claims, sizeof(claims));
    return ERR_OK;
}

void auth_secret_hash(const uint8_t secret[AUTH_TOKEN_SECRET_BYTES], uint8_t out_hash[AUTH_SECRET_HASH_BYTES]) {
    // A fast hash is right here: the secret is uniformly random.
    crypto_generichash(out_hash, AUTH_SECRET_HASH_BYTES, secret, AUTH_TOKEN_SECRET_BYTES, NULL, 0);
}

// --- Password reset codes ----------------------------------------------------

void auth_reset_code_generate(char out_code[RESET_CODE_CHARS + 1]) {
    uint8_t random[RESET_CODE_CHARS];
    randombytes_buf(random, sizeof(random));
    for (size_t i = 0; i < RESET_CODE_CHARS; i++) {
        // 256 is a multiple of the alphabet's 32 symbols: no modulo bias.
        out_code[i] = RESET_CODE_ALPHABET[random[i] % sizeof(RESET_CODE_ALPHABET)];
    }
    out_code[RESET_CODE_CHARS] = '\0';
    sodium_memzero(random, sizeof(random));
}

void auth_reset_code_hash(StrSlice code, uint8_t out_hash[AUTH_SECRET_HASH_BYTES]) {
    crypto_generichash(out_hash, AUTH_SECRET_HASH_BYTES, (const unsigned char *)code.ptr, code.len, NULL, 0);
}

// --- Workspace invite codes (Part 13) ---------------------------------------

void auth_invite_code_hash(StrSlice code, uint8_t out_hash[AUTH_SECRET_HASH_BYTES]) {
    // Keyed by a fixed context so an invite hash can never equal the hash of
    // the same string used as a reset code (different tables, same alphabet).
    static const unsigned char context[] = "clack-invite-code-v1";
    crypto_generichash(out_hash, AUTH_SECRET_HASH_BYTES, (const unsigned char *)code.ptr, code.len, context,
                       sizeof(context) - 1u);
}

// --- Hub identity ------------------------------------------------------------

void auth_identity_generate(uint8_t out_public[AUTH_IDENTITY_PUBLIC_BYTES],
                            uint8_t out_secret[AUTH_IDENTITY_SECRET_BYTES]) {
    crypto_sign_keypair(out_public, out_secret);
}

static void hello_message(const uint8_t kx_key[32], uint8_t out[sizeof(HELLO_DOMAIN) - 1u + 32u]) {
    memcpy(out, HELLO_DOMAIN, sizeof(HELLO_DOMAIN) - 1u);
    memcpy(out + sizeof(HELLO_DOMAIN) - 1u, kx_key, 32u);
}

void auth_hello_sign(const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], const uint8_t kx_key[32],
                     uint8_t out_signature[AUTH_SIGNATURE_BYTES]) {
    uint8_t message[sizeof(HELLO_DOMAIN) - 1u + 32u];
    hello_message(kx_key, message);
    crypto_sign_detached(out_signature, NULL, message, sizeof(message), secret);
}

bool auth_hello_verify(const uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES], const uint8_t kx_key[32],
                       const uint8_t signature[AUTH_SIGNATURE_BYTES]) {
    uint8_t message[sizeof(HELLO_DOMAIN) - 1u + 32u];
    hello_message(kx_key, message);
    return crypto_sign_verify_detached(signature, message, sizeof(message), identity) == 0;
}

static const char FED_DOMAIN[] = "clack-fed-v1";

static void fed_digest(const uint8_t *signed_bytes, size_t len, uint8_t out[32]) {
    crypto_generichash_state st;
    crypto_generichash_init(&st, NULL, 0, 32);
    crypto_generichash_update(&st, (const unsigned char *)FED_DOMAIN, sizeof(FED_DOMAIN) - 1u);
    crypto_generichash_update(&st, signed_bytes, len);
    crypto_generichash_final(&st, out, 32);
}

void auth_fed_sign(const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], const uint8_t *signed_bytes, size_t len,
                   uint8_t out_signature[AUTH_SIGNATURE_BYTES]) {
    uint8_t digest[32];
    fed_digest(signed_bytes, len, digest);
    crypto_sign_detached(out_signature, NULL, digest, sizeof(digest), secret);
}

bool auth_fed_verify(const uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES], const uint8_t *signed_bytes, size_t len,
                     const uint8_t signature[AUTH_SIGNATURE_BYTES]) {
    uint8_t digest[32];
    fed_digest(signed_bytes, len, digest);
    return crypto_sign_verify_detached(signature, digest, sizeof(digest), identity) == 0;
}

// Part 21: the workspace compliance policy. Its own domain, so neither a
// hello nor a federation signature can ever be replayed as a policy.
static void policy_digest(const uint8_t *signed_bytes, size_t len, uint8_t out[32]) {
    static const char DOMAIN[] = "clack-policy-sig-v1";
    crypto_generichash_state state;
    crypto_generichash_init(&state, NULL, 0, 32);
    crypto_generichash_update(&state, (const uint8_t *)DOMAIN, sizeof(DOMAIN) - 1u);
    crypto_generichash_update(&state, signed_bytes, len);
    crypto_generichash_final(&state, out, 32);
}

void auth_policy_sign(const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], const uint8_t *signed_bytes, size_t len,
                      uint8_t out_signature[AUTH_SIGNATURE_BYTES]) {
    uint8_t digest[32];
    policy_digest(signed_bytes, len, digest);
    crypto_sign_detached(out_signature, NULL, digest, sizeof(digest), secret);
}

bool auth_policy_verify(const uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES], const uint8_t *signed_bytes, size_t len,
                        const uint8_t signature[AUTH_SIGNATURE_BYTES]) {
    uint8_t digest[32];
    policy_digest(signed_bytes, len, digest);
    return crypto_sign_verify_detached(signature, digest, sizeof(digest), identity) == 0;
}

void auth_identity_fingerprint(const uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES],
                               char out[AUTH_FINGERPRINT_CHARS]) {
    static const char HEX[] = "0123456789abcdef";
    uint8_t digest[16];
    crypto_generichash(digest, sizeof(digest), identity, AUTH_IDENTITY_PUBLIC_BYTES, NULL, 0);
    size_t pos = 0;
    for (size_t i = 0; i < sizeof(digest); i++) {
        if (i > 0 && i % 2 == 0) {
            out[pos++] = ' ';
        }
        out[pos++] = HEX[digest[i] >> 4];
        out[pos++] = HEX[digest[i] & 0x0Fu];
    }
    out[pos] = '\0';  // 32 hex + 7 spaces + NUL = 40.
}
