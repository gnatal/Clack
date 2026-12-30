#include "enterprise/saml/saml_signature.h"

#include <openssl/bio.h>
#include <openssl/bn.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <stdlib.h>
#include <string.h>

#include "crypto/crypto.h"
#include "enterprise/saml/saml_xml.h"

#define SAML_MIN_RSA_BITS      2048
#define SAML_MAX_RSA_BITS      8192
#define SAML_P256_BITS         256
#define SAML_MAX_SIG_BYTES     1024u
#define SAML_SIG_TEXT_BYTES    2048u
#define SAML_EC_COORD_BYTES    32
#define SAML_EC_DER_BYTES      80
#define SAML_MAX_URI_BYTES     256u

#define SAML_URI_ENVELOPED     SAML_NS_DSIG "enveloped-signature"

typedef struct {
    const char *uri;
    const char *digest;
    const char *key_type;
} SamlAlgorithm;

struct SamlKeys {
    EVP_PKEY *keys[SAML_MAX_KEYS];
    size_t count;
};

static const SamlAlgorithm SIGNATURE_METHODS[] = {
    {"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256", "SHA256", "RSA"},
    {"http://www.w3.org/2001/04/xmldsig-more#rsa-sha384", "SHA384", "RSA"},
    {"http://www.w3.org/2001/04/xmldsig-more#rsa-sha512", "SHA512", "RSA"},
    {"http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256", "SHA256", "EC"},
};

static const SamlAlgorithm DIGEST_METHODS[] = {
    {"http://www.w3.org/2001/04/xmlenc#sha256", "SHA256", NULL},
    {"http://www.w3.org/2001/04/xmldsig-more#sha384", "SHA384", NULL},
    {"http://www.w3.org/2001/04/xmlenc#sha512", "SHA512", NULL},
};

static int saml_no_passphrase(char *buf, int size, int is_writing, void *ctx) {
    (void)buf;
    (void)size;
    (void)is_writing;
    (void)ctx;
    return -1;
}

static bool saml_key_is_strong(EVP_PKEY *key) {
    if (EVP_PKEY_is_a(key, "RSA") == 1) {
        return EVP_PKEY_get_bits(key) >= SAML_MIN_RSA_BITS && EVP_PKEY_get_bits(key) <= SAML_MAX_RSA_BITS;
    }
    char group[32] = {0};
    size_t len = 0;
    return EVP_PKEY_is_a(key, "EC") == 1 && EVP_PKEY_get_bits(key) == SAML_P256_BITS &&
           EVP_PKEY_get_group_name(key, group, sizeof(group), &len) == 1 && strcmp(group, "prime256v1") == 0;
}

ErrCode saml_keys_parse(StrSlice pem, SamlKeys **out_keys) {
    if (pem.ptr == NULL || out_keys == NULL || pem.len == 0 || pem.len > SAML_MAX_PEM_BYTES) {
        return ERR_INVALID_ARG;
    }
    SamlKeys *keys = calloc(1, sizeof(*keys));
    BIO *bio = BIO_new_mem_buf(pem.ptr, (int)pem.len);
    ErrCode err = (keys != NULL && bio != NULL) ? ERR_OK : ERR_OUT_OF_MEMORY;
    X509 *cert = (err == ERR_OK) ? PEM_read_bio_X509(bio, NULL, saml_no_passphrase, NULL) : NULL;
    while (cert != NULL && err == ERR_OK) {
        EVP_PKEY *key = X509_get_pubkey(cert);
        X509_free(cert);
        cert = NULL;
        if (key == NULL || !saml_key_is_strong(key) || keys->count == SAML_MAX_KEYS) {
            EVP_PKEY_free(key);
            err = ERR_UNSUPPORTED_FORMAT;
            break;
        }
        keys->keys[keys->count++] = key;
        cert = PEM_read_bio_X509(bio, NULL, saml_no_passphrase, NULL);
    }
    BIO_free(bio);
    if (err == ERR_OK && keys->count == 0) {
        err = ERR_UNSUPPORTED_FORMAT;
    }
    if (err != ERR_OK) {
        saml_keys_free(&keys);
        return err;
    }
    *out_keys = keys;
    return ERR_OK;
}

size_t saml_keys_count(const SamlKeys *keys) {
    return (keys != NULL) ? keys->count : 0u;
}

void saml_keys_free(SamlKeys **keys) {
    if (keys == NULL || *keys == NULL) {
        return;
    }
    for (size_t i = 0; i < (*keys)->count; i++) {
        EVP_PKEY_free((*keys)->keys[i]);
        (*keys)->keys[i] = NULL;
    }
    free(*keys);
    *keys = NULL;
}

