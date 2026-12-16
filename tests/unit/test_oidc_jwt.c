// Part 21: OpenID Connect ID token verification (src/crypto/oidc_jwt.c).
// Tokens are built here with real keys (libsodium Ed25519; OpenSSL RSA and
// P-256 when the build has OpenSSL) and then bent in every way a forged or
// replayed token could be.

#include <sodium.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crypto/oidc_jwt.h"
#include "test_util.h"

#ifdef CLACK_HAVE_OPENSSL
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#endif

#define NOW_S 1760000000LL
static const char ISSUER[] = "https://idp.example.com";
static const char CLIENT[] = "clack-hub";
static const char NONCE[] = "n-0S6_WzA2Mj";

// --- encoding helpers -------------------------------------------------------

static void b64url(const uint8_t *in, size_t len, char *out, size_t cap) {
    sodium_bin2base64(out, cap, in, len, sodium_base64_VARIANT_URLSAFE_NO_PADDING);
}

typedef bool (*Signer)(const void *key, const uint8_t *msg, size_t len, uint8_t *sig, size_t *sig_len);

typedef struct {
    char text[OIDC_MAX_TOKEN_BYTES * 2];
    size_t len;
} Token;

// header.payload.signature over the given JSON texts.
static void make_token(const char *header, const char *payload, Signer sign, const void *key, Token *out) {
    char h[1024], p[2048], s[1500];
    b64url((const uint8_t *)header, strlen(header), h, sizeof(h));
    b64url((const uint8_t *)payload, strlen(payload), p, sizeof(p));
    char signing_input[3200];
    int n = snprintf(signing_input, sizeof(signing_input), "%s.%s", h, p);
    CHECK(n > 0 && (size_t)n < sizeof(signing_input));
    uint8_t sig[1024];
    size_t sig_len = 0;
    CHECK(sign(key, (const uint8_t *)signing_input, (size_t)n, sig, &sig_len));
    b64url(sig, sig_len, s, sizeof(s));
    n = snprintf(out->text, sizeof(out->text), "%s.%s", signing_input, s);
    CHECK(n > 0 && (size_t)n < sizeof(out->text));
    out->len = (size_t)n;
}

typedef struct {
    const char *iss;
    const char *aud;       // Raw JSON value.
    const char *nonce;
    long long exp;
    long long iat;
    const char *extra;     // Raw JSON members appended (",\"nbf\":1"), or "".
} Claims;

static Claims good_claims(void) {
    Claims c = {.iss = ISSUER, .aud = "\"clack-hub\"", .nonce = NONCE, .exp = NOW_S + 300, .iat = NOW_S - 5,
                .extra = ""};
    return c;
}

static void claims_json(const Claims *c, char *out, size_t cap) {
    int n = snprintf(out, cap,
                     "{\"iss\":\"%s\",\"sub\":\"00u1abc\",\"aud\":%s,\"nonce\":\"%s\",\"exp\":%lld,\"iat\":%lld,"
                     "\"email\":\"ana@example.com\",\"email_verified\":true,\"name\":\"Ana\","
                     "\"preferred_username\":\"ana\"%s}",
                     c->iss, c->aud, c->nonce, c->exp, c->iat, c->extra);
    CHECK(n > 0 && (size_t)n < cap);
}

static OidcExpect expect_default(void) {
    OidcExpect e = {.issuer = ISSUER, .client_id = CLIENT, .nonce = NONCE, .now_s = NOW_S};
    return e;
}

static ErrCode verify(const OidcJwks *jwks, const Token *t) {
    OidcExpect e = expect_default();
    OidcClaims claims = {0};
    return oidc_jwt_verify(jwks, t->text, t->len, &e, &claims);
}

// --- Ed25519 ----------------------------------------------------------------

typedef struct {
    uint8_t pk[crypto_sign_PUBLICKEYBYTES];
    uint8_t sk[crypto_sign_SECRETKEYBYTES];
} EdKey;

