#ifndef CLACK_MEDIA_SCREEN_PORTAL_H
#define CLACK_MEDIA_SCREEN_PORTAL_H

#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"

#define SCREEN_PORTAL_MONITOR 1u
#define SCREEN_PORTAL_WINDOW  2u

typedef struct ScreenPortal ScreenPortal;

ErrCode screen_portal_create(ScreenPortal **out_portal);

ErrCode screen_portal_open(ScreenPortal *portal, uint32_t source_types, int *out_fd, uint32_t *out_node_id);

bool screen_portal_wait(ScreenPortal *portal);

void screen_portal_wake(ScreenPortal *portal);

void screen_portal_cancel(ScreenPortal *portal);

void screen_portal_end_session(ScreenPortal *portal);

void screen_portal_destroy(ScreenPortal **portal);

#endif
