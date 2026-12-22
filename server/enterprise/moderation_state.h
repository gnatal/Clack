#ifndef CLACK_SERVER_ENTERPRISE_MODERATION_STATE_H
#define CLACK_SERVER_ENTERPRISE_MODERATION_STATE_H

#include <stdint.h>
#include "hub/hub_limits.h"
#include "storage/retention.h"

typedef struct {
    uint32_t retention_default_days;
    RetentionRule *retention_rules;
    uint32_t retention_rule_count;
    uint64_t barriers[HUB_MAX_BARRIERS][2];
    uint32_t barrier_count;
    int64_t last_gc_at_ms;
    uint64_t last_gc_bytes;
    int64_t next_retention_wall_ms;
} HubModerationState;

#endif
