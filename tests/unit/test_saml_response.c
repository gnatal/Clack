#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "enterprise/saml/saml_claims.h"
#include "enterprise/saml/saml_request.h"
#include "enterprise/saml/saml_response.h"
#include "enterprise/saml/saml_xml.h"
#include "saml_signer.h"

#ifndef CLACK_FIXTURE_DIR
#error "CLACK_FIXTURE_DIR must point at tests/fixtures"
#endif

#define NOW_S      1798640460
#define FLIP_STEP  5u

static SamlSigner g_rsa;
static SamlSigner g_other;
static SamlSigner g_ec;
static char g_xml[SIGNER_DOC_BYTES];

static ErrCode verify_with(const char *pem, const char *xml, size_t len, const SamlExpect *expect, SamlIdentity *out,
                           const char **reason) {
    SamlKeys *keys = NULL;
    CHECK(saml_keys_parse(str_from_cstr(pem), &keys) == ERR_OK);
    ErrCode err = saml_response_verify(str_make(xml, len), keys, expect, out, reason);
    CHECK((err == ERR_OK) == (*reason == NULL));
    saml_keys_free(&keys);
    CHECK(keys == NULL);
    return err;
}

static SamlExpect default_expect(void) {
    SamlDoc doc = signer_doc(NOW_S);
    return (SamlExpect){.idp_entity_id = doc.idp, .sp_entity_id = doc.audience, .acs_url = doc.acs_url,
                        .request_id = doc.request_id, .now_s = NOW_S};
}

static ErrCode verify_text(const char *pem, const char *xml, SamlIdentity *out) {
    SamlExpect expect = default_expect();
    const char *reason = NULL;
    return verify_with(pem, xml, strlen(xml), &expect, out, &reason);
}

static void check_refused(const char *pem, const char *xml, const char *reason_part) {
    SamlExpect expect = default_expect();
    SamlIdentity identity = {0};
    const char *reason = NULL;
    CHECK(verify_with(pem, xml, strlen(xml), &expect, &identity, &reason) != ERR_OK);
    CHECK(identity.subject[0] == '\0');
    bool is_expected = reason != NULL && strstr(reason, reason_part) != NULL;
    if (!is_expected) {
        fprintf(stderr, "  expected \"%s\", got \"%s\"\n", reason_part, (reason != NULL) ? reason : "accepted");
    }
    CHECK(is_expected);
}

static void check_doc_refused(const SamlDoc *doc, const char *reason_part) {
    signer_response(&g_rsa, doc, g_xml);
    check_refused(g_rsa.pem, g_xml, reason_part);
}

static void replace_once(char *text, size_t cap, const char *from, const char *to) {
    char *at = strstr(text, from);
    CHECK(at != NULL);
    if (at == NULL) {
        return;
    }
    size_t tail = strlen(at + strlen(from)) + 1u;
    size_t offset = (size_t)(at - text);
    CHECK(offset + strlen(to) + tail <= cap);
    memmove(at + strlen(to), at + strlen(from), tail);
    memcpy(at, to, strlen(to));
}

static void test_accepts_each_signature_layout(void) {
    for (int layout = 1; layout <= 3; layout++) {
        SamlDoc doc = signer_doc(NOW_S);
        doc.sign_assertion = (layout & 1) != 0;
        doc.sign_response = (layout & 2) != 0;
        signer_response(&g_rsa, &doc, g_xml);
        SamlIdentity identity = {0};
        CHECK(verify_text(g_rsa.pem, g_xml, &identity) == ERR_OK);
        CHECK(strcmp(identity.subject, "sub-ana") == 0);
        CHECK(strcmp(identity.email, "ana@example.com") == 0);
    }
}

