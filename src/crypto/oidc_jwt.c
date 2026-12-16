#include "crypto/oidc_jwt.h"

#include <sodium.h>
#include <stdlib.h>
#include <string.h>

#include "core/json.h"
#include "core/str.h"

#ifdef CLACK_HAVE_OPENSSL
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>
#endif

#define OIDC_MAX_KID_BYTES     128u
#define OIDC_MAX_RSA_BYTES     1024u  // 8192-bit moduli at most.
#define OIDC_MIN_RSA_BYTES     256u   // 2048 bits at least.
#define OIDC_MAX_RSA_E_BYTES   8u
#define OIDC_EC_COORD_BYTES    32u
#define OIDC_ED25519_BYTES     32u
#define OIDC_MAX_PART_BYTES    3072u  // A decoded header or payload.
#define OIDC_MAX_SIG_BYTES     OIDC_MAX_RSA_BYTES
#define OIDC_JWKS_TOKENS       1024u
#define OIDC_JWT_TOKENS        256u

typedef struct {
    OidcAlg alg;  // Implied by kty/crv; a JWK "alg" must agree with it.
    char kid[OIDC_MAX_KID_BYTES + 1];
    uint8_t n[OIDC_MAX_RSA_BYTES];
    size_t n_len;
    uint8_t e[OIDC_MAX_RSA_E_BYTES];
    size_t e_len;
    uint8_t x[OIDC_EC_COORD_BYTES];
    uint8_t y[OIDC_EC_COORD_BYTES];
} OidcKey;

struct OidcJwks {
    OidcKey keys[OIDC_MAX_KEYS];
    size_t count;
};

bool oidc_alg_is_available(OidcAlg alg) {
    switch (alg) {
    case OIDC_ALG_EDDSA:
        return true;
    case OIDC_ALG_RS256:
    case OIDC_ALG_ES256:
#ifdef CLACK_HAVE_OPENSSL
        return true;
#else
        return false;
#endif
    }
    return false;
}

// ===========================================================================
// base64url
// ===========================================================================

static bool oidc_b64url_decode(const char *in, size_t len, uint8_t *out, size_t cap, size_t *out_len) {
    for (size_t i = 0; i < len; i++) {
        char c = in[i];
        bool is_b64url = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
                         c == '_';
        if (!is_b64url) {
            return false;  // Padding, whitespace and '+' '/' are not base64url.
        }
    }
    const char *end = NULL;
    size_t n = 0;
    int rc = sodium_base642bin(out, cap, in, len, NULL, &n, &end, sodium_base64_VARIANT_URLSAFE_NO_PADDING);
    if (rc != 0 || end != in + len) {
        return false;
    }
    *out_len = n;
    return true;
}

// A base64url STRING member of a JWK, decoded to exactly (or at most) a size.
static bool oidc_jwk_bytes(const char *json, const JsonToken *t, size_t count, int32_t key, const char *name,
                           uint8_t *out, size_t cap, size_t *out_len) {
    int32_t v = json_object_find(json, t, count, key, name);
    if (v < 0 || t[v].type != JSON_STRING) {
        return false;
    }
    return oidc_b64url_decode(json + t[v].start, t[v].end - t[v].start, out, cap, out_len);
}

// ===========================================================================
// JWKS
// ===========================================================================

static bool oidc_member_is(const char *json, const JsonToken *t, size_t count, int32_t obj, const char *name,
                           const char *value) {
    int32_t v = json_object_find(json, t, count, obj, name);
    return v >= 0 && json_string_equals(json, &t[v], value);
}

static bool oidc_parse_rsa(const char *json, const JsonToken *t, size_t count, int32_t key, OidcKey *out) {
    size_t n_len = 0;
    size_t e_len = 0;
    if (!oidc_jwk_bytes(json, t, count, key, "n", out->n, sizeof(out->n), &n_len) ||
        !oidc_jwk_bytes(json, t, count, key, "e", out->e, sizeof(out->e), &e_len)) {
        return false;
    }
    size_t lead = 0;
    while (lead < n_len && out->n[lead] == 0) {
        lead++;  // Some providers encode a leading zero byte.
    }
    if (n_len - lead < OIDC_MIN_RSA_BYTES || e_len == 0) {
        return false;
    }
    memmove(out->n, out->n + lead, n_len - lead);
    out->n_len = n_len - lead;
    out->e_len = e_len;
    out->alg = OIDC_ALG_RS256;
    return true;
}

