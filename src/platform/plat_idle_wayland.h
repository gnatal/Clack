#ifndef CLACK_PLATFORM_PLAT_IDLE_WAYLAND_H
#define CLACK_PLATFORM_PLAT_IDLE_WAYLAND_H

#include <stdint.h>

#include "core/err.h"

typedef struct PlatIdleWayland PlatIdleWayland;

ErrCode plat_idle_wayland_start(uint32_t threshold_ms, PlatIdleWayland **out_monitor);
void plat_idle_wayland_stop(PlatIdleWayland **monitor);
int64_t plat_idle_wayland_ms(const PlatIdleWayland *monitor);

#endif
