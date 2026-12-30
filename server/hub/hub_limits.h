#ifndef CLACK_SERVER_HUB_HUB_LIMITS_H
#define CLACK_SERVER_HUB_HUB_LIMITS_H

#include "hub/hub.h"

#define HUB_MAX_USERS          16384u
#define HUB_MAX_CHANNELS       4096u
#define HUB_MAX_CONNS          1000u
#define HUB_CHANNEL_BITS       (HUB_MAX_CHANNELS / 8u)
#define HUB_DEFAULT_CHANNEL    "general"
#define HUB_TX_BUFFER_BYTES    (256u * 1024u)
#define HUB_LIVE_RESERVE_BYTES (64u * 1024u)
#define HUB_SYNC_PAGE_BYTES    (128u * 1024u)
#define HUB_SYNC_PAGE_MESSAGES 256u
#define HUB_RESET_CODE_TTL_MS      (60ll * 60 * 1000)
#define HUB_REGISTER_BURST         10u
#define HUB_REGISTER_PER_SECOND    2u
#define HUB_MAX_CALLS              128u
#define HUB_DEFAULT_USER_BYTE_QUOTA (100ull * 1024ull * 1024ull)
#define HUB_SENDER_KEY_BURST       512u
#define HUB_SENDER_KEY_PER_SECOND  64u
#define HUB_SENDER_KEY_KEEP_EPOCHS 32u
#define HUB_SIGNAL_BURST           48u
#define HUB_SIGNAL_PER_SECOND      10u
#define HUB_ADMIN_MAX_CONNS        8u
#define HUB_ADMIN_RESPONSE_BYTES   16384u
#define HUB_HOOKS_MAX_CONNS        16u
#define HUB_HOOKS_REQUEST_BYTES    32768u
#define HUB_HOOKS_TIMEOUT_MS       5000ll
#define HUB_SAML_MAX_CONNS         16u
#define HUB_SAML_REQUEST_BYTES     131072u
#define HUB_SAML_TIMEOUT_MS        10000ll
#define HUB_SAML_MAX_LOGINS        512u
#define HUB_SAML_LOGIN_TTL_MS      (5ll * 60 * 1000)
#define HUB_SAML_CODE_TTL_MS       (60ll * 1000)
#define HUB_SAML_VERIFY_BURST      30u
#define HUB_SAML_VERIFY_PER_SECOND 10u
#define HUB_MAX_COMMANDS           256u
#define HUB_MAX_COMMANDS_PER_BOT   32u
#define HUB_MAX_WEBHOOKS           256u
#define HUB_MAX_INTERACTIONS       256u
#define HUB_MAX_DELIVERY_ERRORS    64u
#define HUB_INTERACTION_TTL_MS     (15ll * 60 * 1000)
#define HUB_MAX_RESPONSES_PER_INTERACTION 5u
#define HUB_BOT_TOKEN_TTL_MS       (3650ll * 24 * 60 * 60 * 1000)
#define HUB_MAX_USER_GROUPS        256u
#define HUB_MAX_DEVICE_LINKS       64u
#define HUB_MAX_HUDDLES            32u
#define HUB_MAX_BARRIERS           64u
#define HUB_RETENTION_INTERVAL_MS  (6ll * 60 * 60 * 1000)

#endif
