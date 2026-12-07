#include "crypto/keychain.h"

// Platforms without a supported keychain: tokens are never persisted, so
// the person signs in on each launch. Deliberately no file fallback, which
// would store a credential in plaintext.

bool keychain_is_available(void) {
    return false;
}

ErrCode keychain_save(const char *service, StrSlice account, ByteSlice secret) {
    (void)service;
    (void)account;
    (void)secret;
    return ERR_UNAVAILABLE;
}

ErrCode keychain_load(const char *service, StrSlice account, uint8_t *out, size_t out_cap, size_t *out_len) {
    (void)service;
    (void)account;
    (void)out;
    (void)out_cap;
    if (out_len != NULL) {
        *out_len = 0;
    }
    return ERR_UNAVAILABLE;
}

ErrCode keychain_delete(const char *service, StrSlice account) {
    (void)service;
    (void)account;
    return ERR_UNAVAILABLE;
}