static const SamlAlgorithm *saml_find_algorithm(const xmlNode *node, const SamlAlgorithm *table, size_t count) {
    char uri[SAML_MAX_URI_BYTES];
    if (!saml_xml_attribute(node, "Algorithm", uri, sizeof(uri))) {
        return NULL;
    }
    for (size_t i = 0; i < count; i++) {
        if (strcmp(uri, table[i].uri) == 0) {
            return &table[i];
        }
    }
    return NULL;
}

static bool saml_read_c14n(const xmlNode *node, char prefixes[SAML_MAX_URI_BYTES]) {
    prefixes[0] = '\0';
    if (!saml_xml_attribute_is(node, "Algorithm", SAML_NS_EXC_C14N)) {
        return false;
    }
    const xmlNode *child = saml_xml_first_child(node);
    if (child == NULL) {
        return true;
    }
    return saml_xml_is(child, SAML_NS_EXC_C14N, "InclusiveNamespaces") && saml_xml_next(child) == NULL &&
           saml_xml_attribute(child, "PrefixList", prefixes, SAML_MAX_URI_BYTES);
}

static bool saml_read_transforms(const xmlNode *reference, char prefixes[SAML_MAX_URI_BYTES]) {
    const xmlNode *transforms = saml_xml_first_child(reference);
    if (!saml_xml_is(transforms, SAML_NS_DSIG, "Transforms")) {
        return false;
    }
    const xmlNode *enveloped = saml_xml_first_child(transforms);
    const xmlNode *c14n = saml_xml_next(enveloped);
    return saml_xml_is(enveloped, SAML_NS_DSIG, "Transform") && saml_xml_is(c14n, SAML_NS_DSIG, "Transform") &&
           saml_xml_next(c14n) == NULL && saml_xml_first_child(enveloped) == NULL &&
           saml_xml_attribute_is(enveloped, "Algorithm", SAML_URI_ENVELOPED) && saml_read_c14n(c14n, prefixes);
}

static ErrCode saml_digest_sink(void *ctx, const char *data, size_t len) {
    return (EVP_DigestUpdate(ctx, data, len) == 1) ? ERR_OK : ERR_CRYPTO;
}

static bool saml_digest(const xmlNode *root, const xmlNode *excluded, const char *prefixes, const char *digest,
                        uint8_t out[EVP_MAX_MD_SIZE], unsigned int *out_len) {
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    const EVP_MD *md = EVP_get_digestbyname(digest);
    bool is_ok = ctx != NULL && md != NULL && EVP_DigestInit_ex(ctx, md, NULL) == 1 &&
                 saml_xml_canonicalize(root, excluded, prefixes, saml_digest_sink, ctx) == ERR_OK &&
                 EVP_DigestFinal_ex(ctx, out, out_len) == 1;
    EVP_MD_CTX_free(ctx);
    return is_ok;
}

static bool saml_node_base64(const xmlNode *node, uint8_t *out, size_t cap, size_t *out_len) {
    char text[SAML_SIG_TEXT_BYTES];
    return saml_xml_text(node, text, sizeof(text)) &&
           crypto_base64_decode(str_from_cstr(text), out, cap, out_len) == ERR_OK;
}

static bool saml_reference_matches(const xmlNode *reference, const xmlNode *signature,
                                   const xmlNode *signed_element) {
    char uri[SAML_MAX_URI_BYTES];
    char id[SAML_MAX_URI_BYTES];
    char prefixes[SAML_MAX_URI_BYTES];
    if (!saml_xml_attribute(reference, "URI", uri, sizeof(uri)) || uri[0] != '#' ||
        !saml_xml_attribute(signed_element, "ID", id, sizeof(id)) || strcmp(uri + 1, id) != 0 ||
        !saml_read_transforms(reference, prefixes)) {
        return false;
    }
    const xmlNode *method = saml_xml_next(saml_xml_first_child(reference));
    const xmlNode *value = saml_xml_next(method);
    if (!saml_xml_is(method, SAML_NS_DSIG, "DigestMethod") || !saml_xml_is(value, SAML_NS_DSIG, "DigestValue") ||
        saml_xml_next(value) != NULL) {
        return false;
    }
    const SamlAlgorithm *algorithm =
        saml_find_algorithm(method, DIGEST_METHODS, sizeof(DIGEST_METHODS) / sizeof(DIGEST_METHODS[0]));
    uint8_t expected[EVP_MAX_MD_SIZE];
    uint8_t actual[EVP_MAX_MD_SIZE];
    size_t expected_len = 0;
    unsigned int actual_len = 0;
    return algorithm != NULL && saml_node_base64(value, expected, sizeof(expected), &expected_len) &&
           saml_digest(signed_element, signature, prefixes, algorithm->digest, actual, &actual_len) &&
           expected_len == actual_len && crypto_bytes_equal(expected, actual, actual_len);
}