static void test_algorithms(void) {
    SamlIdentity identity = {0};
    SamlDoc doc = signer_doc(NOW_S);
    doc.method = SIGNER_RSA_SHA512;
    doc.digest = "http://www.w3.org/2001/04/xmlenc#sha512";
    signer_response(&g_rsa, &doc, g_xml);
    CHECK(verify_text(g_rsa.pem, g_xml, &identity) == ERR_OK);

    doc = signer_doc(NOW_S);
    doc.method = SIGNER_ECDSA_SHA256;
    signer_response(&g_ec, &doc, g_xml);
    CHECK(verify_text(g_ec.pem, g_xml, &identity) == ERR_OK);
    check_refused(g_rsa.pem, g_xml, "signature");

    doc = signer_doc(NOW_S);
    doc.method = SIGNER_RSA_SHA1;
    check_doc_refused(&doc, "signature");
    doc = signer_doc(NOW_S);
    doc.digest = "http://www.w3.org/2000/09/xmldsig#sha1";
    check_doc_refused(&doc, "signature");
    doc = signer_doc(NOW_S);
    doc.c14n = "http://www.w3.org/TR/2001/REC-xml-c14n-20010315";
    check_doc_refused(&doc, "signature");
}

static void test_certificates(void) {
    SamlDoc doc = signer_doc(NOW_S);
    signer_response(&g_rsa, &doc, g_xml);
    check_refused(g_other.pem, g_xml, "signature");
    char both[2u * SIGNER_PEM_BYTES];
    snprintf(both, sizeof(both), "%s%s", g_other.pem, g_rsa.pem);
    SamlIdentity identity = {0};
    CHECK(verify_text(both, g_xml, &identity) == ERR_OK);

    SamlKeys *keys = NULL;
    CHECK(saml_keys_parse(str_from_cstr("not a certificate"), &keys) != ERR_OK && keys == NULL);
    CHECK(saml_keys_parse(str_make("", 0), &keys) != ERR_OK && keys == NULL);
    SamlSigner weak = {0};
    signer_open(&weak, EVP_RSA_gen(1024));
    CHECK(saml_keys_parse(str_from_cstr(weak.pem), &keys) == ERR_UNSUPPORTED_FORMAT && keys == NULL);
    signer_close(&weak);
}

static void test_claims_that_must_match(void) {
    SamlDoc doc = signer_doc(NOW_S);
    doc.idp = "https://evil.example.com/saml";
    check_doc_refused(&doc, "issuer");
    doc = signer_doc(NOW_S);
    doc.audience = "https://other.example.com/saml";
    check_doc_refused(&doc, "Audience");
    doc = signer_doc(NOW_S);
    doc.acs_url = "https://other.example.com/saml/acs";
    check_doc_refused(&doc, "Destination");
    doc = signer_doc(NOW_S);
    doc.request_id = "_request-2";
    check_doc_refused(&doc, "InResponseTo");
    doc = signer_doc(NOW_S);
    doc.status = "urn:oasis:names:tc:SAML:2.0:status:Responder";
    check_doc_refused(&doc, "success");
    doc = signer_doc(NOW_S);
    doc.format = "urn:oasis:names:tc:SAML:2.0:nameid-format:transient";
    check_doc_refused(&doc, "transient");
    doc = signer_doc(NOW_S);
    doc.subject = "";
    check_doc_refused(&doc, "NameID");
    doc = signer_doc(NOW_S);
    doc.omit_authn_statement = true;
    check_doc_refused(&doc, "signed in");
    doc = signer_doc(NOW_S);
    doc.extra_condition = "<saml:Condition></saml:Condition>";
    check_doc_refused(&doc, "unknown condition");
}

static void test_unsigned_wrapper_does_not_help(void) {
    SamlDoc doc = signer_doc(NOW_S);
    doc.request_id = "_request-2";
    signer_response(&g_rsa, &doc, g_xml);
    replace_once(g_xml, sizeof(g_xml), "InResponseTo=\"_request-2\"", "InResponseTo=\"_request-1\"");
    check_refused(g_rsa.pem, g_xml, "no subject confirmation");

    doc = signer_doc(NOW_S);
    doc.acs_url = "https://other.example.com/saml/acs";
    signer_response(&g_rsa, &doc, g_xml);
    replace_once(g_xml, sizeof(g_xml), "https://other.example.com/saml/acs", "https://chat.example.com/saml/acs");
    check_refused(g_rsa.pem, g_xml, "no subject confirmation");
}

