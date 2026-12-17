#ifndef CLACK_NET_PUSH_PAYLOAD_H
#define CLACK_NET_PUSH_PAYLOAD_H

// Part 22: the zero-knowledge mobile wake-up push. Apple APNs and Google FCM
// see every payload, so a payload carries only opaque IDs; the device's
// notification extension fetches the message over its own TLS link and
// decrypts it locally before it shows a banner.
//
// The builder's signature takes no text at all, so a caller cannot leak a
// preview by mistake, and every payload has the same length so its size
// says nothing about the message either.

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

#define PUSH_WORKSPACE_ID_BYTES 16u
// Every payload is exactly this long (fits APNs' 4 KiB and FCM's 4 KiB).
#define PUSH_PAYLOAD_BYTES 256u

typedef enum {
    PUSH_PROVIDER_APNS,  // iOS: content-available + mutable-content wake-up.
    PUSH_PROVIDER_FCM,   // Android: high-priority data-only message.
} PushProvider;

typedef struct {
    uint8_t workspace_id[PUSH_WORKSPACE_ID_BYTES];  // Random per hub, not the hub's name or host.
    uint64_t channel_id;
    uint64_t message_id;
} PushWakeup;

// Writes a NUL-terminated JSON body of exactly PUSH_PAYLOAD_BYTES - 1 bytes
// (space-padded) into out[PUSH_PAYLOAD_BYTES].
ErrCode push_payload_build(PushProvider provider, const PushWakeup *wakeup, char out[PUSH_PAYLOAD_BYTES]);

// Device side: reads the IDs back. Anything but the exact shape is refused.
ErrCode push_payload_parse(const char *body, size_t len, PushWakeup *out);

#endif
