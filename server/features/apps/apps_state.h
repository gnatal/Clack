#ifndef CLACK_SERVER_FEATURES_APPS_APPS_STATE_H
#define CLACK_SERVER_FEATURES_APPS_APPS_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "crypto/auth.h"
#include "hub/hub_limits.h"
#include "net/protocol.h"
#include "ops/hub_http.h"

typedef struct {
    uint64_t id;
    uint64_t bot_id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    char usage[PROTO_MAX_COMMAND_USAGE_BYTES + 1];
    char description[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
} HubCommand;

typedef struct {
    uint64_t id;
    uint64_t bot_id;
    uint64_t channel_id;
    char label[PROTO_MAX_NAME_BYTES + 1];
    uint8_t secret_hash[AUTH_SECRET_HASH_BYTES];
    int64_t created_at_ms;
    int64_t last_used_ms;
    uint32_t delivered;
    uint32_t failed;
} HubWebhook;

typedef struct {
    uint64_t id;
    uint64_t user_id;
    uint64_t bot_id;
    uint64_t channel_id;
    int64_t expires_ms;
    uint32_t responses_left;
} HubInteraction;

typedef struct {
    int64_t at_ms;
    ProtoDeliveryKind kind;
    uint64_t bot_id;
    uint64_t channel_id;
    char detail[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
} HubDelivery;

typedef struct {
    HubCommand *commands;
    uint32_t command_count;
    HubWebhook *webhooks;
    uint32_t webhook_count;
    HubInteraction *interactions;
    uint32_t next_interaction;
    HubDelivery *deliveries;
    uint64_t delivery_total;
    HubHttpListener hooks;
} HubAppsState;

#endif
