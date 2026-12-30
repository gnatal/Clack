#ifndef CLACK_NET_SSO_FLOW_H
#define CLACK_NET_SSO_FLOW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "net/protocol.h"

#define SSO_BROWSER_TIMEOUT_MS (5u * 60u * 1000u)
#define SSO_TOKEN_TIMEOUT_MS   15000u
#define SSO_MAX_BROWSER_URL_BYTES 1536u

typedef struct {
    char authorize_url[PROTO_MAX_SSO_URL_BYTES + 1];
    char token_url[PROTO_MAX_SSO_URL_BYTES + 1];
    char client_id[PROTO_MAX_SSO_CLIENT_ID_BYTES + 1];
    uint32_t browser_timeout_ms;
} SsoFlowConfig;

typedef struct {
    ErrCode status;
    char nonce[PROTO_MAX_SSO_NONCE_BYTES + 1];
    char id_token[PROTO_MAX_ID_TOKEN_BYTES + 1];
    size_t id_token_len;
} SsoFlowResult;

typedef void (*SsoFlowWakeFn)(void *ctx);
typedef struct SsoFlow SsoFlow;

ErrCode sso_flow_start(const SsoFlowConfig *config, SsoFlowWakeFn wake_fn, void *wake_ctx, SsoFlow **out_flow);
const char *sso_flow_browser_url(const SsoFlow *flow);
bool sso_flow_poll(SsoFlow *flow, SsoFlowResult *out_result);
void sso_flow_stop(SsoFlow **flow);

#endif