static void test_clock(void) {
    SamlIdentity identity = {0};
    SamlDoc doc = signer_doc(NOW_S - 300 - SAML_LEEWAY_S + 1);
    signer_response(&g_rsa, &doc, g_xml);
    CHECK(verify_text(g_rsa.pem, g_xml, &identity) == ERR_OK);
    doc = signer_doc(NOW_S - 300 - SAML_LEEWAY_S);
    check_doc_refused(&doc, "clocks");
    doc = signer_doc(NOW_S + SAML_LEEWAY_S);
    signer_response(&g_rsa, &doc, g_xml);
    CHECK(verify_text(g_rsa.pem, g_xml, &identity) == ERR_OK);
    doc = signer_doc(NOW_S + SAML_LEEWAY_S + 1);
    check_doc_refused(&doc, "clocks");
}

static void test_time_format(void) {
    int64_t at = 0;
    CHECK(saml_time_parse(str_from_cstr("2026-12-30T14:21:00Z"), &at) && at == NOW_S);
    CHECK(saml_time_parse(str_from_cstr("2026-12-30T14:21:00.1234567Z"), &at) && at == NOW_S);
    static const char *const bad[] = {"",
                                      "2026-12-30",
                                      "2026-12-30T14:21:00",
                                      "2026-12-30T14:21:00.Z",
                                      "2026-12-30T14:21:00+01:00",
                                      "2026-12-30T14:21:00ZZ",
                                      "2026-13-30T14:21:00Z",
                                      "2026-12-30T24:21:00Z",
                                      "2026-12-30 14:21:00Z",
                                      "-026-12-30T14:21:00Z"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(!saml_time_parse(str_from_cstr(bad[i]), &at));
    }
}

static void test_tampering(void) {
    SamlDoc doc = signer_doc(NOW_S);
    signer_response(&g_rsa, &doc, g_xml);
    replace_once(g_xml, sizeof(g_xml), ">sub-ana<", ">sub-bob<");
    check_refused(g_rsa.pem, g_xml, "signature");

    doc.sign_assertion = false;
    check_doc_refused(&doc, "not signed");

    signer_response(&g_other, &doc, g_xml);
    check_refused(g_rsa.pem, g_xml, "not signed");
}

static void test_signature_wrapping(void) {
    static char genuine[SIGNER_DOC_BYTES];
    static char wrapped[2u * SIGNER_DOC_BYTES];
    static char forged[SIGNER_DOC_BYTES];
    SamlDoc doc = signer_doc(NOW_S);
    signer_assertion(&g_rsa, &doc, genuine, sizeof(genuine));
    doc.subject = "sub-admin";
    doc.sign_assertion = false;
    signer_response(&g_rsa, &doc, forged);

    snprintf(wrapped, sizeof(wrapped), "%s", forged);
    replace_once(wrapped, sizeof(wrapped), "<samlp:Status>", "<samlp:Extensions></samlp:Extensions><samlp:Status>");
    char extension[SIGNER_DOC_BYTES + 64];
    snprintf(extension, sizeof(extension), "<samlp:Extensions>%s</samlp:Extensions>", genuine);
    replace_once(wrapped, sizeof(wrapped), "<samlp:Extensions></samlp:Extensions>", extension);
    check_refused(g_rsa.pem, wrapped, "more than one assertion");

    snprintf(wrapped, sizeof(wrapped), "%s", forged);
    replace_once(wrapped, sizeof(wrapped), "ID=\"_a1\"", "ID=\"_a2\"");
    char *signature = strstr(genuine, "<ds:Signature ");
    char *end = (signature != NULL) ? strstr(signature, "</ds:Signature>") : NULL;
    CHECK(end != NULL);
    if (end != NULL) {
        char stolen[SIGNER_DOC_BYTES];
        size_t len = (size_t)(end - signature) + strlen("</ds:Signature>");
        snprintf(stolen, sizeof(stolen), "</saml:Issuer>%.*s", (int)len, signature);
        replace_once(wrapped, sizeof(wrapped), "</saml:Issuer>", stolen);
        check_refused(g_rsa.pem, wrapped, "signature does not verify");
        replace_once(wrapped, sizeof(wrapped), "ID=\"_a2\"", "ID=\"_a1\"");
        check_refused(g_rsa.pem, wrapped, "signature does not verify");
        replace_once(wrapped, sizeof(wrapped), "ID=\"_r1\"", "ID=\"_a1\"");
        check_refused(g_rsa.pem, wrapped, "repeated ID");
    }
}

