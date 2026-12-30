#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "crypto/crypto.h"
#include "enterprise/saml/saml_claims.h"
#include "enterprise/saml/saml_response.h"
#include "enterprise/saml/saml_xml.h"

#define FUZZ_SAML_NOW_S 1798640460

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static const char CERTIFICATE[] =
    "-----BEGIN CERTIFICATE-----\n"
    "MIICmTCCAYECBgGix1M0szANBgkqhkiG9w0BAQsFADAQMQ4wDAYDVQQDDAVjbGFj\n"
    "azAeFw0yNjEyMzAxNDE5MDhaFw0zNjEyMzAxNDIwNDhaMBAxDjAMBgNVBAMMBWNs\n"
    "YWNrMIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAmD+Pn/VC+EU8h72+\n"
    "o6x4QeZEWTfIjzUefq2mIc+ePkvRU/WEeyVlYdILoipeFa09FImpn/e6/H5cUPtz\n"
    "Ga3XH7/A3x9oZxpxXbmgc46B2kaNt5DJLD1znB/cYMToFnywhYl1X9vaWHc8TnY8\n"
    "+izxtcPw/i3KZtimfnAXq/ZVBqoe3BDAdDvA117qjmJvuQUfJZgquxMgd0gj3jn3\n"
    "qY2l8ecVMXFO/8byCXwOWzfcr3CpeSsk+Kj9KjhfC5H1qVJ9kxkF6pVJ2u6ZRPRr\n"
    "NsTeEWsDi7ygYi9ZeNI2FTrj8w/KTZ6bY6jej7dSD36Pcm6QVpCsXtd5zjW2clT9\n"
    "7gFs6wIDAQABMA0GCSqGSIb3DQEBCwUAA4IBAQBA3j5shrTGB0RbXKbn+zDC9Cho\n"
    "aWySLSkP1lZsEha78iRA5dP7EbVGWJa4oGntkkoE9RVdAG8hiM0vpgtcDLhXl5py\n"
    "ctbWQhdr8FX9OJrqbSohaRRb0oij4aeOZ6YA1re5ZhNO49BY3lRW47QZ+bWszL00\n"
    "0EyxinyF5vu6hCIog1m7hcVaB4C4pZsZ2aPaYYH6YVMqn2T/cDTsUnlhwDCpoxFR\n"
    "OofSEQUHXDcvAxAVKNdqL2ueIgaZ1tDZKsJsaPBI8LG7sZ+8pA7jx/0scVIn0tKZ\n"
    "CX71KlECFMa7GLxUV/f3bgwGjkHkNDf9gLStsF4aAK+c+Hl3PSRGmuh40SVa\n"
    "-----END CERTIFICATE-----\n";

static SamlKeys *g_keys;

static const SamlExpect EXPECT = {
    .idp_entity_id = "http://127.0.0.1:18080/realms/clack",
    .sp_entity_id = "https://chat.example.com/saml",
    .acs_url = "http://127.0.0.1:19400/saml/acs",
    .request_id = "_Iojw-QZocrUkSQHRjmU1bXXcuC9eBCW8OsuNV7_gPVw",
    .now_s = FUZZ_SAML_NOW_S,
};

static void fuzz_saml_shutdown(void) {
    saml_keys_free(&g_keys);
}

static void fuzz_saml_check_identity(const SamlIdentity *identity) {
    bool is_sane = memchr(identity->subject, '\0', sizeof(identity->subject)) != NULL &&
                   memchr(identity->email, '\0', sizeof(identity->email)) != NULL && identity->subject[0] != '\0' &&
                   !str_has_control_chars(str_from_cstr(identity->subject), false) &&
                   !str_has_control_chars(str_from_cstr(identity->email), false);
    if (!is_sane) {
        __builtin_trap();
    }
}

static void fuzz_saml_signed(StrSlice xml) {
    static const char REAL_SUBJECT[] = "G-c1afe021-ba2e-4311-8b11-4435724da0ef";
    SamlIdentity identity = {0};
    const char *reason = NULL;
    if (saml_response_verify(xml, g_keys, &EXPECT, &identity, &reason) == ERR_OK &&
        strcmp(identity.subject, REAL_SUBJECT) != 0) {
        __builtin_trap();
    }
}

static void fuzz_saml_claims(StrSlice xml) {
    xmlDoc *doc = NULL;
    if (saml_xml_parse(xml, &doc) != ERR_OK) {
        return;
    }
    const xmlNode *root = xmlDocGetRootElement(doc);
    const xmlNode *assertion = saml_xml_only_child(root, SAML_NS_ASSERTION, "Assertion");
    SamlIdentity identity = {0};
    if (assertion != NULL && saml_claims_check(root, assertion, &EXPECT, &identity) == NULL) {
        fuzz_saml_check_identity(&identity);
    }
    xmlFreeDoc(doc);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (g_keys == NULL) {
        if (crypto_init() != ERR_OK || saml_keys_parse(str_from_cstr(CERTIFICATE), &g_keys) != ERR_OK) {
            __builtin_trap();
        }
        (void)atexit(fuzz_saml_shutdown);
    }
    StrSlice xml = str_make((const char *)data, size);
    fuzz_saml_signed(xml);
    fuzz_saml_claims(xml);
    SamlKeys *keys = NULL;
    if (saml_keys_parse(xml, &keys) == ERR_OK && saml_keys_count(keys) == 0) {
        __builtin_trap();
    }
    saml_keys_free(&keys);
    return 0;
}