static bool sign_ed25519(const void *key, const uint8_t *msg, size_t len, uint8_t *sig, size_t *sig_len) {
    const EdKey *k = key;
    unsigned long long n = 0;
    bool ok = crypto_sign_detached(sig, &n, msg, len, k->sk) == 0;
    *sig_len = (size_t)n;
    return ok;
}

static void ed_jwk(const EdKey *k, const char *kid, char *out, size_t cap) {
    char x[64];
    b64url(k->pk, sizeof(k->pk), x, sizeof(x));
    int n = snprintf(out, cap, "{\"kty\":\"OKP\",\"crv\":\"Ed25519\",\"kid\":\"%s\",\"x\":\"%s\"}", kid, x);
    CHECK(n > 0 && (size_t)n < cap);
}

static OidcJwks *jwks_from(const char *keys_json) {
    char doc[8192];
    int n = snprintf(doc, sizeof(doc), "{\"keys\":[%s]}", keys_json);
    CHECK(n > 0 && (size_t)n < sizeof(doc));
    OidcJwks *jwks = NULL;
    CHECK(oidc_jwks_parse(doc, (size_t)n, &jwks) == ERR_OK);
    return jwks;
}

static const char ED_HEADER[] = "{\"alg\":\"EdDSA\",\"typ\":\"JWT\",\"kid\":\"k1\"}";

static void make_ed_token(const EdKey *k, const Claims *c, Token *out) {
    char payload[1024];
    claims_json(c, payload, sizeof(payload));
    make_token(ED_HEADER, payload, sign_ed25519, k, out);
}

static void test_ed25519_valid(void) {
    EdKey k = {0};
    crypto_sign_keypair(k.pk, k.sk);
    char jwk[256];
    ed_jwk(&k, "k1", jwk, sizeof(jwk));
    OidcJwks *jwks = jwks_from(jwk);
    CHECK(oidc_jwks_count(jwks) == 1);

    Claims c = good_claims();
    Token t = {0};
    make_ed_token(&k, &c, &t);
    OidcExpect e = expect_default();
    OidcClaims claims = {0};
    CHECK(oidc_jwt_verify(jwks, t.text, t.len, &e, &claims) == ERR_OK);
    CHECK(strcmp(claims.subject, "00u1abc") == 0);
    CHECK(strcmp(claims.email, "ana@example.com") == 0);
    CHECK(claims.is_email_verified);
    CHECK(strcmp(claims.preferred_username, "ana") == 0);
    CHECK(claims.alg == OIDC_ALG_EDDSA);
    oidc_jwks_free(&jwks);
    CHECK(jwks == NULL);
}

static void test_tampering_refused(void) {
    EdKey k = {0};
    crypto_sign_keypair(k.pk, k.sk);
    char jwk[256];
    ed_jwk(&k, "k1", jwk, sizeof(jwk));
    OidcJwks *jwks = jwks_from(jwk);
    Claims c = good_claims();
    Token t = {0};
    make_ed_token(&k, &c, &t);

    // A changed signature byte.
    Token bad = t;
    bad.text[bad.len - 3] = (bad.text[bad.len - 3] == 'A') ? 'B' : 'A';
    CHECK(verify(jwks, &bad) == ERR_AUTH_FAILED);

    // A payload swapped for another (sub changed), the old signature kept.
    char payload[1024];
    claims_json(&c, payload, sizeof(payload));
    char *sub = strstr(payload, "00u1abc");
    CHECK(sub != NULL);
    sub[0] = '9';
    char h[256], p[2048];
    b64url((const uint8_t *)ED_HEADER, strlen(ED_HEADER), h, sizeof(h));
    b64url((const uint8_t *)payload, strlen(payload), p, sizeof(p));
    const char *old_sig = strrchr(t.text, '.') + 1;
    int n = snprintf(bad.text, sizeof(bad.text), "%s.%s.%s", h, p, old_sig);
    bad.len = (size_t)n;
    CHECK(verify(jwks, &bad) == ERR_AUTH_FAILED);

    // Signed by another key.
    EdKey other = {0};
    crypto_sign_keypair(other.pk, other.sk);
    make_ed_token(&other, &c, &bad);
    CHECK(verify(jwks, &bad) == ERR_AUTH_FAILED);

    // Shape: four parts, empty, oversize.
    n = snprintf(bad.text, sizeof(bad.text), "%s.x", t.text);
    bad.len = (size_t)n;
    CHECK(verify(jwks, &bad) == ERR_AUTH_FAILED);
    CHECK(oidc_jwt_verify(jwks, "", 0, &(OidcExpect){.issuer = ISSUER, .client_id = CLIENT, .nonce = NONCE},
                          &(OidcClaims){0}) == ERR_AUTH_FAILED);
    memset(bad.text, 'a', OIDC_MAX_TOKEN_BYTES + 1);
    bad.len = OIDC_MAX_TOKEN_BYTES + 1;
    CHECK(verify(jwks, &bad) == ERR_AUTH_FAILED);
    oidc_jwks_free(&jwks);
}

