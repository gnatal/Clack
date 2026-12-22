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
#define HUB_MAX_USER_GROUPS        256u
#define HUB_MAX_DEVICE_LINKS       64u
#define HUB_MAX_HUDDLES            32u
#define HUB_MAX_BARRIERS           64u
#define HUB_RETENTION_INTERVAL_MS  (6ll * 60 * 60 * 1000)

#endif
