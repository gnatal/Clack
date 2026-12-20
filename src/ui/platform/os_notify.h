#ifndef CLACK_UI_OS_NOTIFY_H
#define CLACK_UI_OS_NOTIFY_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

typedef struct OsNotify OsNotify;

typedef enum {
    OS_NOTIFY_ACTION_NONE,
    OS_NOTIFY_ACTION_SHOW,
    OS_NOTIFY_ACTION_TOGGLE_DND,
    OS_NOTIFY_ACTION_QUIT,
    OS_NOTIFY_ACTION_OPEN_TARGET,
} OsNotifyAction;

typedef struct {
    uint64_t channel_id;
    uint64_t message_id;
} OsNotifyTarget;

typedef void (*OsNotifyWakeFn)(void *userdata);

ErrCode os_notify_create(SDL_Window *window, OsNotifyWakeFn wake_fn, void *wake_userdata, OsNotify **out);
void os_notify_destroy(OsNotify **notify);

void os_notify_banner(OsNotify *notify, StrSlice title, StrSlice body);
void os_notify_banner_for(OsNotify *notify, StrSlice title, StrSlice body, OsNotifyTarget target);
void os_notify_on_target_clicked(OsNotify *notify, OsNotifyTarget target);
bool os_notify_take_target(OsNotify *notify, OsNotifyTarget *out_target);
void os_notify_sound(OsNotify *notify);
void os_notify_attention(OsNotify *notify);
void os_notify_set_badge(OsNotify *notify, uint32_t count);
void os_notify_set_dnd(OsNotify *notify, bool is_dnd);
OsNotifyAction os_notify_poll(OsNotify *notify);
int64_t os_notify_system_idle_ms(void);

#endif