static void check_claims_refused(const EdKey *k, const OidcJwks *jwks, Claims c) {
    Token t = {0};
    make_ed_token(k, &c, &t);
    CHECK(verify(jwks, &t) == ERR_AUTH_FAILED);
}

static void test_claims_checked(void) {
    EdKey k = {0};
    crypto_sign_keypair(k.pk, k.sk);
    char jwk[256];
    ed_jwk(&k, "k1", jwk, sizeof(jwk));
    OidcJwks *jwks = jwks_from(jwk);

    Claims c = good_claims();
    c.iss = "https://idp.example.com/";  // Exact match only.
    check_claims_refused(&k, jwks, c);
    c = good_claims();
    c.aud = "\"someone-else\"";
    check_claims_refused(&k, jwks, c);
    c.aud = "[\"someone-else\",\"clack-hub\"]";  // Several audiences without azp.
    check_claims_refused(&k, jwks, c);
    c.aud = "[]";
    check_claims_refused(&k, jwks, c);
    c = good_claims();
    c.nonce = "n-0S6_WzA2Mk";  // A replayed token from another sign-in.
    check_claims_refused(&k, jwks, c);
    c = good_claims();
    c.exp = NOW_S - 120;  // Expired beyond the leeway.
    check_claims_refused(&k, jwks, c);
    c = good_claims();
    c.iat = NOW_S - 3600;  // Too old.
    check_claims_refused(&k, jwks, c);
    c = good_claims();
    c.iat = NOW_S + 3600;  // From the future.
    check_claims_refused(&k, jwks, c);
    c = good_claims();
    c.extra = ",\"nbf\":1760009999";
    check_claims_refused(&k, jwks, c);

    // A string "true" is not a verified email.
    Token t = {0};
    make_token(ED_HEADER, "{\"iss\":\"https://idp.example.com\",\"sub\":\"x\",\"aud\":\"clack-hub\","
                          "\"nonce\":\"n-0S6_WzA2Mj\",\"exp\":1760000300,\"iat\":1760000000,"
                          "\"email_verified\":\"true\"}",
               sign_ed25519, &k, &t);
    CHECK(verify(jwks, &t) == ERR_AUTH_FAILED);

    // Accepted variants: several audiences with azp, exp within the leeway.
    c = good_claims();
    c.aud = "[\"someone-else\",\"clack-hub\"]";
    c.extra = ",\"azp\":\"clack-hub\"";
    make_ed_token(&k, &c, &t);
    CHECK(verify(jwks, &t) == ERR_OK);
    c = good_claims();
    c.exp = NOW_S - 30;
    make_ed_token(&k, &c, &t);
    CHECK(verify(jwks, &t) == ERR_OK);

    // Missing sub.
    make_token(ED_HEADER, "{\"iss\":\"https://idp.example.com\",\"aud\":\"clack-hub\",\"nonce\":\"n-0S6_WzA2Mj\","
                          "\"exp\":1760000300,\"iat\":1760000000}",
               sign_ed25519, &k, &t);
    CHECK(verify(jwks, &t) == ERR_AUTH_FAILED);

    // A bad expectation is the caller's error, not an auth failure.
    OidcExpect e = expect_default();
    e.nonce = "";
    OidcClaims claims = {0};
    CHECK(oidc_jwt_verify(jwks, t.text, t.len, &e, &claims) == ERR_INVALID_ARG);
    oidc_jwks_free(&jwks);
}

