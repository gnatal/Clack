#ifndef CLACK_NET_PUSH_PAYLOAD_H
#define CLACK_NET_PUSH_PAYLOAD_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

#define PUSH_WORKSPACE_ID_BYTES 16u
#define PUSH_PAYLOAD_BYTES 256u

typedef enum {
    PUSH_PROVIDER_APNS,
    PUSH_PROVIDER_FCM,
} PushProvider;

typedef struct {
    uint8_t workspace_id[PUSH_WORKSPACE_ID_BYTES];
    uint64_t channel_id;
    uint64_t message_id;
} PushWakeup;

ErrCode push_payload_build(PushProvider provider, const PushWakeup *wakeup, char out[PUSH_PAYLOAD_BYTES]);

ErrCode push_payload_parse(const char *body, size_t len, PushWakeup *out);

#endif
