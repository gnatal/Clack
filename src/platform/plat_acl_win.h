#ifndef CLACK_PLATFORM_PLAT_ACL_WIN_H
#define CLACK_PLATFORM_PLAT_ACL_WIN_H

#include <stdbool.h>
#include <windows.h>

typedef union {
    SID sid;
    BYTE bytes[SECURITY_MAX_SID_SIZE];
} PlatWinSid;

bool plat_win_current_user(PlatWinSid *out);
DWORD plat_win_private_acl(PACL old, bool is_protected, bool is_dir, PACL *out_acl);
DWORD plat_win_make_private(const wchar_t *path, bool is_dir);

#endif