static bool oidc_parse_ec(const char *json, const JsonToken *t, size_t count, int32_t key, OidcKey *out) {
    size_t x_len = 0;
    size_t y_len = 0;
    if (!oidc_member_is(json, t, count, key, "crv", "P-256") ||
        !oidc_jwk_bytes(json, t, count, key, "x", out->x, sizeof(out->x), &x_len) ||
        !oidc_jwk_bytes(json, t, count, key, "y", out->y, sizeof(out->y), &y_len) || x_len != OIDC_EC_COORD_BYTES ||
        y_len != OIDC_EC_COORD_BYTES) {
        return false;
    }
    out->alg = OIDC_ALG_ES256;
    return true;
}

static bool oidc_parse_okp(const char *json, const JsonToken *t, size_t count, int32_t key, OidcKey *out) {
    size_t x_len = 0;
    if (!oidc_member_is(json, t, count, key, "crv", "Ed25519") ||
        !oidc_jwk_bytes(json, t, count, key, "x", out->x, sizeof(out->x), &x_len) || x_len != OIDC_ED25519_BYTES) {
        return false;
    }
    out->alg = OIDC_ALG_EDDSA;
    return true;
}

static const char *oidc_alg_name(OidcAlg alg) {
    switch (alg) {
    case OIDC_ALG_RS256: return "RS256";
    case OIDC_ALG_ES256: return "ES256";
    case OIDC_ALG_EDDSA: return "EdDSA";
    }
    return "?";
}

static bool oidc_parse_key(const char *json, const JsonToken *t, size_t count, int32_t key, OidcKey *out) {
    memset(out, 0, sizeof(*out));
    if (t[key].type != JSON_OBJECT) {
        return false;
    }
    int32_t use = json_object_find(json, t, count, key, "use");
    if (use >= 0 && !json_string_equals(json, &t[use], "sig")) {
        return false;  // An encryption key never verifies a signature.
    }
    bool is_parsed = false;
    if (oidc_member_is(json, t, count, key, "kty", "RSA")) {
        is_parsed = oidc_parse_rsa(json, t, count, key, out);
    } else if (oidc_member_is(json, t, count, key, "kty", "EC")) {
        is_parsed = oidc_parse_ec(json, t, count, key, out);
    } else if (oidc_member_is(json, t, count, key, "kty", "OKP")) {
        is_parsed = oidc_parse_okp(json, t, count, key, out);
    }
    int32_t alg = json_object_find(json, t, count, key, "alg");
    if (!is_parsed || (alg >= 0 && !json_string_equals(json, &t[alg], oidc_alg_name(out->alg)))) {
        return false;
    }
    int32_t kid = json_object_find(json, t, count, key, "kid");
    if (kid >= 0 && json_string_decode(json, &t[kid], out->kid, sizeof(out->kid), NULL) != ERR_OK) {
        return false;
    }
    return true;
}

ErrCode oidc_jwks_parse(const char *json, size_t len, OidcJwks **out_jwks) {
    if (json == NULL || out_jwks == NULL || len > OIDC_MAX_JWKS_BYTES) {
        return ERR_INVALID_ARG;
    }
    JsonToken *t = calloc(OIDC_JWKS_TOKENS, sizeof(JsonToken));
    OidcJwks *jwks = calloc(1, sizeof(*jwks));
    size_t count = 0;
    ErrCode err = (t != NULL && jwks != NULL) ? json_parse(json, len, t, OIDC_JWKS_TOKENS, &count) : ERR_OUT_OF_MEMORY;
    int32_t keys = (err == ERR_OK) ? json_object_find(json, t, count, 0, "keys") : -1;
    if (err == ERR_OK && (keys < 0 || t[keys].type != JSON_ARRAY)) {
        err = ERR_UNSUPPORTED_FORMAT;
    }
    for (uint32_t i = 0; err == ERR_OK && i < t[keys].size && jwks->count < OIDC_MAX_KEYS; i++) {
        int32_t key = json_array_at(t, count, keys, i);
        if (key >= 0 && oidc_parse_key(json, t, count, key, &jwks->keys[jwks->count])) {
            jwks->count++;
        }
    }
    if (err == ERR_OK && jwks->count == 0) {
        err = ERR_UNSUPPORTED_FORMAT;
    }
    free(t);
    t = NULL;
    if (err != ERR_OK) {
        oidc_jwks_free(&jwks);
        return err;
    }
    *out_jwks = jwks;
    return ERR_OK;
}

