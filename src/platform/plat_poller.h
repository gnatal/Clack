#ifndef CLACK_PLATFORM_PLAT_POLLER_H
#define CLACK_PLATFORM_PLAT_POLLER_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

#define PLAT_POLLER_IN  0x1u
#define PLAT_POLLER_OUT 0x2u
#define PLAT_POLLER_ERR 0x4u
#define PLAT_POLLER_HUP 0x8u

#define PLAT_POLLER_MAX_FD (1 << 20)

typedef struct PlatPoller PlatPoller;

typedef struct {
    int fd;
    uint32_t events;
} PlatPollerEvent;

ErrCode plat_poller_create(size_t capacity, PlatPoller **out_poller);
ErrCode plat_poller_add(PlatPoller *poller, int fd, uint32_t events);
ErrCode plat_poller_modify(PlatPoller *poller, int fd, uint32_t events);
ErrCode plat_poller_remove(PlatPoller *poller, int fd);
ErrCode plat_poller_wait(PlatPoller *poller, int timeout_ms, PlatPollerEvent *out_events, size_t cap,
                         size_t *out_count);
size_t plat_poller_count(const PlatPoller *poller);
const char *plat_poller_backend(void);
void plat_poller_destroy(PlatPoller **poller);

#endif
