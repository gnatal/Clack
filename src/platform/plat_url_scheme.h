#ifndef CLACK_PLATFORM_PLAT_URL_SCHEME_H
#define CLACK_PLATFORM_PLAT_URL_SCHEME_H

#include <stddef.h>

#include "core/err.h"

#define PLAT_URL_HANDLER_FLAG "--url-handler"

ErrCode plat_url_scheme_register(void);

ErrCode plat_desktop_exec_line(const char *exe, char *out, size_t cap);
ErrCode plat_windows_url_command(const char *exe, char *out, size_t cap);

#endif
