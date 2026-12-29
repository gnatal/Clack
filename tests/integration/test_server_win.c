#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "platform/plat_acl_win.h"
#include "platform/plat_fs.h"
#include "platform/plat_reload.h"
#include "test_util.h"

static bool path_make(char *out, size_t cap, const char *suffix) {
    int n = snprintf(out, cap, "%s/server-win-%lu%s", CLACK_TEST_TMP_DIR, GetCurrentProcessId(), suffix);
    return n > 0 && (size_t)n < cap;
}

static bool set_sddl(const char *path, const char *sddl) {
    PSECURITY_DESCRIPTOR sd = NULL;
    BOOL has_dacl = FALSE;
    BOOL is_default = FALSE;
    PACL dacl = NULL;
    bool is_ok = ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl, SDDL_REVISION_1, &sd, NULL) &&
                 GetSecurityDescriptorDacl(sd, &has_dacl, &dacl, &is_default) &&
                 SetNamedSecurityInfoA((LPSTR)path, SE_FILE_OBJECT,
                                       DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL,
                                       dacl, NULL) == ERROR_SUCCESS;
    LocalFree(sd);
    return is_ok;
}

static bool acl_has(PACL dacl, const char *sid_text, BYTE type) {
    PSID sid = NULL;
    bool is_found = false;
    if (dacl == NULL || !ConvertStringSidToSidA(sid_text, &sid)) {
        return false;
    }
    for (DWORD i = 0; i < dacl->AceCount; i++) {
        void *ace = NULL;
        if (GetAce(dacl, i, &ace) && ((ACE_HEADER *)ace)->AceType == type &&
            EqualSid((PSID)&((ACCESS_ALLOWED_ACE *)ace)->SidStart, sid)) {
            is_found = true;
        }
    }
    LocalFree(sid);
    return is_found;
}

static bool grants(const char *path, const char *sid_text) {
    PSECURITY_DESCRIPTOR sd = NULL;
    PACL dacl = NULL;
    bool is_granted = GetNamedSecurityInfoA(path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL,
                                            &sd) == ERROR_SUCCESS &&
                      acl_has(dacl, sid_text, ACCESS_ALLOWED_ACE_TYPE);
    LocalFree(sd);
    return is_granted;
}

static bool is_wine(void) {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    return ntdll != NULL && GetProcAddress(ntdll, "wine_get_version") != NULL;
}

static bool current_user_text(char *out, size_t cap) {
    PlatWinSid user = {0};
    LPSTR text = NULL;
    if (!plat_win_current_user(&user) || !ConvertSidToStringSidA(&user.sid, &text)) {
        return false;
    }
    int n = snprintf(out, cap, "%s", text);
    LocalFree(text);
    return n > 0 && (size_t)n < cap;
}

#define SID_EVERYONE      "S-1-1-0"
#define SID_AUTHENTICATED "S-1-5-11"
#define SID_USERS         "S-1-5-32-545"
#define SID_ADMINS        "S-1-5-32-544"
#define SID_SYSTEM        "S-1-5-18"
#define SID_LOCAL_SERVICE "S-1-5-19"
#define SID_HUB_SERVICE   "S-1-5-80-1-2-3-4-5"
#define SID_ALL_SERVICES  "S-1-5-80-0"
#define SID_ACCOUNT       "S-1-5-21-1-2-3-1001"
#define SID_DOMAIN_USERS  "S-1-5-21-1-2-3-513"

#define DIR_SDDL "D:(D;OICI;FW;;;" SID_LOCAL_SERVICE ")(A;OICI;FA;;;WD)(A;OICI;FA;;;AU)(A;OICIID;FR;;;BU)" \
                 "(A;OICIID;FA;;;BA)(A;OICI;FA;;;LS)(A;OICIIO;GA;;;CO)(A;OICI;FA;;;" SID_HUB_SERVICE ")" \
                 "(A;OICI;FR;;;" SID_ALL_SERVICES ")(A;OICI;FA;;;" SID_ACCOUNT ")(A;OICI;FR;;;" SID_DOMAIN_USERS ")"

static void test_acl_rules(void) {
    char user[SECURITY_MAX_SID_SIZE * 4];
    PSECURITY_DESCRIPTOR sd = NULL;
    BOOL has_dacl = FALSE;
    BOOL is_default = FALSE;
    PACL old = NULL;
    PACL acl = NULL;
    CHECK(current_user_text(user, sizeof(user)));
    CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorA(DIR_SDDL, SDDL_REVISION_1, &sd, NULL));
    CHECK(GetSecurityDescriptorDacl(sd, &has_dacl, &old, &is_default) && old != NULL && old->AceCount == 11);
    CHECK(plat_win_private_acl(old, false, true, &acl) == ERROR_SUCCESS && acl != NULL);
    static const char *const DROPPED[] = {SID_EVERYONE, SID_AUTHENTICATED, SID_USERS, SID_ALL_SERVICES,
                                          SID_DOMAIN_USERS, "S-1-3-0"};
    for (size_t i = 0; i < sizeof(DROPPED) / sizeof(DROPPED[0]); i++) {
        CHECK(acl_has(old, DROPPED[i], ACCESS_ALLOWED_ACE_TYPE) && !acl_has(acl, DROPPED[i], ACCESS_ALLOWED_ACE_TYPE));
    }
    const char *const kept[] = {SID_ADMINS, SID_SYSTEM, SID_LOCAL_SERVICE, SID_HUB_SERVICE, SID_ACCOUNT, user};
    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i++) {
        CHECK(acl_has(acl, kept[i], ACCESS_ALLOWED_ACE_TYPE));
    }
    CHECK(acl_has(acl, SID_LOCAL_SERVICE, ACCESS_DENIED_ACE_TYPE));
    for (DWORD i = 0; acl != NULL && i < acl->AceCount; i++) {
        void *ace = NULL;
        CHECK(GetAce(acl, i, &ace) && (((ACE_HEADER *)ace)->AceFlags & INHERITED_ACE) == 0);
    }
    PACL again = NULL;
    CHECK(plat_win_private_acl(acl, true, true, &again) == ERROR_SUCCESS && again == NULL);
    CHECK(plat_win_private_acl(acl, false, true, &again) == ERROR_SUCCESS && again != NULL);
    free(again);
    free(acl);
    LocalFree(sd);

    CHECK(plat_win_private_acl(NULL, true, false, &acl) == ERROR_SUCCESS && acl != NULL);
    CHECK(acl_has(acl, user, ACCESS_ALLOWED_ACE_TYPE) && acl_has(acl, SID_SYSTEM, ACCESS_ALLOWED_ACE_TYPE));
    CHECK(!acl_has(acl, SID_EVERYONE, ACCESS_ALLOWED_ACE_TYPE));
    free(acl);
}

