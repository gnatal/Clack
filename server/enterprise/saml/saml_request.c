#include "enterprise/saml/saml_request.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "crypto/crypto.h"
#include "net/sso_callback.h"
#include "platform/plat_time.h"

#define SAML_ESCAPED_BYTES       3200u
#define SAML_STORED_HEADER_BYTES 5u
#define SAML_BASE64_BYTES        ((SAML_REQUEST_XML_BYTES + SAML_STORED_HEADER_BYTES) / 3u * 4u + 8u)

static bool saml_escape(const char *text, char out[SAML_ESCAPED_BYTES]) {
    size_t len = 0;
    for (size_t i = 0; text[i] != '\0'; i++) {
        const char plain[2] = {text[i], '\0'};
        const char *part = plain;
        switch (text[i]) {
        case '&':  part = "&amp;"; break;
        case '<':  part = "&lt;"; break;
        case '>':  part = "&gt;"; break;
        case '"':  part = "&quot;"; break;
        case '\'': part = "&apos;"; break;
        default:   break;
        }
        size_t part_len = strlen(part);
        if (part_len >= SAML_ESCAPED_BYTES - len) {
            return false;
        }
        memcpy(out + len, part, part_len);
        len += part_len;
    }
    out[len] = '\0';
    return true;
}

ErrCode saml_request_xml(const SamlRequest *request, char *out, size_t cap) {
    char idp_url[SAML_ESCAPED_BYTES];
    char entity_id[SAML_ESCAPED_BYTES];
    char acs_url[SAML_ESCAPED_BYTES];
    char issued[32];
    struct tm tm = {0};
    if (!saml_escape(request->idp_url, idp_url) || !saml_escape(request->sp_entity_id, entity_id) ||
        !saml_escape(request->acs_url, acs_url) || !plat_gmtime((time_t)request->now_s, &tm) ||
        strftime(issued, sizeof(issued), "%Y-%m-%dT%H:%M:%SZ", &tm) == 0) {
        return ERR_INVALID_ARG;
    }
    int n = snprintf(out, cap,
                     "<samlp:AuthnRequest xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\" "
                     "xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\" ID=\"%s\" Version=\"2.0\" "
                     "IssueInstant=\"%s\" Destination=\"%s\" AssertionConsumerServiceURL=\"%s\" "
                     "ProtocolBinding=\"urn:oasis:names:tc:SAML:2.0:bindings:HTTP-POST\">"
                     "<saml:Issuer>%s</saml:Issuer></samlp:AuthnRequest>",
                     request->request_id, issued, idp_url, acs_url, entity_id);
    return (n > 0 && (size_t)n < cap) ? ERR_OK : ERR_BUFFER_TOO_SMALL;
}

static size_t saml_deflate_stored(const char *data, size_t len, uint8_t *out) {
    uint16_t size = (uint16_t)len;
    uint16_t inverse = (uint16_t)~size;
    out[0] = 0x01;
    out[1] = (uint8_t)(size & 0xFFu);
    out[2] = (uint8_t)(size >> 8);
    out[3] = (uint8_t)(inverse & 0xFFu);
    out[4] = (uint8_t)(inverse >> 8);
    memcpy(out + SAML_STORED_HEADER_BYTES, data, len);
    return SAML_STORED_HEADER_BYTES + len;
}

_Static_assert(SAML_REQUEST_XML_BYTES <= UINT16_MAX, "one stored DEFLATE block holds the request");

ErrCode saml_request_redirect_url(const SamlRequest *request, char *out, size_t cap) {
    char xml[SAML_REQUEST_XML_BYTES];
    uint8_t deflated[SAML_REQUEST_XML_BYTES + SAML_STORED_HEADER_BYTES];
    char encoded[SAML_BASE64_BYTES];
    ErrCode err = saml_request_xml(request, xml, sizeof(xml));
    if (err != ERR_OK) {
        return err;
    }
    size_t len = saml_deflate_stored(xml, strlen(xml), deflated);
    err = crypto_base64_encode(bytes_make(deflated, len), encoded, sizeof(encoded));
    if (err != ERR_OK) {
        return err;
    }
    bool has_query = strchr(request->idp_url, '?') != NULL;
    int n = snprintf(out, cap, "%s%s", request->idp_url, has_query ? "" : "?");
    if (n < 0 || (size_t)n >= cap || !sso_query_append(out, cap, "SAMLRequest", encoded) ||
        !sso_query_append(out, cap, "RelayState", request->request_id)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    return ERR_OK;
}

ErrCode saml_metadata_xml(const char *sp_entity_id, const char *acs_url, char *out, size_t cap) {
    char entity_id[SAML_ESCAPED_BYTES];
    char acs[SAML_ESCAPED_BYTES];
    if (!saml_escape(sp_entity_id, entity_id) || !saml_escape(acs_url, acs)) {
        return ERR_INVALID_ARG;
    }
    int n = snprintf(out, cap,
                     "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                     "<md:EntityDescriptor xmlns:md=\"urn:oasis:names:tc:SAML:2.0:metadata\" entityID=\"%s\">"
                     "<md:SPSSODescriptor AuthnRequestsSigned=\"false\" WantAssertionsSigned=\"true\" "
                     "protocolSupportEnumeration=\"urn:oasis:names:tc:SAML:2.0:protocol\">"
                     "<md:NameIDFormat>urn:oasis:names:tc:SAML:2.0:nameid-format:persistent</md:NameIDFormat>"
                     "<md:AssertionConsumerService Binding=\"urn:oasis:names:tc:SAML:2.0:bindings:HTTP-POST\" "
                     "Location=\"%s\" index=\"0\" isDefault=\"true\"/>"
                     "</md:SPSSODescriptor></md:EntityDescriptor>\n",
                     entity_id, acs);
    return (n > 0 && (size_t)n < cap) ? ERR_OK : ERR_BUFFER_TOO_SMALL;
}
