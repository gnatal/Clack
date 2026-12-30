#ifndef CLACK_SERVER_ENTERPRISE_ADMIN_STATE_H
#define CLACK_SERVER_ENTERPRISE_ADMIN_STATE_H

#include <stdint.h>

#include "net/protocol.h"
#include "ops/hub_http.h"

#define HUB_ADMIN_PAGE             100u
#define HUB_AUDIT_PAGE_MAX         200u
#define HUB_SSO_REPLAY_SLOTS       256u

typedef struct HubSso HubSso;
typedef struct HubSaml HubSaml;

typedef struct {
    int64_t scim_denied_audit_ms;
    int64_t policy_issued_at_ms;
    uint8_t policy_signature[PROTO_SIGNATURE_BYTES];
    HubSso *sso;
    HubSaml *saml;
    HubHttpListener saml_http;
} HubAdminState;

#endif
