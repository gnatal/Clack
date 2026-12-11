#include "crypto/keychain.h"

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <limits.h>
#include <string.h>

// macOS: generic-password items through the SecItem API. The secret is
// never logged; error paths report only the OSStatus class.

static bool account_is_valid(StrSlice account) {
    return account.ptr != NULL && account.len > 0 && account.len <= KEYCHAIN_MAX_ACCOUNT_BYTES;
}

static CFStringRef cf_string(const char *ptr, size_t len) {
    if (len > (size_t)LONG_MAX) {
        return NULL;
    }
    return CFStringCreateWithBytes(kCFAllocatorDefault, (const UInt8 *)ptr, (CFIndex)len, kCFStringEncodingUTF8,
                                   false);
}

// Builds the (class, service, account) query shared by every call. The
// caller adds its own keys and releases the dictionary.
static CFMutableDictionaryRef keychain_query(const char *service, StrSlice account) {
    CFStringRef cf_service = cf_string(service, strlen(service));
    CFStringRef cf_account = cf_string(account.ptr, account.len);
    CFMutableDictionaryRef query = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                                             &kCFTypeDictionaryValueCallBacks);
    if (cf_service != NULL && cf_account != NULL && query != NULL) {
        CFDictionarySetValue(query, kSecClass, kSecClassGenericPassword);
        CFDictionarySetValue(query, kSecAttrService, cf_service);
        CFDictionarySetValue(query, kSecAttrAccount, cf_account);
    } else if (query != NULL) {
        CFRelease(query);
        query = NULL;
    }
    if (cf_service != NULL) {
        CFRelease(cf_service);
    }
    if (cf_account != NULL) {
        CFRelease(cf_account);
    }
    return query;
}

bool keychain_is_available(void) {
    return true;
}

ErrCode keychain_delete(const char *service, StrSlice account) {
    if (service == NULL || !account_is_valid(account)) {
        return ERR_INVALID_ARG;
    }
    CFMutableDictionaryRef query = keychain_query(service, account);
    if (query == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    OSStatus status = SecItemDelete(query);
    CFRelease(query);
    return (status == errSecSuccess || status == errSecItemNotFound) ? ERR_OK : ERR_IO;
}

ErrCode keychain_save(const char *service, StrSlice account, ByteSlice secret) {
    if (service == NULL || !account_is_valid(account) || secret.ptr == NULL || secret.len == 0 ||
        secret.len > KEYCHAIN_MAX_SECRET_BYTES) {
        return ERR_INVALID_ARG;
    }
    // Replace, not update: simpler, and the item's attributes never change.
    ErrCode err = keychain_delete(service, account);
    if (err != ERR_OK) {
        return err;
    }
    CFMutableDictionaryRef query = keychain_query(service, account);
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, secret.ptr, (CFIndex)secret.len);
    if (query == NULL || data == NULL) {
        err = ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    CFDictionarySetValue(query, kSecValueData, data);
    // Readable only while this Mac is unlocked, and never synced or migrated
    // to another device by a backup.
    CFDictionarySetValue(query, kSecAttrAccessible, kSecAttrAccessibleWhenUnlockedThisDeviceOnly);
    err = (SecItemAdd(query, NULL) == errSecSuccess) ? ERR_OK : ERR_IO;

cleanup:
    if (data != NULL) {
        CFRelease(data);
    }
    if (query != NULL) {
        CFRelease(query);
    }
    return err;
}

static ErrCode keychain_copy_out(CFDataRef data, uint8_t *out, size_t out_cap, size_t *out_len) {
    CFIndex length = CFDataGetLength(data);
    if (length <= 0) {
        return ERR_NOT_FOUND;
    }
    if ((size_t)length > out_cap) {
        return ERR_BUFFER_TOO_SMALL;
    }
    memcpy(out, CFDataGetBytePtr(data), (size_t)length);
    *out_len = (size_t)length;
    return ERR_OK;
}

ErrCode keychain_load(const char *service, StrSlice account, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (out_len != NULL) {
        *out_len = 0;
    }
    if (service == NULL || !account_is_valid(account) || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    CFMutableDictionaryRef query = keychain_query(service, account);
    if (query == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    CFDictionarySetValue(query, kSecReturnData, kCFBooleanTrue);
    CFDictionarySetValue(query, kSecMatchLimit, kSecMatchLimitOne);
    CFTypeRef result = NULL;
    OSStatus status = SecItemCopyMatching(query, &result);
    CFRelease(query);
    if (status == errSecItemNotFound) {
        return ERR_NOT_FOUND;
    }
    if (status != errSecSuccess || result == NULL || CFGetTypeID(result) != CFDataGetTypeID()) {
        if (result != NULL) {
            CFRelease(result);
        }
        return ERR_IO;
    }
    ErrCode err = keychain_copy_out((CFDataRef)result, out, out_cap, out_len);
    CFRelease(result);
    return err;
}
