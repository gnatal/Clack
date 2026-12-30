#ifndef CLACK_SERVER_ENTERPRISE_SAML_SAML_RESPONSE_H
#define CLACK_SERVER_ENTERPRISE_SAML_SAML_RESPONSE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define SAML_MAX_XML_BYTES   65536u
#define SAML_MAX_PEM_BYTES   65536u
#define SAML_MAX_KEYS        8u
#define SAML_MAX_VALUE_BYTES 255u
#define SAML_LEEWAY_S        60

typedef struct SamlKeys SamlKeys;

typedef struct {
    const char *idp_entity_id;
    const char *sp_entity_id;
    const char *acs_url;
    const char *request_id;
    int64_t now_s;
} SamlExpect;

typedef struct {
    char subject[SAML_MAX_VALUE_BYTES + 1];
    char email[SAML_MAX_VALUE_BYTES + 1];
} SamlIdentity;

bool saml_is_available(void);

ErrCode saml_keys_parse(StrSlice pem, SamlKeys **out_keys);
size_t saml_keys_count(const SamlKeys *keys);
void saml_keys_free(SamlKeys **keys);

ErrCode saml_response_verify(StrSlice xml, const SamlKeys *keys, const SamlExpect *expect, SamlIdentity *out_identity,
                             const char **out_reason);

#endif
