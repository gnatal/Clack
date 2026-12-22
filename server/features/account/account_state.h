#ifndef CLACK_SERVER_FEATURES_ACCOUNT_ACCOUNT_STATE_H
#define CLACK_SERVER_FEATURES_ACCOUNT_ACCOUNT_STATE_H

#include <stdint.h>

#include "hub/hub_limits.h"
#include "net/protocol.h"

#define HUB_DEVICE_LINK_TTL_MS     (5ll * 60 * 1000)

typedef struct {
    uint64_t id;
    uint64_t creator_id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    size_t name_len;
    uint32_t member_count;
    uint64_t member_ids[PROTO_MAX_GROUP_MEMBERS];
} HubUserGroup;

typedef struct {
    HubUserGroup *user_groups;
    uint32_t user_group_count;
    int64_t next_status_expiry_ms;
} HubAccountState;

#endif
