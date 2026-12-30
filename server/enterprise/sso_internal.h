#ifndef CLACK_SERVER_ENTERPRISE_SSO_INTERNAL_H
#define CLACK_SERVER_ENTERPRISE_SSO_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "crypto/oidc_jwt.h"
#include "hub/hub_ctx.h"

int64_t hub_sso_file_mtime(const char *path);
ErrCode hub_sso_read_file(const char *path, char **out, size_t *out_len);
bool hub_sso_url_is_valid(const char *url);

ErrCode hub_saml_init(Hub *hub);
void hub_saml_free(Hub *hub);
void hub_saml_route(Hub *hub, HubHttpConn *conn);
ErrCode hub_saml_take_ticket(Hub *hub, ByteSlice ticket, StrSlice nonce, OidcClaims *out_claims);

#endif
