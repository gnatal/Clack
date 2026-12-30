#include "enterprise/saml/saml_claims.h"

#include <string.h>
#include <time.h>

#include "enterprise/saml/saml_xml.h"
#include "platform/plat_time.h"

#define SAML_STATUS_SUCCESS   "urn:oasis:names:tc:SAML:2.0:status:Success"
#define SAML_METHOD_BEARER    "urn:oasis:names:tc:SAML:2.0:cm:bearer"
#define SAML_FORMAT_TRANSIENT "urn:oasis:names:tc:SAML:2.0:nameid-format:transient"
#define SAML_FORMAT_EMAIL     "urn:oasis:names:tc:SAML:1.1:nameid-format:emailAddress"
#define SAML_MAX_URL_BYTES    512u
#define SAML_MAX_TIME_BYTES   40u

static bool saml_digits(const char *text, size_t len, int *out) {
    int value = 0;
    for (size_t i = 0; i < len; i++) {
        if (text[i] < '0' || text[i] > '9') {
            return false;
        }
        value = value * 10 + (text[i] - '0');
    }
    *out = value;
    return true;
}

static bool saml_time_tail_is_utc(StrSlice tail) {
    size_t i = 0;
    if (tail.len > 1u && tail.ptr[0] == '.') {
        i = 1;
        while (i < tail.len && tail.ptr[i] >= '0' && tail.ptr[i] <= '9') {
            i++;
        }
        if (i == 1u) {
            return false;
        }
    }
    return i + 1u == tail.len && tail.ptr[i] == 'Z';
}

bool saml_time_parse(StrSlice text, int64_t *out_seconds) {
    static const char SHAPE[] = "dddd-dd-ddTdd:dd:dd";
    const size_t len = sizeof(SHAPE) - 1u;
    if (text.ptr == NULL || text.len <= len) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (SHAPE[i] != 'd' && SHAPE[i] != text.ptr[i]) {
            return false;
        }
    }
    struct tm tm = {0};
    int year = 0;
    int month = 0;
    bool is_numeric = saml_digits(text.ptr, 4, &year) && saml_digits(text.ptr + 5, 2, &month) &&
                      saml_digits(text.ptr + 8, 2, &tm.tm_mday) && saml_digits(text.ptr + 11, 2, &tm.tm_hour) &&
                      saml_digits(text.ptr + 14, 2, &tm.tm_min) && saml_digits(text.ptr + 17, 2, &tm.tm_sec);
    if (!is_numeric || year < 1970 || month < 1 || month > 12 || tm.tm_mday < 1 || tm.tm_mday > 31 ||
        tm.tm_hour > 23 || tm.tm_min > 59 || tm.tm_sec > 60) {
        return false;
    }
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    return saml_time_tail_is_utc(str_make(text.ptr + len, text.len - len)) && plat_tm_to_utc_seconds(&tm, out_seconds);
}

static bool saml_time_attribute(const xmlNode *node, const char *name, int64_t *out) {
    char text[SAML_MAX_TIME_BYTES];
    return saml_xml_attribute(node, name, text, sizeof(text)) && saml_time_parse(str_from_cstr(text), out);
}

static bool saml_is_not_early(const xmlNode *node, const SamlExpect *expect) {
    int64_t at = 0;
    return !saml_xml_has_attribute(node, "NotBefore") ||
           (saml_time_attribute(node, "NotBefore", &at) && at <= expect->now_s + SAML_LEEWAY_S);
}

static bool saml_is_not_late(const xmlNode *node, const char *name, const SamlExpect *expect) {
    int64_t at = 0;
    return !saml_xml_has_attribute(node, name) ||
           (saml_time_attribute(node, name, &at) && at > expect->now_s - SAML_LEEWAY_S);
}

static bool saml_issuer_is(const xmlNode *parent, const SamlExpect *expect) {
    char issuer[SAML_MAX_URL_BYTES];
    return saml_xml_text(saml_xml_only_child(parent, SAML_NS_ASSERTION, "Issuer"), issuer, sizeof(issuer)) &&
           strcmp(issuer, expect->idp_entity_id) == 0;
}

