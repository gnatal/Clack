#ifndef CLACK_SERVER_FEATURES_PRODUCTIVITY_PRODUCTIVITY_STATE_H
#define CLACK_SERVER_FEATURES_PRODUCTIVITY_PRODUCTIVITY_STATE_H

#include <stdint.h>

#define HUB_MAX_PINS_PER_CHANNEL   100u
#define HUB_TYPING_INTERVAL_MS     2000ll
#define HUB_READ_CURSOR_BURST      10u
#define HUB_READ_CURSOR_PER_SECOND 2u
#define HUB_BOOT_ROW_BATCH         32u
#define HUB_MAX_SCHEDULED_PER_USER 64u
#define HUB_SCHEDULED_TICK_BATCH   16u

typedef struct {
    int64_t next_scheduled_wall_ms;
} HubProductivityState;

#endif
