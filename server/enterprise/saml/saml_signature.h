#ifndef CLACK_SERVER_ENTERPRISE_SAML_SAML_SIGNATURE_H
#define CLACK_SERVER_ENTERPRISE_SAML_SAML_SIGNATURE_H

#include <libxml/tree.h>
#include <stdbool.h>

#include "enterprise/saml/saml_response.h"

bool saml_signature_verify(const xmlNode *signature, const xmlNode *signed_element, const SamlKeys *keys);

#endif