static void test_hostile_xml(void) {
    SamlDoc doc = signer_doc(NOW_S);
    signer_response(&g_rsa, &doc, g_xml);
    replace_once(g_xml, sizeof(g_xml), ">sub-ana<", ">sub-<!---->ana<");
    check_refused(g_rsa.pem, g_xml, "plain UTF-8 XML");

    static const char *const bad[] = {
        "",
        "<",
        "<a>",
        "hello",
        "<!DOCTYPE a [<!ENTITY x \"y\">]><a>&x;</a>",
        "<!DOCTYPE a SYSTEM \"file:///etc/passwd\"><a></a>",
        "<a>&x;</a>",
        "<a><![CDATA[x]]></a>",
        "<a><?php x?></a>",
        "<a b=\"1\" b=\"2\"></a>",
        "<x:a></x:a>",
        "<a>\xff\xfe</a>",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        SamlIdentity identity = {0};
        CHECK(verify_text(g_rsa.pem, bad[i], &identity) != ERR_OK);
    }
    check_refused(g_rsa.pem, "<Response></Response>", "not a SAML 2.0 response");
    check_refused(g_rsa.pem,
                  "<p:Response xmlns:p=\"urn:oasis:names:tc:SAML:2.0:protocol\" Version=\"2.0\">"
                  "<EncryptedAssertion xmlns=\"urn:oasis:names:tc:SAML:2.0:assertion\"/></p:Response>",
                  "encrypted");
}

static ErrCode count_sink(void *ctx, const char *data, size_t len) {
    (void)data;
    *(size_t *)ctx += len;
    return ERR_OK;
}

static void test_canonical_output_is_capped(void) {
    static char xml[SAML_MAX_XML_BYTES];
    size_t len = (size_t)snprintf(xml, sizeof(xml), "<a xmlns:p=\"urn:");
    memset(xml + len, 'x', 30000);
    len += 30000u;
    len += (size_t)snprintf(xml + len, sizeof(xml) - len, "\">");
    for (int i = 0; i < 1000; i++) {
        len += (size_t)snprintf(xml + len, sizeof(xml) - len, "<p:b/>");
    }
    len += (size_t)snprintf(xml + len, sizeof(xml) - len, "</a>");
    xmlDoc *doc = NULL;
    CHECK(saml_xml_parse(str_make(xml, len), &doc) == ERR_OK);
    size_t written = 0;
    CHECK(saml_xml_canonicalize(xmlDocGetRootElement(doc), NULL, "", count_sink, &written) == ERR_TOO_LARGE);
    CHECK(written <= 4u * SAML_MAX_XML_BYTES);
    xmlFreeDoc(doc);
}

static size_t read_fixture(const char *name, char *out, size_t cap) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/saml/%s", CLACK_FIXTURE_DIR, name);
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    size_t len = (f != NULL) ? fread(out, 1, cap - 1u, f) : 0;
    if (f != NULL) {
        fclose(f);
    }
    out[len] = '\0';
    return len;
}

static void test_real_keycloak_response(void) {
    static char pem[SIGNER_PEM_BYTES];
    size_t len = read_fixture("keycloak.xml", g_xml, sizeof(g_xml));
    (void)read_fixture("keycloak.pem", pem, sizeof(pem));
    SamlExpect expect = {.idp_entity_id = "http://127.0.0.1:18080/realms/clack",
                         .sp_entity_id = "https://chat.example.com/saml",
                         .acs_url = "http://127.0.0.1:19400/saml/acs",
                         .request_id = "_Iojw-QZocrUkSQHRjmU1bXXcuC9eBCW8OsuNV7_gPVw",
                         .now_s = NOW_S};
    SamlIdentity identity = {0};
    const char *reason = NULL;
    CHECK(verify_with(pem, g_xml, len, &expect, &identity, &reason) == ERR_OK);
    CHECK(strcmp(identity.subject, "G-c1afe021-ba2e-4311-8b11-4435724da0ef") == 0);
    CHECK(strcmp(identity.email, "ana@example.com") == 0);

    SamlKeys *keys = NULL;
    CHECK(saml_keys_parse(str_from_cstr(pem), &keys) == ERR_OK);
    uint32_t accepted = 0;
    for (size_t i = 0; i < len; i += FLIP_STEP) {
        SamlIdentity other = {0};
        g_xml[i] = (char)(g_xml[i] ^ 1);
        if (saml_response_verify(str_make(g_xml, len), keys, &expect, &other, &reason) == ERR_OK) {
            CHECK(strcmp(other.subject, identity.subject) == 0 && strcmp(other.email, identity.email) == 0);
            accepted++;
        }
        g_xml[i] = (char)(g_xml[i] ^ 1);
    }
    CHECK(accepted > 0 && accepted < len / FLIP_STEP / 2u);
    saml_keys_free(&keys);
}

