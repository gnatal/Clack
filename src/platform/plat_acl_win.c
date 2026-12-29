#include "platform/plat_acl_win.h"

#include <aclapi.h>
#include <stdlib.h>
#include <string.h>

#define ACL_INHERIT_FLAGS (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)
#define ACL_ACE_OVERHEAD  (sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD))

typedef struct {
    PSID user;
    PSID system;
    BYTE full_flags;
    bool has_user;
    bool has_system;
    bool has_dropped;
} AclScan;

bool plat_win_current_user(PlatWinSid *out) {
    HANDLE token = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    union {
        TOKEN_USER user;
        BYTE bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } info = {0};
    DWORD len = 0;
    bool is_ok = GetTokenInformation(token, TokenUser, &info, sizeof(info), &len) &&
                 CopySid(sizeof(*out), &out->sid, info.user.User.Sid);
    CloseHandle(token);
    return is_ok;
}

static bool acl_is_domain_account(PSID sid, DWORD count) {
    if (count != 5u) {
        return false;
    }
    switch (*GetSidSubAuthority(sid, 4)) {
    case DOMAIN_USER_RID_GUEST:
    case DOMAIN_GROUP_RID_USERS:
    case DOMAIN_GROUP_RID_GUESTS:
    case DOMAIN_GROUP_RID_COMPUTERS:
        return false;
    default:
        return true;
    }
}

static bool acl_is_nt_account(PSID sid, DWORD count) {
    switch (*GetSidSubAuthority(sid, 0)) {
    case SECURITY_LOCAL_SYSTEM_RID:
    case SECURITY_LOCAL_SERVICE_RID:
    case SECURITY_NETWORK_SERVICE_RID:
        return count == 1u;
    case SECURITY_BUILTIN_DOMAIN_RID:
        return count == 2u && *GetSidSubAuthority(sid, 1) == DOMAIN_ALIAS_RID_ADMINS;
    case SECURITY_SERVICE_ID_BASE_RID:
        return count > 2u;
    case SECURITY_NT_NON_UNIQUE:
        return acl_is_domain_account(sid, count);
    default:
        return false;
    }
}

static bool acl_is_specific_account(PSID sid) {
    DWORD count = *GetSidSubAuthorityCount(sid);
    if (count == 0) {
        return false;
    }
    static const BYTE zeros[5] = {0};
    const SID_IDENTIFIER_AUTHORITY *authority = GetSidIdentifierAuthority(sid);
    if (memcmp(authority->Value, zeros, sizeof(zeros)) != 0) {
        return false;
    }
    switch (authority->Value[5]) {
    case 3:  return count == 1u && *GetSidSubAuthority(sid, 0) == SECURITY_CREATOR_OWNER_RIGHTS_RID;
    case 5:  return acl_is_nt_account(sid, count);
    case 12: return *GetSidSubAuthority(sid, 0) == 1u;
    default: return false;
    }
}

static bool acl_should_keep(ACE_HEADER *ace) {
    if (ace->AceType == ACCESS_DENIED_ACE_TYPE) {
        return true;
    }
    return ace->AceType == ACCESS_ALLOWED_ACE_TYPE &&
           acl_is_specific_account((PSID)&((ACCESS_ALLOWED_ACE *)ace)->SidStart);
}

static void acl_scan_ace(AclScan *scan, ACE_HEADER *header) {
    if (!acl_should_keep(header)) {
        scan->has_dropped = true;
        return;
    }
    ACCESS_ALLOWED_ACE *ace = (ACCESS_ALLOWED_ACE *)header;
    bool is_full = header->AceType == ACCESS_ALLOWED_ACE_TYPE && (ace->Mask & FILE_ALL_ACCESS) == FILE_ALL_ACCESS &&
                   (header->AceFlags & (INHERIT_ONLY_ACE | NO_PROPAGATE_INHERIT_ACE)) == 0 &&
                   (header->AceFlags & ACL_INHERIT_FLAGS) == scan->full_flags;
    if (is_full) {
        PSID sid = (PSID)&ace->SidStart;
        scan->has_user = scan->has_user || EqualSid(sid, scan->user);
        scan->has_system = scan->has_system || EqualSid(sid, scan->system);
    }
}

