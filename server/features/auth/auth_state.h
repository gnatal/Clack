#ifndef CLACK_SERVER_FEATURES_AUTH_AUTH_STATE_H
#define CLACK_SERVER_FEATURES_AUTH_AUTH_STATE_H

#include <stddef.h>
#include <stdint.h>

#include "hub/hub_limits.h"
#include "hub/rate_limit.h"
#include "net/protocol.h"

#define HUB_MAX_DATA_CONNS_PER_USER 2u
#define HUB_MAX_SESSIONS_PER_USER  20u
#define HUB_DEFAULT_SESSION_TTL_MS (30ll * 24 * 60 * 60 * 1000)
#define HUB_FREE_LOGIN_FAILURES    5u
#define HUB_MAX_LOGIN_LOCK_MS      (15ll * 60 * 1000)
#define HUB_MAX_LISTED_INVITES     100u
#define HUB_BOOTSTRAP_INVITE_TTL_MS (7ll * 24 * 60 * 60 * 1000)
#define HUB_TOTP_MAX_FAILURES      5u
#define HUB_TOTP_FAIL_WINDOW_MS    (15ll * 60 * 1000)
#define HUB_TOTP_CHALLENGE_MS      (3ll * 60 * 1000)

typedef struct {
    uint64_t link_id;
    int32_t user_index;
    uint64_t requester_serial;
    uint64_t responder_serial;
    int64_t deadline_ms;
} HubDeviceLink;

typedef struct {
    ProtoGuestKind kind;
    uint64_t channel_ids[PROTO_MAX_GUEST_CHANNELS];
    size_t count;
} HubGuestGrant;

typedef struct {
    TokenBucket register_bucket;
    HubDeviceLink device_links[HUB_MAX_DEVICE_LINKS];
} HubAuthState;

#endif