size_t oidc_jwks_count(const OidcJwks *jwks) {
    return (jwks != NULL) ? jwks->count : 0u;
}

void oidc_jwks_free(OidcJwks **jwks) {
    if (jwks == NULL || *jwks == NULL) {
        return;
    }
    free(*jwks);
    *jwks = NULL;
}

// ===========================================================================
// Signatures
// ===========================================================================

#ifdef CLACK_HAVE_OPENSSL
static EVP_PKEY *oidc_pkey_from_params(const char *type, OSSL_PARAM_BLD *bld) {
    EVP_PKEY *pkey = NULL;
    OSSL_PARAM *params = OSSL_PARAM_BLD_to_param(bld);
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_from_name(NULL, type, NULL);
    if (params == NULL || ctx == NULL || EVP_PKEY_fromdata_init(ctx) != 1 ||
        EVP_PKEY_fromdata(ctx, &pkey, EVP_PKEY_PUBLIC_KEY, params) != 1) {
        EVP_PKEY_free(pkey);
        pkey = NULL;
    }
    EVP_PKEY_CTX_free(ctx);
    OSSL_PARAM_free(params);
    return pkey;
}

static EVP_PKEY *oidc_rsa_pkey(const OidcKey *key) {
    OSSL_PARAM_BLD *bld = OSSL_PARAM_BLD_new();
    BIGNUM *n = BN_bin2bn(key->n, (int)key->n_len, NULL);
    BIGNUM *e = BN_bin2bn(key->e, (int)key->e_len, NULL);
    EVP_PKEY *pkey = NULL;
    if (bld != NULL && n != NULL && e != NULL && OSSL_PARAM_BLD_push_BN(bld, OSSL_PKEY_PARAM_RSA_N, n) == 1 &&
        OSSL_PARAM_BLD_push_BN(bld, OSSL_PKEY_PARAM_RSA_E, e) == 1) {
        pkey = oidc_pkey_from_params("RSA", bld);
    }
    BN_free(n);
    BN_free(e);
    OSSL_PARAM_BLD_free(bld);
    return pkey;
}

static EVP_PKEY *oidc_ec_pkey(const OidcKey *key) {
    uint8_t point[1u + 2u * OIDC_EC_COORD_BYTES];
    point[0] = 0x04;  // Uncompressed.
    memcpy(point + 1, key->x, OIDC_EC_COORD_BYTES);
    memcpy(point + 1 + OIDC_EC_COORD_BYTES, key->y, OIDC_EC_COORD_BYTES);
    OSSL_PARAM_BLD *bld = OSSL_PARAM_BLD_new();
    EVP_PKEY *pkey = NULL;
    if (bld != NULL && OSSL_PARAM_BLD_push_utf8_string(bld, OSSL_PKEY_PARAM_GROUP_NAME, "prime256v1", 0) == 1 &&
        OSSL_PARAM_BLD_push_octet_string(bld, OSSL_PKEY_PARAM_PUB_KEY, point, sizeof(point)) == 1) {
        pkey = oidc_pkey_from_params("EC", bld);
    }
    OSSL_PARAM_BLD_free(bld);
    return pkey;
}

// JWS ES256 signatures are r || s (32 bytes each); OpenSSL wants DER.
static bool oidc_es256_der(const uint8_t *sig, size_t len, uint8_t *der, size_t cap, size_t *der_len) {
    if (len != 2u * OIDC_EC_COORD_BYTES) {
        return false;
    }
    ECDSA_SIG *es = ECDSA_SIG_new();
    BIGNUM *r = BN_bin2bn(sig, (int)OIDC_EC_COORD_BYTES, NULL);
    BIGNUM *s = BN_bin2bn(sig + OIDC_EC_COORD_BYTES, (int)OIDC_EC_COORD_BYTES, NULL);
    bool is_ok = es != NULL && r != NULL && s != NULL && ECDSA_SIG_set0(es, r, s) == 1;
    if (!is_ok) {
        BN_free(r);
        BN_free(s);
    }
    int n = is_ok ? i2d_ECDSA_SIG(es, NULL) : -1;
    is_ok = is_ok && n > 0 && (size_t)n <= cap;
    if (is_ok) {
        uint8_t *p = der;
        *der_len = (size_t)i2d_ECDSA_SIG(es, &p);
    }
    ECDSA_SIG_free(es);  // Owns r and s once set0 succeeded.
    return is_ok;
}

