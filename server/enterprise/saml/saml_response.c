#include "enterprise/saml/saml_response.h"

#include <libxml/parser.h>
#include <string.h>

#include "crypto/crypto.h"
#include "enterprise/saml/saml_claims.h"
#include "enterprise/saml/saml_signature.h"
#include "enterprise/saml/saml_xml.h"

#define SAML_MAX_ID_BYTES 256u

bool saml_is_available(void) {
    return true;
}

static size_t saml_count_id(const xmlNode *root, const char *id) {
    size_t count = 0;
    for (const xmlNode *n = root; n != NULL; n = saml_xml_walk(n, root)) {
        count += (saml_xml_attribute_is(n, "ID", id) || saml_xml_attribute_is(n, "Id", id) ||
                  saml_xml_attribute_is(n, "id", id))
                     ? 1u
                     : 0u;
    }
    return count;
}

static bool saml_id_is_unique(const xmlNode *root, const xmlNode *node) {
    char id[SAML_MAX_ID_BYTES];
    return saml_xml_attribute(node, "ID", id, sizeof(id)) && saml_count_id(root, id) == 1u;
}

static const char *saml_check_shape(const xmlNode *response, const xmlNode **out_assertion) {
    if (!saml_xml_is(response, SAML_NS_PROTOCOL, "Response") || !saml_xml_attribute_is(response, "Version", "2.0")) {
        return "not a SAML 2.0 response";
    }
    if (saml_xml_count_children(response, SAML_NS_ASSERTION, "EncryptedAssertion") > 0) {
        return "the assertion is encrypted: turn assertion encryption off at the identity provider";
    }
    size_t assertions = 0;
    for (const xmlNode *n = response; n != NULL; n = saml_xml_walk(n, response)) {
        assertions += (strcmp((const char *)n->name, "Assertion") == 0) ? 1u : 0u;
    }
    const xmlNode *assertion = saml_xml_only_child(response, SAML_NS_ASSERTION, "Assertion");
    if (assertions > 1u) {
        return "the response holds more than one assertion";
    }
    if (assertion == NULL) {
        return (assertions == 0) ? NULL : "the assertion is not where it belongs";
    }
    if (!saml_xml_attribute_is(assertion, "Version", "2.0") || !saml_id_is_unique(response, response) ||
        !saml_id_is_unique(response, assertion)) {
        return "a missing or repeated ID, or a wrong assertion version";
    }
    *out_assertion = assertion;
    return NULL;
}

static const char *saml_check_signatures(const xmlNode *response, const xmlNode *assertion, const SamlKeys *keys) {
    size_t verified = 0;
    for (const xmlNode *n = response; n != NULL; n = saml_xml_walk(n, response)) {
        if (strcmp((const char *)n->name, "Signature") != 0) {
            continue;
        }
        bool is_placed = saml_xml_is(n, SAML_NS_DSIG, "Signature") &&
                         (n->parent == response || n->parent == assertion) &&
                         saml_xml_only_child(n->parent, SAML_NS_DSIG, "Signature") == n;
        if (!is_placed) {
            return "a signature is not where it belongs";
        }
        if (!saml_signature_verify(n, n->parent, keys)) {
            return "the signature does not verify with the configured certificate";
        }
        verified++;
    }
    return (verified > 0) ? NULL : "the response is not signed";
}

static const char *saml_check_document(const xmlNode *response, const SamlKeys *keys, const SamlExpect *expect,
                                       SamlIdentity *out) {
    const xmlNode *assertion = NULL;
    const char *reason = saml_check_shape(response, &assertion);
    if (reason != NULL) {
        return reason;
    }
    if (assertion == NULL) {
        return "the identity provider refused, or sent no assertion";
    }
    reason = saml_check_signatures(response, assertion, keys);
    return (reason != NULL) ? reason : saml_claims_check(response, assertion, expect, out);
}

ErrCode saml_response_verify(StrSlice xml, const SamlKeys *keys, const SamlExpect *expect, SamlIdentity *out_identity,
                             const char **out_reason) {
    if (keys == NULL || expect == NULL || out_identity == NULL || out_reason == NULL ||
        expect->idp_entity_id == NULL || expect->sp_entity_id == NULL || expect->acs_url == NULL ||
        expect->request_id == NULL || expect->request_id[0] == '\0') {
        return ERR_INVALID_ARG;
    }
    xmlDoc *doc = NULL;
    ErrCode err = saml_xml_parse(xml, &doc);
    if (err != ERR_OK) {
        *out_reason = "the response is not plain UTF-8 XML, or it is too large";
        return err;
    }
    SamlIdentity identity = {0};
    *out_reason = saml_check_document(xmlDocGetRootElement(doc), keys, expect, &identity);
    xmlFreeDoc(doc);
    if (*out_reason == NULL) {
        *out_identity = identity;
    }
    crypto_wipe(&identity, sizeof(identity));
    return (*out_reason == NULL) ? ERR_OK : ERR_AUTH_FAILED;
}
