#include "crypto/keychain.h"

#include <libsecret/secret.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "core/log.h"

// Linux: the freedesktop Secret Service over D-Bus (GNOME Keyring, KWallet,
// KeePassXC), through libsecret (Part 17). Items live in the default
// collection, which the desktop unlocks with the login password.
//
// Minimal window managers and headless sessions often run no Secret Service.
// keychain_is_available() then says no, once, with a warning, and the client
// keeps sessions in memory only. There is deliberately no file fallback.

#define KEYCHAIN_MIME "application/octet-stream"

static const SecretSchema g_schema = {
    .name = "app.clack.Secret",
    .flags = SECRET_SCHEMA_NONE,
    .attributes =
        {
            {"service", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {"account", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {NULL, 0},
        },
};

static atomic_int g_available;  // 0 = not probed, 1 = yes, 2 = no.

static bool account_is_valid(StrSlice account) {
    return account.ptr != NULL && account.len > 0 && account.len <= KEYCHAIN_MAX_ACCOUNT_BYTES;
}

// Attribute values are NUL-terminated strings; the account is a slice.
static bool keychain_account_cstr(StrSlice account, char out[KEYCHAIN_MAX_ACCOUNT_BYTES + 1u]) {
    if (!account_is_valid(account) || memchr(account.ptr, '\0', account.len) != NULL) {
        return false;
    }
    memcpy(out, account.ptr, account.len);
    out[account.len] = '\0';
    return true;
}

bool keychain_is_available(void) {
    int state = atomic_load(&g_available);
    if (state != 0) {
        return state == 1;
    }
    GError *error = NULL;
    SecretService *service = secret_service_get_sync(SECRET_SERVICE_NONE, NULL, &error);
    bool is_up = service != NULL;
    if (service != NULL) {
        g_object_unref(service);
    }
    if (!is_up) {
        LOG_WARN("no Secret Service on the session bus (%s): sessions stay in memory only",
                 (error != NULL && error->message != NULL) ? error->message : "unknown");
    }
    g_clear_error(&error);
    atomic_store(&g_available, is_up ? 1 : 2);
    return is_up;
}

ErrCode keychain_delete(const char *service, StrSlice account) {
    char name[KEYCHAIN_MAX_ACCOUNT_BYTES + 1u];
    if (service == NULL || !keychain_account_cstr(account, name)) {
        return ERR_INVALID_ARG;
    }
    if (!keychain_is_available()) {
        return ERR_UNAVAILABLE;
    }
    GError *error = NULL;
    // Returns FALSE both for "nothing matched" and for errors: only the
    // error tells them apart.
    (void)secret_password_clear_sync(&g_schema, NULL, &error, "service", service, "account", name, NULL);
    ErrCode err = (error == NULL) ? ERR_OK : ERR_IO;
    g_clear_error(&error);
    return err;
}

ErrCode keychain_save(const char *service, StrSlice account, ByteSlice secret) {
    char name[KEYCHAIN_MAX_ACCOUNT_BYTES + 1u];
    if (service == NULL || !keychain_account_cstr(account, name) || secret.ptr == NULL || secret.len == 0 ||
        secret.len > KEYCHAIN_MAX_SECRET_BYTES) {
        return ERR_INVALID_ARG;
    }
    if (!keychain_is_available()) {
        return ERR_UNAVAILABLE;
    }
    char label[KEYCHAIN_MAX_ACCOUNT_BYTES + 64u];
    snprintf(label, sizeof(label), "Clack (%s) %s", service, name);
    // SecretValue copies the bytes into libsecret's non-pageable memory.
    SecretValue *value = secret_value_new((const gchar *)secret.ptr, (gssize)secret.len, KEYCHAIN_MIME);
    if (value == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    GError *error = NULL;
    // Storing again with the same attributes replaces the item.
    gboolean ok = secret_password_store_binary_sync(&g_schema, SECRET_COLLECTION_DEFAULT, label, value, NULL,
                                                    &error, "service", service, "account", name, NULL);
    secret_value_unref(value);
    g_clear_error(&error);
    return ok ? ERR_OK : ERR_IO;
}

ErrCode keychain_load(const char *service, StrSlice account, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (out_len != NULL) {
        *out_len = 0;
    }
    char name[KEYCHAIN_MAX_ACCOUNT_BYTES + 1u];
    if (service == NULL || !keychain_account_cstr(account, name) || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    if (!keychain_is_available()) {
        return ERR_UNAVAILABLE;
    }
    GError *error = NULL;
    SecretValue *value =
        secret_password_lookup_binary_sync(&g_schema, NULL, &error, "service", service, "account", name, NULL);
    if (value == NULL) {
        ErrCode err = (error == NULL) ? ERR_NOT_FOUND : ERR_IO;
        g_clear_error(&error);
        return err;
    }
    gsize len = 0;
    const gchar *bytes = secret_value_get(value, &len);
    ErrCode err = ERR_OK;
    if (bytes == NULL || len == 0) {
        err = ERR_NOT_FOUND;
    } else if ((size_t)len > out_cap) {
        err = ERR_BUFFER_TOO_SMALL;  // Never truncated.
    } else {
        memcpy(out, bytes, (size_t)len);
        *out_len = (size_t)len;
    }
    secret_value_unref(value);  // Wipes its secure memory.
    return err;
}