static bool oidc_evp_verify(EVP_PKEY *pkey, const uint8_t *sig, size_t sig_len, const char *msg, size_t msg_len) {
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    bool is_valid = ctx != NULL && pkey != NULL && EVP_DigestVerifyInit(ctx, NULL, EVP_sha256(), NULL, pkey) == 1 &&
                    EVP_DigestVerify(ctx, sig, sig_len, (const unsigned char *)msg, msg_len) == 1;
    EVP_MD_CTX_free(ctx);
    return is_valid;
}
#endif

static bool oidc_verify_signature(const OidcKey *key, const uint8_t *sig, size_t sig_len, const char *msg,
                                  size_t msg_len) {
    if (key->alg == OIDC_ALG_EDDSA) {
        return sig_len == crypto_sign_BYTES &&
               crypto_sign_verify_detached(sig, (const unsigned char *)msg, msg_len, key->x) == 0;
    }
#ifdef CLACK_HAVE_OPENSSL
    if (key->alg == OIDC_ALG_RS256) {
        EVP_PKEY *pkey = oidc_rsa_pkey(key);
        bool is_valid = sig_len == key->n_len && oidc_evp_verify(pkey, sig, sig_len, msg, msg_len);
        EVP_PKEY_free(pkey);
        return is_valid;
    }
    uint8_t der[80];
    size_t der_len = 0;
    if (!oidc_es256_der(sig, sig_len, der, sizeof(der), &der_len)) {
        return false;
    }
    EVP_PKEY *pkey = oidc_ec_pkey(key);
    bool is_valid = oidc_evp_verify(pkey, der, der_len, msg, msg_len);
    EVP_PKEY_free(pkey);
    return is_valid;
#else
    (void)msg;
    (void)msg_len;
    return false;
#endif
}

// ===========================================================================
// Tokens
// ===========================================================================

typedef struct {
    const char *header;
    size_t header_len;
    const char *payload;
    size_t payload_len;
    const char *signature;
    size_t signature_len;
} JwtParts;

static bool oidc_split(const char *token, size_t len, JwtParts *out) {
    const char *first = memchr(token, '.', len);
    if (first == NULL) {
        return false;
    }
    size_t rest = len - (size_t)(first - token) - 1u;
    const char *second = memchr(first + 1, '.', rest);
    if (second == NULL || memchr(second + 1, '.', len - (size_t)(second - token) - 1u) != NULL) {
        return false;  // Exactly three parts (JWE has five).
    }
    out->header = token;
    out->header_len = (size_t)(first - token);
    out->payload = first + 1;
    out->payload_len = (size_t)(second - first) - 1u;
    out->signature = second + 1;
    out->signature_len = len - (size_t)(second - token) - 1u;
    return out->header_len > 0 && out->payload_len > 0 && out->signature_len > 0;
}

static bool oidc_header_alg(const char *json, const JsonToken *t, size_t count, OidcAlg *out_alg,
                            char kid[OIDC_MAX_KID_BYTES + 1]) {
    int32_t alg = json_object_find(json, t, count, 0, "alg");
    if (alg < 0) {
        return false;
    }
    if (json_string_equals(json, &t[alg], "RS256")) {
        *out_alg = OIDC_ALG_RS256;
    } else if (json_string_equals(json, &t[alg], "ES256")) {
        *out_alg = OIDC_ALG_ES256;
    } else if (json_string_equals(json, &t[alg], "EdDSA")) {
        *out_alg = OIDC_ALG_EDDSA;
    } else {
        return false;  // "none", HS256 and the rest.
    }
    if (json_object_find(json, t, count, 0, "crit") >= 0) {
        return false;  // We understand no critical extensions.
    }
    kid[0] = '\0';
    int32_t k = json_object_find(json, t, count, 0, "kid");
    return k < 0 || json_string_decode(json, &t[k], kid, OIDC_MAX_KID_BYTES + 1u, NULL) == ERR_OK;
}

