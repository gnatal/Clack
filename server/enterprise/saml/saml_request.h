#ifndef CLACK_SERVER_ENTERPRISE_SAML_SAML_REQUEST_H
#define CLACK_SERVER_ENTERPRISE_SAML_SAML_REQUEST_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

#define SAML_REQUEST_XML_BYTES  4096u
#define SAML_REDIRECT_URL_BYTES 12288u
#define SAML_METADATA_BYTES     4096u

typedef struct {
    const char *idp_url;
    const char *sp_entity_id;
    const char *acs_url;
    const char *request_id;
    int64_t now_s;
} SamlRequest;

ErrCode saml_request_xml(const SamlRequest *request, char *out, size_t cap);
ErrCode saml_request_redirect_url(const SamlRequest *request, char *out, size_t cap);
ErrCode saml_metadata_xml(const char *sp_entity_id, const char *acs_url, char *out, size_t cap);

#endif
