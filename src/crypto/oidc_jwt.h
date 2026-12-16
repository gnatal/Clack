#ifndef CLACK_CRYPTO_OIDC_JWT_H
#define CLACK_CRYPTO_OIDC_JWT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

// Part 21: OpenID Connect ID token verification (RFC 7519 JWT, RFC 7515
// JWS compact form, RFC 7517 JWKS) for single sign-on.
//
//   * Signatures: RS256 (RSA >= 2048 bits) and ES256 (P-256) through OpenSSL,
//     EdDSA (Ed25519) through libsodium. "none", HMAC algorithms and anything
//     else are refused, and a key is only ever used with the algorithm its
//     type implies, so a public key can never be abused as an HMAC secret.
//   * Claims: iss must equal the configured issuer exactly; aud must contain
//     the client id (and azp must be it when there are several audiences);
//     exp, iat and an optional nbf are checked against the clock with a small
//     leeway; the nonce must equal the one the client generated for this
//     sign-in (compared in constant time).
//   * Every input is bounded: tokens of at most OIDC_MAX_TOKEN_BYTES, JWKS
//     documents of at most OIDC_MAX_JWKS_BYTES, OIDC_MAX_KEYS keys.

#define OIDC_MAX_TOKEN_BYTES  4096u
#define OIDC_MAX_JWKS_BYTES   65536u
#define OIDC_MAX_KEYS         16u
#define OIDC_MAX_CLAIM_BYTES  255u
#define OIDC_MAX_NONCE_BYTES  64u
#define OIDC_DEFAULT_LEEWAY_S 60
#define OIDC_DEFAULT_MAX_AGE_S (10 * 60)  // An ID token older than this is stale.

typedef enum {
    OIDC_ALG_RS256 = 1,
    OIDC_ALG_ES256,
    OIDC_ALG_EDDSA,
} OidcAlg;

typedef struct OidcJwks OidcJwks;

typedef struct {
    char issuer[OIDC_MAX_CLAIM_BYTES + 1];
    char subject[OIDC_MAX_CLAIM_BYTES + 1];
    char email[OIDC_MAX_CLAIM_BYTES + 1];   // Empty when absent.
    bool is_email_verified;
    char name[OIDC_MAX_CLAIM_BYTES + 1];
    char preferred_username[OIDC_MAX_CLAIM_BYTES + 1];
    int64_t expires_at_s;
    int64_t issued_at_s;
    OidcAlg alg;
} OidcClaims;

typedef struct {
    const char *issuer;
    const char *client_id;
    const char *nonce;      // NUL-terminated, 1..OIDC_MAX_NONCE_BYTES.
    int64_t now_s;
    int64_t leeway_s;       // 0 = OIDC_DEFAULT_LEEWAY_S.
    int64_t max_age_s;      // 0 = OIDC_DEFAULT_MAX_AGE_S.
} OidcExpect;

// Keys with an unsupported type or curve are skipped; a document with no
// usable key at all is ERR_UNSUPPORTED_FORMAT.
ErrCode oidc_jwks_parse(const char *json, size_t len, OidcJwks **out_jwks);
size_t oidc_jwks_count(const OidcJwks *jwks);
void oidc_jwks_free(OidcJwks **jwks);

// ERR_AUTH_FAILED for any token that does not verify (signature, claims or
// shape); *out_claims is filled only on ERR_OK.
ErrCode oidc_jwt_verify(const OidcJwks *jwks, const char *token, size_t len, const OidcExpect *expect,
                        OidcClaims *out_claims);
// Whether this build can verify the algorithm (RS256/ES256 need OpenSSL).
bool oidc_alg_is_available(OidcAlg alg);

#endif