static void test_request(void) {
    SamlRequest request = {.idp_url = "https://idp.example.com/sso?tenant=a&x=1",
                           .sp_entity_id = "https://chat.example.com/<saml>",
                           .acs_url = "https://chat.example.com/saml/acs",
                           .request_id = "_id-1",
                           .now_s = NOW_S};
    char xml[SAML_REQUEST_XML_BYTES];
    CHECK(saml_request_xml(&request, xml, sizeof(xml)) == ERR_OK);
    xmlDoc *doc = NULL;
    CHECK(saml_xml_parse(str_from_cstr(xml), &doc) == ERR_OK);
    const xmlNode *root = xmlDocGetRootElement(doc);
    CHECK(saml_xml_is(root, SAML_NS_PROTOCOL, "AuthnRequest"));
    CHECK(saml_xml_attribute_is(root, "Destination", request.idp_url));
    CHECK(saml_xml_attribute_is(root, "IssueInstant", "2026-12-30T14:21:00Z"));
    char issuer[128];
    CHECK(saml_xml_text(saml_xml_only_child(root, SAML_NS_ASSERTION, "Issuer"), issuer, sizeof(issuer)));
    CHECK(strcmp(issuer, request.sp_entity_id) == 0);
    xmlFreeDoc(doc);

    static char url[SAML_REDIRECT_URL_BYTES];
    CHECK(saml_request_redirect_url(&request, url, sizeof(url)) == ERR_OK);
    CHECK(strncmp(url, "https://idp.example.com/sso?tenant=a&x=1&SAMLRequest=", 53) == 0);
    CHECK(strstr(url, "&RelayState=_id-1") != NULL);
    CHECK(saml_request_redirect_url(&request, url, 64) == ERR_BUFFER_TOO_SMALL);

    char metadata[SAML_METADATA_BYTES];
    CHECK(saml_metadata_xml(request.sp_entity_id, request.acs_url, metadata, sizeof(metadata)) == ERR_OK);
    CHECK(saml_xml_parse(str_from_cstr(metadata), &doc) == ERR_OK);
    CHECK(saml_xml_attribute_is(xmlDocGetRootElement(doc), "entityID", request.sp_entity_id));
    xmlFreeDoc(doc);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    signer_open(&g_rsa, EVP_RSA_gen(2048));
    signer_open(&g_other, EVP_RSA_gen(2048));
    signer_open(&g_ec, EVP_PKEY_Q_keygen(NULL, NULL, "EC", "P-256"));
    RUN_TEST(test_accepts_each_signature_layout);
    RUN_TEST(test_algorithms);
    RUN_TEST(test_certificates);
    RUN_TEST(test_claims_that_must_match);
    RUN_TEST(test_unsigned_wrapper_does_not_help);
    RUN_TEST(test_clock);
    RUN_TEST(test_time_format);
    RUN_TEST(test_tampering);
    RUN_TEST(test_signature_wrapping);
    RUN_TEST(test_hostile_xml);
    RUN_TEST(test_canonical_output_is_capped);
    RUN_TEST(test_real_keycloak_response);
    RUN_TEST(test_request);
    signer_close(&g_rsa);
    signer_close(&g_other);
    signer_close(&g_ec);
    return test_finish("saml_response");
}
