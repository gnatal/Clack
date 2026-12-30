#ifndef CLACK_TESTS_SAML_SIGNER_H
#define CLACK_TESTS_SAML_SIGNER_H

#include <openssl/bio.h>
#include <openssl/bn.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "crypto/crypto.h"
#include "platform/plat_time.h"
#include "test_util.h"

#define SIGNER_DOC_BYTES  16384u
#define SIGNER_PEM_BYTES  4096u
#define SIGNER_TIME_BYTES 32u

#define SIGNER_RSA_SHA256   "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256"
#define SIGNER_RSA_SHA512   "http://www.w3.org/2001/04/xmldsig-more#rsa-sha512"
#define SIGNER_RSA_SHA1     "http://www.w3.org/2000/09/xmldsig#rsa-sha1"
#define SIGNER_ECDSA_SHA256 "http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256"
#define SIGNER_C14N         "http://www.w3.org/2001/10/xml-exc-c14n#"
#define SIGNER_PERSISTENT   "urn:oasis:names:tc:SAML:2.0:nameid-format:persistent"

typedef struct {
    EVP_PKEY *key;
    char pem[SIGNER_PEM_BYTES];
} SamlSigner;

typedef struct {
    const char *idp;
    const char *audience;
    const char *acs_url;
    const char *request_id;
    const char *subject;
    const char *email;
    const char *format;
    const char *status;
    const char *method;
    const char *c14n;
    const char *digest;
    const char *extra_condition;
    const char *extra_assertion;
    int64_t now_s;
    int64_t lifetime_s;
    bool omit_authn_statement;
    bool sign_assertion;
    bool sign_response;
} SamlDoc;

static inline void signer_open(SamlSigner *signer, EVP_PKEY *key) {
    signer->key = key;
    X509 *cert = X509_new();
    CHECK(key != NULL && cert != NULL);
    CHECK(ASN1_INTEGER_set(X509_get_serialNumber(cert), 1) == 1);
    CHECK(X509_gmtime_adj(X509_getm_notBefore(cert), 0) != NULL);
    CHECK(X509_gmtime_adj(X509_getm_notAfter(cert), 3600) != NULL);
    CHECK(X509_set_pubkey(cert, key) == 1);
    CHECK(X509_sign(cert, key, EVP_sha256()) > 0);
    BIO *bio = BIO_new(BIO_s_mem());
    CHECK(PEM_write_bio_X509(bio, cert) == 1);
    int n = BIO_read(bio, signer->pem, (int)sizeof(signer->pem) - 1);
    CHECK(n > 0);
    signer->pem[(n > 0) ? n : 0] = '\0';
    BIO_free(bio);
    X509_free(cert);
}

static inline void signer_close(SamlSigner *signer) {
    EVP_PKEY_free(signer->key);
    signer->key = NULL;
}

static inline const EVP_MD *signer_md(const char *method) {
    size_t len = strlen(method);
    if (len > 6u && strcmp(method + len - 6u, "sha512") == 0) {
        return EVP_sha512();
    }
    return (strcmp(method, SIGNER_RSA_SHA1) == 0) ? EVP_sha1() : EVP_sha256();
}

static inline void signer_encode(const uint8_t *data, size_t len, char *out, size_t cap) {
    CHECK(crypto_base64_encode(bytes_make(data, len), out, cap) == ERR_OK);
}

