#include "enterprise/saml/saml_response.h"

bool saml_is_available(void) {
    return false;
}

ErrCode saml_keys_parse(StrSlice pem, SamlKeys **out_keys) {
    (void)pem;
    (void)out_keys;
    return ERR_UNAVAILABLE;
}

size_t saml_keys_count(const SamlKeys *keys) {
    (void)keys;
    return 0;
}

void saml_keys_free(SamlKeys **keys) {
    (void)keys;
}

ErrCode saml_response_verify(StrSlice xml, const SamlKeys *keys, const SamlExpect *expect, SamlIdentity *out_identity,
                             const char **out_reason) {
    (void)xml;
    (void)keys;
    (void)expect;
    (void)out_identity;
    *out_reason = "this build has no SAML support";
    return ERR_UNAVAILABLE;
}