static const char *saml_check_response(const xmlNode *response, const SamlExpect *expect) {
    const xmlNode *status = saml_xml_only_child(response, SAML_NS_PROTOCOL, "Status");
    const xmlNode *code = saml_xml_only_child(status, SAML_NS_PROTOCOL, "StatusCode");
    if (!saml_xml_attribute_is(code, "Value", SAML_STATUS_SUCCESS)) {
        return "the identity provider did not report success";
    }
    if (!saml_xml_attribute_is(response, "InResponseTo", expect->request_id)) {
        return "the response does not answer this sign-in (InResponseTo)";
    }
    if (saml_xml_has_attribute(response, "Destination") &&
        !saml_xml_attribute_is(response, "Destination", expect->acs_url)) {
        return "the response was meant for another address (Destination)";
    }
    bool has_issuer = saml_xml_count_children(response, SAML_NS_ASSERTION, "Issuer") > 0;
    return (has_issuer && !saml_issuer_is(response, expect)) ? "wrong issuer on the response" : NULL;
}

static bool saml_audience_is_ours(const xmlNode *restriction, const SamlExpect *expect) {
    char audience[SAML_MAX_URL_BYTES];
    for (const xmlNode *n = saml_xml_first_child(restriction); n != NULL; n = saml_xml_next(n)) {
        if (saml_xml_is(n, SAML_NS_ASSERTION, "Audience") && saml_xml_text(n, audience, sizeof(audience)) &&
            strcmp(audience, expect->sp_entity_id) == 0) {
            return true;
        }
    }
    return false;
}

static const char *saml_check_conditions(const xmlNode *assertion, const SamlExpect *expect) {
    const xmlNode *conditions = saml_xml_only_child(assertion, SAML_NS_ASSERTION, "Conditions");
    if (conditions == NULL) {
        return "the assertion has no conditions";
    }
    if (!saml_is_not_early(conditions, expect) || !saml_is_not_late(conditions, "NotOnOrAfter", expect)) {
        return "the assertion is not valid at this time (check both clocks)";
    }
    size_t restrictions = 0;
    for (const xmlNode *n = saml_xml_first_child(conditions); n != NULL; n = saml_xml_next(n)) {
        if (saml_xml_is(n, SAML_NS_ASSERTION, "AudienceRestriction")) {
            if (!saml_audience_is_ours(n, expect)) {
                return "the assertion was issued for another service (Audience)";
            }
            restrictions++;
        } else if (!saml_xml_is(n, SAML_NS_ASSERTION, "OneTimeUse") &&
                   !saml_xml_is(n, SAML_NS_ASSERTION, "ProxyRestriction")) {
            return "the assertion has an unknown condition";
        }
    }
    return (restrictions > 0) ? NULL : "the assertion names no audience";
}

static bool saml_confirmation_is_valid(const xmlNode *confirmation, const SamlExpect *expect) {
    const xmlNode *data = saml_xml_only_child(confirmation, SAML_NS_ASSERTION, "SubjectConfirmationData");
    return saml_xml_attribute_is(confirmation, "Method", SAML_METHOD_BEARER) && data != NULL &&
           saml_xml_attribute_is(data, "Recipient", expect->acs_url) &&
           saml_xml_attribute_is(data, "InResponseTo", expect->request_id) &&
           !saml_xml_has_attribute(data, "NotBefore") && saml_xml_has_attribute(data, "NotOnOrAfter") &&
           saml_is_not_late(data, "NotOnOrAfter", expect);
}