static void test_algorithms_refused(void) {
    EdKey k = {0};
    crypto_sign_keypair(k.pk, k.sk);
    char jwk[256];
    ed_jwk(&k, "k1", jwk, sizeof(jwk));
    OidcJwks *jwks = jwks_from(jwk);
    Claims c = good_claims();
    char payload[1024];
    claims_json(&c, payload, sizeof(payload));
    Token t = {0};

    static const char *const HEADERS[] = {
        "{\"alg\":\"none\"}",
        "{\"alg\":\"HS256\",\"kid\":\"k1\"}",
        "{\"alg\":\"RS256\",\"kid\":\"k1\"}",  // Key type confusion: k1 is Ed25519.
        "{\"alg\":\"ES256\",\"kid\":\"k1\"}",
        "{\"alg\":\"EdDSA\",\"kid\":\"k1\",\"crit\":[\"exp\"]}",
        "{\"alg\":\"EdDSA\",\"kid\":\"k9\"}",  // Unknown kid with a kid present.
        "{\"typ\":\"JWT\"}",
        "[\"alg\",\"EdDSA\"]",
    };
    for (size_t i = 0; i < sizeof(HEADERS) / sizeof(HEADERS[0]); i++) {
        make_token(HEADERS[i], payload, sign_ed25519, &k, &t);
        if (verify(jwks, &t) != ERR_AUTH_FAILED) {
            fprintf(stderr, "    accepted header %s\n", HEADERS[i]);
        }
        CHECK(verify(jwks, &t) == ERR_AUTH_FAILED);
    }
    // No kid works when exactly one key fits.
    make_token("{\"alg\":\"EdDSA\"}", payload, sign_ed25519, &k, &t);
    CHECK(verify(jwks, &t) == ERR_OK);
    oidc_jwks_free(&jwks);
}

static void test_key_selection(void) {
    EdKey a = {0}, b = {0};
    crypto_sign_keypair(a.pk, a.sk);
    crypto_sign_keypair(b.pk, b.sk);
    char ja[256], jb[256], keys[600];
    ed_jwk(&a, "a", ja, sizeof(ja));
    ed_jwk(&b, "k1", jb, sizeof(jb));
    snprintf(keys, sizeof(keys), "%s,%s", ja, jb);
    OidcJwks *jwks = jwks_from(keys);
    CHECK(oidc_jwks_count(jwks) == 2);
    Claims c = good_claims();
    char payload[1024];
    claims_json(&c, payload, sizeof(payload));
    Token t = {0};
    make_ed_token(&b, &c, &t);  // kid k1 -> b.
    CHECK(verify(jwks, &t) == ERR_OK);
    make_ed_token(&a, &c, &t);  // kid k1 but signed by a.
    CHECK(verify(jwks, &t) == ERR_AUTH_FAILED);
    make_token("{\"alg\":\"EdDSA\"}", payload, sign_ed25519, &b, &t);  // Ambiguous without kid.
    CHECK(verify(jwks, &t) == ERR_AUTH_FAILED);
    oidc_jwks_free(&jwks);
}