// The key a token names: by kid when it has one, else the only key of that
// algorithm. Never a key of another type.
static const OidcKey *oidc_select_key(const OidcJwks *jwks, OidcAlg alg, const char *kid) {
    const OidcKey *found = NULL;
    size_t matches = 0;
    for (size_t i = 0; i < jwks->count; i++) {
        const OidcKey *key = &jwks->keys[i];
        if (key->alg != alg) {
            continue;
        }
        if (kid[0] != '\0' && strcmp(kid, key->kid) == 0) {
            return key;
        }
        found = key;
        matches++;
    }
    return (kid[0] == '\0' && matches == 1u) ? found : NULL;
}

static ErrCode oidc_decode_json(const char *b64, size_t len, char *buf, size_t cap, JsonToken *t, size_t *count) {
    size_t n = 0;
    if (!oidc_b64url_decode(b64, len, (uint8_t *)buf, cap - 1u, &n)) {
        return ERR_AUTH_FAILED;
    }
    buf[n] = '\0';
    if (json_parse(buf, n, t, OIDC_JWT_TOKENS, count) != ERR_OK || *count == 0 || t[0].type != JSON_OBJECT) {
        return ERR_AUTH_FAILED;
    }
    return ERR_OK;
}

static bool oidc_claim_string(const char *json, const JsonToken *t, size_t count, const char *name, char *out,
                              size_t cap, bool is_required) {
    out[0] = '\0';
    int32_t v = json_object_find(json, t, count, 0, name);
    if (v < 0) {
        return !is_required;
    }
    size_t len = 0;
    if (t[v].type != JSON_STRING || json_string_decode(json, &t[v], out, cap, &len) != ERR_OK ||
        str_has_control_chars(str_make(out, len), false)) {
        out[0] = '\0';
        return false;
    }
    return !is_required || len > 0;
}

static bool oidc_claim_time(const char *json, const JsonToken *t, size_t count, const char *name, int64_t *out) {
    int32_t v = json_object_find(json, t, count, 0, name);
    return v >= 0 && json_int64(json, &t[v], out) == ERR_OK;
}

static bool oidc_audience_ok(const char *json, const JsonToken *t, size_t count, const char *client_id) {
    int32_t aud = json_object_find(json, t, count, 0, "aud");
    if (aud < 0) {
        return false;
    }
    if (t[aud].type == JSON_STRING) {
        return json_string_equals(json, &t[aud], client_id);
    }
    if (t[aud].type != JSON_ARRAY || t[aud].size == 0) {
        return false;
    }
    bool has_client = false;
    for (uint32_t i = 0; i < t[aud].size; i++) {
        int32_t a = json_array_at(t, count, aud, i);
        has_client = has_client || (a >= 0 && json_string_equals(json, &t[a], client_id));
    }
    if (!has_client) {
        return false;
    }
    int32_t azp = json_object_find(json, t, count, 0, "azp");
    // OIDC Core 3.1.3.7: with several audiences, azp must be us.
    return t[aud].size == 1u || (azp >= 0 && json_string_equals(json, &t[azp], client_id));
}

static bool oidc_nonce_ok(const char *json, const JsonToken *t, size_t count, const char *expected) {
    char nonce[OIDC_MAX_NONCE_BYTES + 1];
    if (!oidc_claim_string(json, t, count, "nonce", nonce, sizeof(nonce), true)) {
        return false;
    }
    size_t n = strlen(nonce);
    size_t want = strlen(expected);
    return n == want && sodium_memcmp(nonce, expected, n) == 0;
}

static bool oidc_times_ok(const char *json, const JsonToken *t, size_t count, const OidcExpect *expect,
                          OidcClaims *out) {
    int64_t leeway = (expect->leeway_s > 0) ? expect->leeway_s : OIDC_DEFAULT_LEEWAY_S;
    int64_t max_age = (expect->max_age_s > 0) ? expect->max_age_s : OIDC_DEFAULT_MAX_AGE_S;
    int64_t nbf = 0;
    if (!oidc_claim_time(json, t, count, "exp", &out->expires_at_s) ||
        !oidc_claim_time(json, t, count, "iat", &out->issued_at_s)) {
        return false;
    }
    bool has_nbf = json_object_find(json, t, count, 0, "nbf") >= 0;
    if (has_nbf && !oidc_claim_time(json, t, count, "nbf", &nbf)) {
        return false;
    }
    int64_t now = expect->now_s;
    return out->expires_at_s > now - leeway && out->issued_at_s <= now + leeway &&
           out->issued_at_s >= now - max_age && (!has_nbf || nbf <= now + leeway);
}

