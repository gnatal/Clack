#ifndef CLACK_CRYPTO_OIDC_JWT_H
#define CLACK_CRYPTO_OIDC_JWT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

#define OIDC_MAX_TOKEN_BYTES  4096u
#define OIDC_MAX_JWKS_BYTES   65536u
#define OIDC_MAX_KEYS         16u
#define OIDC_MAX_CLAIM_BYTES  255u
#define OIDC_MAX_NONCE_BYTES  64u
#define OIDC_DEFAULT_LEEWAY_S 60
#define OIDC_DEFAULT_MAX_AGE_S (10 * 60)

typedef enum {
    OIDC_ALG_RS256 = 1,
    OIDC_ALG_ES256,
    OIDC_ALG_EDDSA,
} OidcAlg;

typedef struct OidcJwks OidcJwks;

typedef struct {
    char issuer[OIDC_MAX_CLAIM_BYTES + 1];
    char subject[OIDC_MAX_CLAIM_BYTES + 1];
    char email[OIDC_MAX_CLAIM_BYTES + 1];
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
    const char *nonce;
    int64_t now_s;
    int64_t leeway_s;
    int64_t max_age_s;
} OidcExpect;

ErrCode oidc_jwks_parse(const char *json, size_t len, OidcJwks **out_jwks);
size_t oidc_jwks_count(const OidcJwks *jwks);
void oidc_jwks_free(OidcJwks **jwks);

ErrCode oidc_jwt_verify(const OidcJwks *jwks, const char *token, size_t len, const OidcExpect *expect,
                        OidcClaims *out_claims);
bool oidc_alg_is_available(OidcAlg alg);

#endif