static void test_jwks_parsing(void) {
    OidcJwks *jwks = NULL;
    const char *bad_docs[] = {
        "", "{", "[]", "{\"keys\":{}}", "{\"keys\":[]}",
        "{\"keys\":[{\"kty\":\"oct\",\"k\":\"c2VjcmV0\"}]}",                                   // HMAC secrets never.
        "{\"keys\":[{\"kty\":\"OKP\",\"crv\":\"X25519\",\"x\":\"AAAA\"}]}",                    // Not a signing curve.
        "{\"keys\":[{\"kty\":\"OKP\",\"crv\":\"Ed25519\",\"x\":\"AAAA\"}]}",                   // Short key.
        "{\"keys\":[{\"kty\":\"RSA\",\"n\":\"AQAB\",\"e\":\"AQAB\"}]}",                         // Tiny modulus.
    };
    for (size_t i = 0; i < sizeof(bad_docs) / sizeof(bad_docs[0]); i++) {
        CHECK(oidc_jwks_parse(bad_docs[i], strlen(bad_docs[i]), &jwks) != ERR_OK);
        CHECK(jwks == NULL);
    }
    // A JWK whose "alg" disagrees with its type is skipped, the rest kept.
    EdKey k = {0};
    crypto_sign_keypair(k.pk, k.sk);
    char x[64], doc[512];
    b64url(k.pk, sizeof(k.pk), x, sizeof(x));
    snprintf(doc, sizeof(doc),
             "{\"keys\":[{\"kty\":\"OKP\",\"crv\":\"Ed25519\",\"alg\":\"RS256\",\"x\":\"%s\"},"
             "{\"kty\":\"OKP\",\"crv\":\"Ed25519\",\"alg\":\"EdDSA\",\"x\":\"%s\"}]}",
             x, x);
    CHECK(oidc_jwks_parse(doc, strlen(doc), &jwks) == ERR_OK);
    CHECK(oidc_jwks_count(jwks) == 1);
    oidc_jwks_free(&jwks);
    char *huge = calloc(1, OIDC_MAX_JWKS_BYTES + 2);
    CHECK(huge != NULL);
    memset(huge, ' ', OIDC_MAX_JWKS_BYTES + 1);
    CHECK(oidc_jwks_parse(huge, OIDC_MAX_JWKS_BYTES + 1, &jwks) != ERR_OK);
    free(huge);
    oidc_jwks_free(&jwks);  // NULL-safe.
}

// --- RS256 / ES256 (OpenSSL) -------------------------------------------------

#ifdef CLACK_HAVE_OPENSSL
static bool sign_evp(const void *key, const uint8_t *msg, size_t len, uint8_t *sig, size_t *sig_len) {
    EVP_PKEY *pkey = (EVP_PKEY *)key;
    EVP_MD_CTX *md = EVP_MD_CTX_new();
    size_t cap = 1024;
    bool ok = md != NULL && EVP_DigestSignInit(md, NULL, EVP_sha256(), NULL, pkey) == 1 &&
              EVP_DigestSign(md, sig, &cap, msg, len) == 1;
    EVP_MD_CTX_free(md);
    *sig_len = cap;
    return ok;
}

// JWS ES256 signatures are r || s (64 bytes), not DER.
static bool sign_es256(const void *key, const uint8_t *msg, size_t len, uint8_t *sig, size_t *sig_len) {
    uint8_t der[128];
    size_t der_len = 0;
    if (!sign_evp(key, msg, len, der, &der_len)) {
        return false;
    }
    const uint8_t *p = der;
    ECDSA_SIG *es = d2i_ECDSA_SIG(NULL, &p, (long)der_len);
    const BIGNUM *r = NULL;
    const BIGNUM *s = NULL;
    ECDSA_SIG_get0(es, &r, &s);
    bool ok = es != NULL && BN_bn2binpad(r, sig, 32) == 32 && BN_bn2binpad(s, sig + 32, 32) == 32;
    ECDSA_SIG_free(es);
    *sig_len = 64;
    return ok;
}

static void bn_param_b64(EVP_PKEY *pkey, const char *name, size_t pad, char *out, size_t cap) {
    BIGNUM *bn = NULL;
    CHECK(EVP_PKEY_get_bn_param(pkey, name, &bn) == 1);
    uint8_t buf[1024];
    int n = (pad > 0) ? BN_bn2binpad(bn, buf, (int)pad) : BN_bn2bin(bn, buf);
    CHECK(n > 0);
    b64url(buf, (size_t)n, out, cap);
    BN_free(bn);
}