static bool oidc_claims_ok(const char *json, const JsonToken *t, size_t count, const OidcExpect *expect,
                           OidcClaims *out) {
    if (!oidc_claim_string(json, t, count, "iss", out->issuer, sizeof(out->issuer), true) ||
        strcmp(out->issuer, expect->issuer) != 0 || !oidc_audience_ok(json, t, count, expect->client_id) ||
        !oidc_nonce_ok(json, t, count, expect->nonce) || !oidc_times_ok(json, t, count, expect, out) ||
        !oidc_claim_string(json, t, count, "sub", out->subject, sizeof(out->subject), true) ||
        !oidc_claim_string(json, t, count, "email", out->email, sizeof(out->email), false) ||
        !oidc_claim_string(json, t, count, "name", out->name, sizeof(out->name), false) ||
        !oidc_claim_string(json, t, count, "preferred_username", out->preferred_username,
                           sizeof(out->preferred_username), false)) {
        return false;
    }
    int32_t verified = json_object_find(json, t, count, 0, "email_verified");
    out->is_email_verified = false;
    // Some providers send "true" as a string; only a real boolean counts.
    return verified < 0 || json_bool(json, &t[verified], &out->is_email_verified) == ERR_OK;
}

typedef struct {
    char header[OIDC_MAX_PART_BYTES];
    char payload[OIDC_MAX_PART_BYTES];
    uint8_t signature[OIDC_MAX_SIG_BYTES];
    JsonToken tokens[OIDC_JWT_TOKENS];
} JwtScratch;

static ErrCode oidc_verify_parts(const OidcJwks *jwks, const JwtParts *parts, size_t signed_len,
                                 const OidcExpect *expect, JwtScratch *s, OidcClaims *out) {
    size_t count = 0;
    char kid[OIDC_MAX_KID_BYTES + 1];
    OidcAlg alg = OIDC_ALG_EDDSA;
    if (oidc_decode_json(parts->header, parts->header_len, s->header, sizeof(s->header), s->tokens, &count) != ERR_OK ||
        !oidc_header_alg(s->header, s->tokens, count, &alg, kid) || !oidc_alg_is_available(alg)) {
        return ERR_AUTH_FAILED;
    }
    const OidcKey *key = oidc_select_key(jwks, alg, kid);
    size_t sig_len = 0;
    if (key == NULL || !oidc_b64url_decode(parts->signature, parts->signature_len, s->signature,
                                           sizeof(s->signature), &sig_len) ||
        !oidc_verify_signature(key, s->signature, sig_len, parts->header, signed_len)) {
        return ERR_AUTH_FAILED;  // The payload is not even looked at before this.
    }
    if (oidc_decode_json(parts->payload, parts->payload_len, s->payload, sizeof(s->payload), s->tokens, &count) !=
            ERR_OK ||
        !oidc_claims_ok(s->payload, s->tokens, count, expect, out)) {
        return ERR_AUTH_FAILED;
    }
    out->alg = alg;
    return ERR_OK;
}

ErrCode oidc_jwt_verify(const OidcJwks *jwks, const char *token, size_t len, const OidcExpect *expect,
                        OidcClaims *out_claims) {
    if (jwks == NULL || token == NULL || expect == NULL || out_claims == NULL || expect->issuer == NULL ||
        expect->client_id == NULL || expect->nonce == NULL || expect->nonce[0] == '\0' ||
        strlen(expect->nonce) > OIDC_MAX_NONCE_BYTES) {
        return ERR_INVALID_ARG;
    }
    if (len == 0 || len > OIDC_MAX_TOKEN_BYTES) {
        return ERR_AUTH_FAILED;
    }
    JwtParts parts = {0};
    if (!oidc_split(token, len, &parts)) {
        return ERR_AUTH_FAILED;
    }
    JwtScratch *scratch = calloc(1, sizeof(*scratch));
    if (scratch == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    OidcClaims claims = {0};
    size_t signed_len = parts.header_len + 1u + parts.payload_len;  // "header.payload"
    ErrCode err = oidc_verify_parts(jwks, &parts, signed_len, expect, scratch, &claims);
    sodium_memzero(scratch, sizeof(*scratch));
    free(scratch);
    scratch = NULL;
    if (err == ERR_OK) {
        *out_claims = claims;
    }
    sodium_memzero(&claims, sizeof(claims));
    return err;
}
