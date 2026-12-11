#include "crypto/keychain.h"

#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <wincred.h>

// Windows: generic credentials in the Credential Manager (Part 17). The
// vault encrypts them with the user's logon secret (DPAPI); other accounts
// on the machine cannot read them.
//
// One credential per (service, account), named "<service>/<account>". It is
// kept on this machine only (CRED_PERSIST_LOCAL_MACHINE), never roamed with
// a domain profile, matching the macOS "this device only" item.

#define KEYCHAIN_TARGET_CHARS 512

static bool account_is_valid(StrSlice account) {
    return account.ptr != NULL && account.len > 0 && account.len <= KEYCHAIN_MAX_ACCOUNT_BYTES;
}

// Builds the UTF-16 target name. Fails on invalid UTF-8 rather than
// letting Windows substitute characters (two accounts must never collide).
static bool keychain_target(const char *service, StrSlice account, wchar_t out[KEYCHAIN_TARGET_CHARS]) {
    char utf8[KEYCHAIN_TARGET_CHARS];
    int n = snprintf(utf8, sizeof(utf8), "%s/%.*s", service, (int)account.len, account.ptr);
    if (n <= 0 || (size_t)n >= sizeof(utf8)) {
        return false;
    }
    int wide = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, n + 1, out, KEYCHAIN_TARGET_CHARS);
    return wide > 0;
}

bool keychain_is_available(void) {
    return true;
}

ErrCode keychain_delete(const char *service, StrSlice account) {
    wchar_t target[KEYCHAIN_TARGET_CHARS];
    if (service == NULL || !account_is_valid(account) || !keychain_target(service, account, target)) {
        return ERR_INVALID_ARG;
    }
    if (CredDeleteW(target, CRED_TYPE_GENERIC, 0)) {
        return ERR_OK;
    }
    return (GetLastError() == ERROR_NOT_FOUND) ? ERR_OK : ERR_IO;
}

ErrCode keychain_save(const char *service, StrSlice account, ByteSlice secret) {
    wchar_t target[KEYCHAIN_TARGET_CHARS];
    if (service == NULL || !account_is_valid(account) || secret.ptr == NULL || secret.len == 0 ||
        secret.len > KEYCHAIN_MAX_SECRET_BYTES || !keychain_target(service, account, target)) {
        return ERR_INVALID_ARG;
    }
    // CredWriteW takes a non-const blob pointer but only reads it; copy into
    // a local so no const is cast away, and wipe the copy afterwards.
    BYTE blob[KEYCHAIN_MAX_SECRET_BYTES];
    memcpy(blob, secret.ptr, secret.len);
    CREDENTIALW cred;
    memset(&cred, 0, sizeof(cred));
    cred.Type = CRED_TYPE_GENERIC;
    cred.TargetName = target;
    cred.CredentialBlobSize = (DWORD)secret.len;
    cred.CredentialBlob = blob;
    cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
    // CredWriteW replaces an existing credential with the same target.
    BOOL ok = CredWriteW(&cred, 0);
    SecureZeroMemory(blob, sizeof(blob));
    return ok ? ERR_OK : ERR_IO;
}

ErrCode keychain_load(const char *service, StrSlice account, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (out_len != NULL) {
        *out_len = 0;
    }
    wchar_t target[KEYCHAIN_TARGET_CHARS];
    if (service == NULL || !account_is_valid(account) || out == NULL || out_len == NULL ||
        !keychain_target(service, account, target)) {
        return ERR_INVALID_ARG;
    }
    PCREDENTIALW cred = NULL;
    if (!CredReadW(target, CRED_TYPE_GENERIC, 0, &cred)) {
        return (GetLastError() == ERROR_NOT_FOUND) ? ERR_NOT_FOUND : ERR_IO;
    }
    ErrCode err = ERR_OK;
    size_t len = (size_t)cred->CredentialBlobSize;
    if (len == 0 || cred->CredentialBlob == NULL) {
        err = ERR_NOT_FOUND;
    } else if (len > out_cap) {
        err = ERR_BUFFER_TOO_SMALL;  // Never truncated.
    } else {
        memcpy(out, cred->CredentialBlob, len);
        *out_len = len;
    }
    if (cred->CredentialBlob != NULL) {
        SecureZeroMemory(cred->CredentialBlob, cred->CredentialBlobSize);
    }
    CredFree(cred);
    return err;
}