static void check_openssl_alg(EVP_PKEY *pkey, const char *jwk, const char *header, Signer sign) {
    OidcJwks *jwks = jwks_from(jwk);
    CHECK(oidc_jwks_count(jwks) == 1);
    Claims c = good_claims();
    char payload[1024];
    claims_json(&c, payload, sizeof(payload));
    Token t = {0};
    make_token(header, payload, sign, pkey, &t);
    CHECK(verify(jwks, &t) == ERR_OK);
    Token bad = t;
    bad.text[bad.len - 5] = (bad.text[bad.len - 5] == 'A') ? 'B' : 'A';
    CHECK(verify(jwks, &bad) == ERR_AUTH_FAILED);
    c.nonce = "other";
    claims_json(&c, payload, sizeof(payload));
    make_token(header, payload, sign, pkey, &t);
    CHECK(verify(jwks, &t) == ERR_AUTH_FAILED);
    oidc_jwks_free(&jwks);
}

static void test_rs256(void) {
    CHECK(oidc_alg_is_available(OIDC_ALG_RS256));
    EVP_PKEY *pkey = EVP_RSA_gen(2048);
    CHECK(pkey != NULL);
    char n[512], e[16], jwk[700];
    bn_param_b64(pkey, OSSL_PKEY_PARAM_RSA_N, 0, n, sizeof(n));
    bn_param_b64(pkey, OSSL_PKEY_PARAM_RSA_E, 0, e, sizeof(e));
    snprintf(jwk, sizeof(jwk), "{\"kty\":\"RSA\",\"kid\":\"r1\",\"alg\":\"RS256\",\"n\":\"%s\",\"e\":\"%s\"}", n, e);
    check_openssl_alg(pkey, jwk, "{\"alg\":\"RS256\",\"kid\":\"r1\"}", sign_evp);
    EVP_PKEY_free(pkey);
}

static void test_es256(void) {
    CHECK(oidc_alg_is_available(OIDC_ALG_ES256));
    // EVP_EC_gen is a variadic macro that trips -Wstring-conversion.
    EVP_PKEY *pkey = NULL;
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
    CHECK(ctx != NULL && EVP_PKEY_keygen_init(ctx) == 1 && EVP_PKEY_CTX_set_group_name(ctx, "P-256") == 1 &&
          EVP_PKEY_generate(ctx, &pkey) == 1);
    EVP_PKEY_CTX_free(ctx);
    CHECK(pkey != NULL);
    char x[64], y[64], jwk[300];
    bn_param_b64(pkey, OSSL_PKEY_PARAM_EC_PUB_X, 32, x, sizeof(x));
    bn_param_b64(pkey, OSSL_PKEY_PARAM_EC_PUB_Y, 32, y, sizeof(y));
    snprintf(jwk, sizeof(jwk), "{\"kty\":\"EC\",\"crv\":\"P-256\",\"kid\":\"e1\",\"x\":\"%s\",\"y\":\"%s\"}", x, y);
    check_openssl_alg(pkey, jwk, "{\"alg\":\"ES256\",\"kid\":\"e1\"}", sign_es256);
    EVP_PKEY_free(pkey);
}
#endif

int main(void) {
    if (sodium_init() < 0) {
        return 1;
    }
    RUN_TEST(test_ed25519_valid);
    RUN_TEST(test_tampering_refused);
    RUN_TEST(test_claims_checked);
    RUN_TEST(test_algorithms_refused);
    RUN_TEST(test_key_selection);
    RUN_TEST(test_jwks_parsing);
#ifdef CLACK_HAVE_OPENSSL
    RUN_TEST(test_rs256);
    RUN_TEST(test_es256);
#endif
    return test_finish("oidc_jwt");
}
