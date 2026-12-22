#ifndef CLACK_PLATFORM_PLAT_POLLSET_H
#define CLACK_PLATFORM_PLAT_POLLSET_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "platform/plat_net.h"

#define PLAT_POLLSET_KEY_REFRESH 0u

typedef struct PlatPollSet PlatPollSet;

ErrCode plat_pollset_create(size_t capacity, PlatPollSet **out_set);
ErrCode plat_pollset_poll(PlatPollSet *set, PlatPollFd *fds, const uint64_t *keys, size_t count, int timeout_ms,
                          int *out_ready);
size_t plat_pollset_registered(const PlatPollSet *set);
const char *plat_pollset_backend(void);
void plat_pollset_destroy(PlatPollSet **set);

#endif
