#ifndef CLACK_CRYPTO_KEYCHAIN_H
#define CLACK_CRYPTO_KEYCHAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define KEYCHAIN_SERVICE           "app.clack.session"
#define KEYCHAIN_E2EE_SERVICE      "app.clack.e2ee.identity"
#define KEYCHAIN_E2EE_WRAP_SERVICE "app.clack.e2ee.wrap"
#define KEYCHAIN_DB_SERVICE        "app.clack.db"
#define KEYCHAIN_DB_GUARD_SERVICE  "app.clack.db.generation"
#define KEYCHAIN_MAX_ACCOUNT_BYTES 320u
#define KEYCHAIN_MAX_SECRET_BYTES  512u

bool keychain_is_available(void);
ErrCode keychain_save(const char *service, StrSlice account, ByteSlice secret);
ErrCode keychain_load(const char *service, StrSlice account, uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode keychain_delete(const char *service, StrSlice account);

#endif