static bool saml_ecdsa_to_der(const uint8_t *sig, size_t len, uint8_t der[SAML_EC_DER_BYTES], size_t *out_len) {
    if (len != 2u * (size_t)SAML_EC_COORD_BYTES) {
        return false;
    }
    ECDSA_SIG *pair = ECDSA_SIG_new();
    BIGNUM *r = BN_bin2bn(sig, SAML_EC_COORD_BYTES, NULL);
    BIGNUM *s = BN_bin2bn(sig + SAML_EC_COORD_BYTES, SAML_EC_COORD_BYTES, NULL);
    bool is_owned = pair != NULL && r != NULL && s != NULL && ECDSA_SIG_set0(pair, r, s) == 1;
    if (!is_owned) {
        BN_free(r);
        BN_free(s);
    }
    int n = is_owned ? i2d_ECDSA_SIG(pair, NULL) : -1;
    bool is_ok = n > 0 && n <= SAML_EC_DER_BYTES;
    if (is_ok) {
        uint8_t *at = der;
        *out_len = (size_t)i2d_ECDSA_SIG(pair, &at);
    }
    ECDSA_SIG_free(pair);
    return is_ok;
}

static bool saml_key_verifies(EVP_PKEY *key, const char *digest, const uint8_t *hash, size_t hash_len,
                              const uint8_t *sig, size_t sig_len) {
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new(key, NULL);
    bool is_valid = ctx != NULL && EVP_PKEY_verify_init(ctx) == 1 &&
                    EVP_PKEY_CTX_set_signature_md(ctx, EVP_get_digestbyname(digest)) == 1 &&
                    EVP_PKEY_verify(ctx, sig, sig_len, hash, hash_len) == 1;
    EVP_PKEY_CTX_free(ctx);
    return is_valid;
}

static bool saml_signed_info_verifies(const xmlNode *info, const xmlNode *value, const SamlKeys *keys) {
    char prefixes[SAML_MAX_URI_BYTES];
    const xmlNode *c14n = saml_xml_first_child(info);
    const xmlNode *method = saml_xml_next(c14n);
    if (!saml_xml_is(c14n, SAML_NS_DSIG, "CanonicalizationMethod") || !saml_read_c14n(c14n, prefixes) ||
        !saml_xml_is(method, SAML_NS_DSIG, "SignatureMethod")) {
        return false;
    }
    const SamlAlgorithm *algorithm =
        saml_find_algorithm(method, SIGNATURE_METHODS, sizeof(SIGNATURE_METHODS) / sizeof(SIGNATURE_METHODS[0]));
    uint8_t sig[SAML_MAX_SIG_BYTES];
    uint8_t der[SAML_EC_DER_BYTES];
    uint8_t hash[EVP_MAX_MD_SIZE];
    size_t sig_len = 0;
    unsigned int hash_len = 0;
    if (algorithm == NULL || !saml_node_base64(value, sig, sizeof(sig), &sig_len) ||
        !saml_digest(info, NULL, prefixes, algorithm->digest, hash, &hash_len)) {
        return false;
    }
    const uint8_t *checked = sig;
    if (strcmp(algorithm->key_type, "EC") == 0) {
        if (!saml_ecdsa_to_der(sig, sig_len, der, &sig_len)) {
            return false;
        }
        checked = der;
    }
    for (size_t i = 0; i < keys->count; i++) {
        if (EVP_PKEY_is_a(keys->keys[i], algorithm->key_type) == 1 &&
            saml_key_verifies(keys->keys[i], algorithm->digest, hash, hash_len, checked, sig_len)) {
            return true;
        }
    }
    return false;
}

bool saml_signature_verify(const xmlNode *signature, const xmlNode *signed_element, const SamlKeys *keys) {
    const xmlNode *info = saml_xml_first_child(signature);
    const xmlNode *value = saml_xml_next(info);
    if (signature == NULL || signature->parent != signed_element || !saml_xml_is(info, SAML_NS_DSIG, "SignedInfo") ||
        !saml_xml_is(value, SAML_NS_DSIG, "SignatureValue")) {
        return false;
    }
    const xmlNode *reference = saml_xml_next(saml_xml_next(saml_xml_first_child(info)));
    return saml_xml_is(reference, SAML_NS_DSIG, "Reference") && saml_xml_next(reference) == NULL &&
           saml_signed_info_verifies(info, value, keys) &&
           saml_reference_matches(reference, signature, signed_element);
}