static DWORD acl_copy_kept(PACL from, PACL to) {
    for (DWORD i = 0; from != NULL && i < from->AceCount; i++) {
        void *ace = NULL;
        if (!GetAce(from, i, &ace)) {
            return GetLastError();
        }
        if (!acl_should_keep(ace)) {
            continue;
        }
        if (!AddAce(to, ACL_REVISION, MAXDWORD, ace, ((ACE_HEADER *)ace)->AceSize)) {
            return GetLastError();
        }
        void *copy = NULL;
        if (!GetAce(to, (DWORD)to->AceCount - 1u, &copy)) {
            return GetLastError();
        }
        ((ACE_HEADER *)copy)->AceFlags &= (BYTE)~INHERITED_ACE;
    }
    return ERROR_SUCCESS;
}

static DWORD acl_build(PACL old, const AclScan *scan, PACL *out_acl) {
    size_t size = ((old != NULL) ? old->AclSize : sizeof(ACL)) + 2u * (ACL_ACE_OVERHEAD + SECURITY_MAX_SID_SIZE);
    if (size > MAXWORD) {
        return ERROR_INVALID_ACL;
    }
    PACL acl = calloc(1, size);
    if (acl == NULL) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    DWORD rc = InitializeAcl(acl, (DWORD)size, ACL_REVISION) ? acl_copy_kept(old, acl) : GetLastError();
    if (rc == ERROR_SUCCESS && !scan->has_user &&
        !AddAccessAllowedAceEx(acl, ACL_REVISION, scan->full_flags, FILE_ALL_ACCESS, scan->user)) {
        rc = GetLastError();
    }
    if (rc == ERROR_SUCCESS && !scan->has_system &&
        !AddAccessAllowedAceEx(acl, ACL_REVISION, scan->full_flags, FILE_ALL_ACCESS, scan->system)) {
        rc = GetLastError();
    }
    if (rc != ERROR_SUCCESS) {
        free(acl);
        return rc;
    }
    *out_acl = acl;
    return ERROR_SUCCESS;
}

DWORD plat_win_private_acl(PACL old, bool is_protected, bool is_dir, PACL *out_acl) {
    *out_acl = NULL;
    PlatWinSid user = {0};
    PlatWinSid system = {0};
    DWORD sid_len = sizeof(system);
    if (!plat_win_current_user(&user) || !CreateWellKnownSid(WinLocalSystemSid, NULL, &system.sid, &sid_len)) {
        return GetLastError();
    }
    AclScan scan = {.user = &user.sid, .system = &system.sid, .full_flags = is_dir ? ACL_INHERIT_FLAGS : 0};
    scan.has_dropped = old == NULL;
    for (DWORD i = 0; old != NULL && i < old->AceCount; i++) {
        void *ace = NULL;
        if (!GetAce(old, i, &ace)) {
            return GetLastError();
        }
        acl_scan_ace(&scan, ace);
    }
    if (is_protected && !scan.has_dropped && scan.has_user && scan.has_system) {
        return ERROR_SUCCESS;
    }
    return acl_build(old, &scan, out_acl);
}

DWORD plat_win_make_private(const wchar_t *path, bool is_dir) {
    PACL old = NULL;
    PACL acl = NULL;
    PSECURITY_DESCRIPTOR descriptor = NULL;
    DWORD rc = GetNamedSecurityInfoW(path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &old, NULL,
                                     &descriptor);
    if (rc != ERROR_SUCCESS) {
        return rc;
    }
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    bool is_protected = GetSecurityDescriptorControl(descriptor, &control, &revision) &&
                        (control & SE_DACL_PROTECTED) != 0;
    rc = plat_win_private_acl(old, is_protected, is_dir, &acl);
    if (rc == ERROR_SUCCESS && acl != NULL) {
        rc = SetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT,
                                   DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL, acl,
                                   NULL);
    }
    free(acl);
    LocalFree(descriptor);
    return rc;
}
