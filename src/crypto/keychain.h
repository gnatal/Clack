#ifndef CLACK_CRYPTO_KEYCHAIN_H
#define CLACK_CRYPTO_KEYCHAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Session tokens live in the OS keychain (Part 5), never in the SQLite file
// or a config file: the keychain encrypts them at rest and ties access to
// this user's login. Items are generic passwords keyed by (service, account);
// the account is "user@host:port", so each identity gets its own item.
//
// Backends (Part 17): macOS Keychain (keychain_macos.c), Windows Credential
// Manager (keychain_win32.c) and the Linux Secret Service via libsecret
// (keychain_linux.c). Where none is present (no libsecret at build time, or
// no Secret Service running) every call returns ERR_UNAVAILABLE and the
// client keeps the token in memory only (sign in on each launch).

#define KEYCHAIN_SERVICE           "app.clack.session"
#define KEYCHAIN_E2EE_SERVICE      "app.clack.e2ee.identity"
#define KEYCHAIN_E2EE_WRAP_SERVICE "app.clack.e2ee.wrap"
#define KEYCHAIN_DB_SERVICE        "app.clack.db"  // Part 10: local cache master key.
#define KEYCHAIN_MAX_ACCOUNT_BYTES 320u
#define KEYCHAIN_MAX_SECRET_BYTES  512u

bool keychain_is_available(void);
// Creates or replaces the item.
ErrCode keychain_save(const char *service, StrSlice account, ByteSlice secret);
// ERR_NOT_FOUND if there is no item; ERR_BUFFER_TOO_SMALL if it does not fit
// (never truncated). *out_len is 0 on every failure.
ErrCode keychain_load(const char *service, StrSlice account, uint8_t *out, size_t out_cap, size_t *out_len);
// Deleting an item that does not exist is not an error.
ErrCode keychain_delete(const char *service, StrSlice account);

#endif