static void check_private(const char *path, const char *user) {
    CHECK(!grants(path, SID_EVERYONE));
    CHECK(!grants(path, SID_AUTHENTICATED));
    CHECK(!grants(path, SID_USERS));
    CHECK(!grants(path, SID_ALL_SERVICES));
    CHECK(!grants(path, SID_DOMAIN_USERS));
    CHECK(grants(path, SID_ADMINS));
    CHECK(grants(path, SID_SYSTEM));
    CHECK(grants(path, SID_LOCAL_SERVICE));
    CHECK(grants(path, SID_HUB_SERVICE));
    CHECK(grants(path, SID_ACCOUNT));
    CHECK(grants(path, user));
}

static void test_private_folder(void) {
    if (is_wine()) {
        fprintf(stderr, "  SKIP: Wine does not keep Windows permissions\n");
        return;
    }
    char dir[512];
    char file[512];
    char user[SECURITY_MAX_SID_SIZE * 4];
    CHECK(path_make(dir, sizeof(dir), "-dir") && path_make(file, sizeof(file), "-dir/hub.db-wal"));
    CHECK(current_user_text(user, sizeof(user)));
    CHECK(plat_mkdir_private(dir) == 0);
    CHECK(!grants(dir, SID_USERS) && !grants(dir, SID_EVERYONE) && grants(dir, user) && grants(dir, SID_SYSTEM));

    CHECK(set_sddl(dir, DIR_SDDL));
    CHECK(grants(dir, SID_USERS) && grants(dir, SID_HUB_SERVICE));
    plat_chmod_private_dir(dir);
    check_private(dir, user);
    plat_chmod_private_dir(dir);
    check_private(dir, user);

    FILE *f = plat_fopen(file, "w");
    CHECK(f != NULL && fclose(f) == 0);
    check_private(file, user);
    CHECK(set_sddl(file, "D:(D;;FW;;;LS)(A;;FR;;;WD)(A;;FA;;;BA)(A;;FA;;;LS)(A;;FA;;;" SID_HUB_SERVICE ")"
                         "(A;;FR;;;" SID_ACCOUNT ")"));
    plat_chmod_private_file(file);
    check_private(file, user);
    CHECK(plat_unlink(file) == 0);
    CHECK(plat_rmdir(dir) == 0);
}

static void count_reload(void *userdata) {
    ReleaseSemaphore((HANDLE)userdata, 1, NULL);
}

static void test_reload_signal(void) {
    char name[64];
    snprintf(name, sizeof(name), "test-%lu", GetCurrentProcessId());
    CHECK(plat_reload_signal(name) == ERR_NOT_FOUND);
    HANDLE calls = CreateSemaphoreW(NULL, 0, 10, NULL);
    PlatReload *reload = NULL;
    CHECK(plat_reload_listen("bad\\name", count_reload, calls, &reload) == ERR_INVALID_ARG && reload == NULL);
    CHECK(plat_reload_listen(name, count_reload, calls, &reload) == ERR_OK);
    for (int i = 0; i < 3; i++) {
        CHECK(plat_reload_signal(name) == ERR_OK);
        CHECK(WaitForSingleObject(calls, 5000) == WAIT_OBJECT_0);
    }
    CHECK(plat_reload_signal("another-hub") == ERR_NOT_FOUND);
    plat_reload_close(&reload);
    CHECK(reload == NULL);
    CHECK(plat_reload_signal(name) == ERR_NOT_FOUND);
    CHECK(WaitForSingleObject(calls, 0) == WAIT_TIMEOUT);
    CloseHandle(calls);
}

static void test_reload_identity(void) {
    char a[1024];
    char b[1024];
    CHECK(plat_reload_identity("Hub.db", a, sizeof(a)) == ERR_OK);
    CHECK(plat_reload_identity("./sub/../hub.DB", b, sizeof(b)) == ERR_OK);
    CHECK(strcmp(a, b) == 0 && strlen(a) > strlen("hub.db"));
    CHECK(plat_reload_identity("other.db", b, sizeof(b)) == ERR_OK && strcmp(a, b) != 0);
    char tiny[4];
    CHECK(plat_reload_identity("Hub.db", tiny, sizeof(tiny)) == ERR_BUFFER_TOO_SMALL);
    CHECK(plat_reload_identity("bad\xFF", a, sizeof(a)) == ERR_INVALID_ARG);
}

int main(void) {
    RUN_TEST(test_acl_rules);
    RUN_TEST(test_private_folder);
    RUN_TEST(test_reload_signal);
    RUN_TEST(test_reload_identity);
    return test_finish("server_win");
}
