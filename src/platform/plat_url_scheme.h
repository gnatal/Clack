#ifndef CLACK_PLATFORM_PLAT_URL_SCHEME_H
#define CLACK_PLATFORM_PLAT_URL_SCHEME_H

// Registers this executable as the current user's handler for clack://
// links (Part 17). No administrator rights are needed.
//
//   Windows  HKCU\Software\Classes\clack, command:
//              "<exe>" --url-handler "%1"
//   Linux    $XDG_DATA_HOME/applications/clack.desktop, Exec:
//              "<exe>" --url-handler %u
//            then `xdg-mime default clack.desktop x-scheme-handler/clack`.
//   macOS    the app bundle's Info.plist declares the scheme
//            (deploy/url-scheme/Info.plist.snippet): ERR_UNAVAILABLE here.
//
// --url-handler makes the client accept exactly one argument, the link, and
// nothing else: a link crafted to break out of the quotes cannot smuggle in
// options such as --data-dir or --font (see cli.c).

#include <stddef.h>

#include "core/err.h"

#define PLAT_URL_HANDLER_FLAG "--url-handler"

ErrCode plat_url_scheme_register(void);

// Pure helpers, exposed for tests.
// The .desktop Exec= value for `exe`: the path double-quoted with the
// desktop-entry escapes (\\", \\`, \\$, \\\\, %%), then the flag and %u.
// ERR_INVALID_ARG for control characters or a relative path.
ErrCode plat_desktop_exec_line(const char *exe, char *out, size_t cap);
// The Windows registry command for `exe` (UTF-8). ERR_INVALID_ARG when the
// path contains a double quote (impossible in a real Windows path).
ErrCode plat_windows_url_command(const char *exe, char *out, size_t cap);

#endif
