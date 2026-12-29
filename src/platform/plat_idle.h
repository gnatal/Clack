#ifndef CLACK_PLATFORM_PLAT_IDLE_H
#define CLACK_PLATFORM_PLAT_IDLE_H

#include <stdint.h>

void plat_idle_start(void);
void plat_idle_stop(void);
int64_t plat_idle_ms(void);

#endif
