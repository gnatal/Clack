#ifndef CLACK_SERVER_ENTERPRISE_SAML_SAML_CLAIMS_H
#define CLACK_SERVER_ENTERPRISE_SAML_SAML_CLAIMS_H

#include <libxml/tree.h>
#include <stdbool.h>
#include <stdint.h>

#include "enterprise/saml/saml_response.h"

bool saml_time_parse(StrSlice text, int64_t *out_seconds);

const char *saml_claims_check(const xmlNode *response, const xmlNode *assertion, const SamlExpect *expect,
                              SamlIdentity *out_identity);

#endif