static inline void signer_digest(const char *text, const char *uri, char *out, size_t cap) {
    uint8_t hash[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    CHECK(EVP_Digest(text, strlen(text), hash, &len, signer_md(uri), NULL) == 1);
    signer_encode(hash, len, out, cap);
}

static inline size_t signer_raw_ecdsa(uint8_t *sig, size_t len) {
    const uint8_t *at = sig;
    ECDSA_SIG *pair = d2i_ECDSA_SIG(NULL, &at, (long)len);
    CHECK(pair != NULL);
    uint8_t raw[64];
    CHECK(BN_bn2binpad(ECDSA_SIG_get0_r(pair), raw, 32) == 32);
    CHECK(BN_bn2binpad(ECDSA_SIG_get0_s(pair), raw + 32, 32) == 32);
    memcpy(sig, raw, sizeof(raw));
    ECDSA_SIG_free(pair);
    return sizeof(raw);
}

static inline void signer_value(const SamlSigner *signer, const char *method, const char *text, char *out, size_t cap) {
    uint8_t sig[1024];
    size_t len = sizeof(sig);
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    CHECK(EVP_DigestSignInit(ctx, NULL, signer_md(method), NULL, signer->key) == 1);
    CHECK(EVP_DigestSign(ctx, sig, &len, (const uint8_t *)text, strlen(text)) == 1);
    EVP_MD_CTX_free(ctx);
    if (EVP_PKEY_is_a(signer->key, "EC") == 1) {
        len = signer_raw_ecdsa(sig, len);
    }
    signer_encode(sig, len, out, cap);
}

static inline void signer_signature(const SamlSigner *signer, const SamlDoc *doc, const char *id, const char *content,
                                    char *out, size_t cap) {
    char digest[128];
    char body[2048];
    char info[2300];
    char value[1500];
    signer_digest(content, doc->digest, digest, sizeof(digest));
    int n = snprintf(body, sizeof(body),
                     "<ds:CanonicalizationMethod Algorithm=\"%s\"></ds:CanonicalizationMethod>"
                     "<ds:SignatureMethod Algorithm=\"%s\"></ds:SignatureMethod><ds:Reference URI=\"#%s\"><ds:Transforms>"
                     "<ds:Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"></ds:Transform>"
                     "<ds:Transform Algorithm=\"%s\"></ds:Transform></ds:Transforms>"
                     "<ds:DigestMethod Algorithm=\"%s\"></ds:DigestMethod><ds:DigestValue>%s</ds:DigestValue>"
                     "</ds:Reference></ds:SignedInfo>",
                     doc->c14n, doc->method, id, doc->c14n, doc->digest, digest);
    CHECK(n > 0 && (size_t)n < sizeof(body));
    snprintf(info, sizeof(info), "<ds:SignedInfo xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\">%s", body);
    signer_value(signer, doc->method, info, value, sizeof(value));
    n = snprintf(out, cap,
                 "<ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo>%s"
                 "<ds:SignatureValue>%s</ds:SignatureValue></ds:Signature>",
                 body, value);
    CHECK(n > 0 && (size_t)n < cap);
}

static inline void signer_time(int64_t at_s, char out[SIGNER_TIME_BYTES]) {
    struct tm tm = {0};
    CHECK(plat_gmtime((time_t)at_s, &tm));
    CHECK(strftime(out, SIGNER_TIME_BYTES, "%Y-%m-%dT%H:%M:%SZ", &tm) > 0);
}

static inline void signer_assertion(const SamlSigner *signer, const SamlDoc *doc, char *out, size_t cap) {
    char now[SIGNER_TIME_BYTES];
    char end[SIGNER_TIME_BYTES];
    char head[512];
    char tail[4096];
    char statement[512] = {0};
    char signature[6000] = {0};
    char content[5000];
    signer_time(doc->now_s, now);
    signer_time(doc->now_s + doc->lifetime_s, end);
    if (!doc->omit_authn_statement) {
        snprintf(statement, sizeof(statement),
                 "<saml:AuthnStatement AuthnInstant=\"%s\"><saml:AuthnContext><saml:AuthnContextClassRef>"
                 "urn:oasis:names:tc:SAML:2.0:ac:classes:Password</saml:AuthnContextClassRef></saml:AuthnContext>"
                 "</saml:AuthnStatement>",
                 now);
    }
    snprintf(head, sizeof(head),
             "<saml:Assertion xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\" ID=\"_a1\" IssueInstant=\"%s\" "
             "Version=\"2.0\"><saml:Issuer>%s</saml:Issuer>",
             now, doc->idp);
    int n = snprintf(tail, sizeof(tail),
                     "<saml:Subject><saml:NameID Format=\"%s\">%s</saml:NameID><saml:SubjectConfirmation "
                     "Method=\"urn:oasis:names:tc:SAML:2.0:cm:bearer\"><saml:SubjectConfirmationData InResponseTo=\"%s\" "
                     "NotOnOrAfter=\"%s\" Recipient=\"%s\"></saml:SubjectConfirmationData></saml:SubjectConfirmation>"
                     "</saml:Subject><saml:Conditions NotBefore=\"%s\" NotOnOrAfter=\"%s\"><saml:AudienceRestriction>"
                     "<saml:Audience>%s</saml:Audience></saml:AudienceRestriction>%s</saml:Conditions>%s"
                     "<saml:AttributeStatement><saml:Attribute Name=\"email\"><saml:AttributeValue>%s"
                     "</saml:AttributeValue></saml:Attribute></saml:AttributeStatement>%s</saml:Assertion>",
                     doc->format, doc->subject, doc->request_id, end, doc->acs_url, now, end, doc->audience,
                     doc->extra_condition, statement, doc->email, doc->extra_assertion);
    CHECK(n > 0 && (size_t)n < sizeof(tail));
    snprintf(content, sizeof(content), "%s%s", head, tail);
    if (doc->sign_assertion) {
        signer_signature(signer, doc, "_a1", content, signature, sizeof(signature));
    }
    n = snprintf(out, cap, "%s%s%s", head, signature, tail);
    CHECK(n > 0 && (size_t)n < cap);
}

static inline void signer_response(const SamlSigner *signer, const SamlDoc *doc, char out[SIGNER_DOC_BYTES]) {
    static char assertion[12000];
    static char content[SIGNER_DOC_BYTES];
    char now[SIGNER_TIME_BYTES];
    char head[1024];
    char status[256];
    char signature[6000] = {0};
    signer_time(doc->now_s, now);
    signer_assertion(signer, doc, assertion, sizeof(assertion));
    snprintf(head, sizeof(head),
             "<samlp:Response xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\" Destination=\"%s\" ID=\"_r1\" "
             "InResponseTo=\"%s\" IssueInstant=\"%s\" Version=\"2.0\">",
             doc->acs_url, doc->request_id, now);
    snprintf(status, sizeof(status), "<samlp:Status><samlp:StatusCode Value=\"%s\"></samlp:StatusCode></samlp:Status>",
             doc->status);
    int n = snprintf(content, sizeof(content), "%s%s%s</samlp:Response>", head, status, assertion);
    CHECK(n > 0 && (size_t)n < sizeof(content));
    if (doc->sign_response) {
        signer_signature(signer, doc, "_r1", content, signature, sizeof(signature));
    }
    n = snprintf(out, SIGNER_DOC_BYTES, "%s%s%s%s</samlp:Response>", head, signature, status, assertion);
    CHECK(n > 0 && (size_t)n < SIGNER_DOC_BYTES);
}

static inline SamlDoc signer_doc(int64_t now_s) {
    return (SamlDoc){
        .idp = "https://idp.example.com/saml",
        .audience = "https://chat.example.com/saml",
        .acs_url = "https://chat.example.com/saml/acs",
        .request_id = "_request-1",
        .subject = "sub-ana",
        .email = "Ana@Example.com",
        .format = SIGNER_PERSISTENT,
        .status = "urn:oasis:names:tc:SAML:2.0:status:Success",
        .method = SIGNER_RSA_SHA256,
        .c14n = SIGNER_C14N,
        .digest = "http://www.w3.org/2001/04/xmlenc#sha256",
        .extra_condition = "",
        .extra_assertion = "",
        .now_s = now_s,
        .lifetime_s = 300,
        .sign_assertion = true,
    };
}

#endif