static const char *saml_check_subject(const xmlNode *subject, const SamlExpect *expect, SamlIdentity *out) {
    const xmlNode *name_id = saml_xml_only_child(subject, SAML_NS_ASSERTION, "NameID");
    if (!saml_xml_text(name_id, out->subject, sizeof(out->subject)) ||
        str_has_control_chars(str_from_cstr(out->subject), false)) {
        return "the assertion has no usable NameID";
    }
    if (saml_xml_attribute_is(name_id, "Format", SAML_FORMAT_TRANSIENT)) {
        return "the NameID is transient: configure a persistent one at the identity provider";
    }
    for (const xmlNode *n = saml_xml_first_child(subject); n != NULL; n = saml_xml_next(n)) {
        if (saml_xml_is(n, SAML_NS_ASSERTION, "SubjectConfirmation") && saml_confirmation_is_valid(n, expect)) {
            return NULL;
        }
    }
    return "no subject confirmation fits this sign-in (Recipient, InResponseTo or time)";
}

static const char *saml_check_authn_statement(const xmlNode *assertion, const SamlExpect *expect) {
    size_t statements = 0;
    for (const xmlNode *n = saml_xml_first_child(assertion); n != NULL; n = saml_xml_next(n)) {
        if (!saml_xml_is(n, SAML_NS_ASSERTION, "AuthnStatement")) {
            continue;
        }
        if (!saml_is_not_late(n, "SessionNotOnOrAfter", expect)) {
            return "the identity provider's session has ended";
        }
        statements++;
    }
    return (statements > 0) ? NULL : "the assertion does not say that the person signed in";
}

static bool saml_attribute_is_email(const xmlNode *attribute) {
    static const char *const names[] = {
        "email",
        "mail",
        "emailAddress",
        "urn:oid:0.9.2342.19200300.100.1.3",
        "urn:oid:1.2.840.113549.1.9.1",
        "http://schemas.xmlsoap.org/ws/2005/05/identity/claims/emailaddress",
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (saml_xml_attribute_is(attribute, "Name", names[i])) {
            return true;
        }
    }
    return false;
}

static bool saml_find_email(const xmlNode *assertion, char *out, size_t cap) {
    for (const xmlNode *n = saml_xml_first_child(assertion); n != NULL; n = saml_xml_next(n)) {
        if (!saml_xml_is(n, SAML_NS_ASSERTION, "AttributeStatement")) {
            continue;
        }
        for (const xmlNode *a = saml_xml_first_child(n); a != NULL; a = saml_xml_next(a)) {
            if (saml_xml_is(a, SAML_NS_ASSERTION, "Attribute") && saml_attribute_is_email(a)) {
                return saml_xml_text(saml_xml_only_child(a, SAML_NS_ASSERTION, "AttributeValue"), out, cap);
            }
        }
    }
    return false;
}

static void saml_read_email(const xmlNode *assertion, const xmlNode *subject, SamlIdentity *out) {
    const xmlNode *name_id = saml_xml_only_child(subject, SAML_NS_ASSERTION, "NameID");
    if (!saml_find_email(assertion, out->email, sizeof(out->email)) &&
        saml_xml_attribute_is(name_id, "Format", SAML_FORMAT_EMAIL)) {
        memcpy(out->email, out->subject, sizeof(out->email));
    }
    if (str_has_control_chars(str_from_cstr(out->email), false)) {
        out->email[0] = '\0';
    }
    for (char *c = out->email; *c != '\0'; c++) {
        if (*c >= 'A' && *c <= 'Z') {
            *c = (char)(*c - 'A' + 'a');
        }
    }
}

const char *saml_claims_check(const xmlNode *response, const xmlNode *assertion, const SamlExpect *expect,
                              SamlIdentity *out_identity) {
    const xmlNode *subject = saml_xml_only_child(assertion, SAML_NS_ASSERTION, "Subject");
    const char *reason = saml_check_response(response, expect);
    if (reason == NULL && !saml_issuer_is(assertion, expect)) {
        reason = "wrong issuer on the assertion";
    }
    if (reason == NULL) {
        reason = saml_check_conditions(assertion, expect);
    }
    if (reason == NULL) {
        reason = saml_check_subject(subject, expect, out_identity);
    }
    if (reason == NULL) {
        reason = saml_check_authn_statement(assertion, expect);
    }
    if (reason == NULL) {
        saml_read_email(assertion, subject, out_identity);
    }
    return reason;
}
