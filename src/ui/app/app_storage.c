#include <stdio.h>
#include <string.h>

#include "core/endian.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/keychain.h"
#include "crypto/page_cipher.h"
#include "ui/app/app_internal.h"

static StrSlice app_storage_account(const AppState *state, char *buf, size_t cap) {
    return app_account_namespace(&state->config, buf, cap);
}

static ErrCode app_storage_keychain_master(const AppState *state, uint8_t master[PAGE_CIPHER_KEY_BYTES]) {
    char account_buf[KEYCHAIN_MAX_ACCOUNT_BYTES];
    StrSlice account = app_storage_account(state, account_buf, sizeof(account_buf));
    if (account.len == 0) {
        return ERR_INVALID_ARG;
    }
    size_t len = 0;
    ErrCode err = keychain_load(KEYCHAIN_DB_SERVICE, account, master, PAGE_CIPHER_KEY_BYTES, &len);
    if (err == ERR_OK && len == PAGE_CIPHER_KEY_BYTES) {
        return ERR_OK;
    }
    if (err != ERR_NOT_FOUND) {
        return (err == ERR_OK) ? ERR_CRYPTO : err;
    }
    crypto_random_bytes(master, PAGE_CIPHER_KEY_BYTES);
    err = keychain_save(KEYCHAIN_DB_SERVICE, account, bytes_make(master, PAGE_CIPHER_KEY_BYTES));
    if (err == ERR_OK) {
        LOG_INFO("created the local database key in the keychain");
    }
    return err;
}

static ErrCode app_storage_derive_key(AppState *state, bool *out_is_ephemeral) {
    uint8_t master[PAGE_CIPHER_KEY_BYTES];
    bool uses_keychain = state->config.use_keychain && keychain_is_available();
    ErrCode err = ERR_OK;
    if (uses_keychain) {
        err = app_storage_keychain_master(state, master);
    } else {
        crypto_random_bytes(master, sizeof(master));
    }
    if (err == ERR_OK) {
        err = page_cipher_derive(master, &state->db_key);
    }
    crypto_wipe(master, sizeof(master));
    *out_is_ephemeral = !uses_keychain;
    return err;
}

static StrSlice app_storage_guard_account(const AppState *state, const DbContext *db, char *buf, size_t cap) {
    char owner_buf[KEYCHAIN_MAX_ACCOUNT_BYTES];
    StrSlice owner = app_storage_account(state, owner_buf, sizeof(owner_buf));
    StrSlice path = db_file_path(db);
    if (owner.len == 0 || path.len == 0) {
        return str_make("", 0);
    }
    uint8_t digest[CRYPTO_SHA256_BYTES];
    crypto_sha256(bytes_make((const uint8_t *)path.ptr, path.len), digest);
    int n = snprintf(buf, cap, "%.*s#%016llx", (int)owner.len, owner.ptr,
                     (unsigned long long)clack_read_u64_le(digest));
    return (n > 0 && (size_t)n < cap) ? str_make(buf, (size_t)n) : str_make("", 0);
}

static ErrCode app_storage_load_guard(const AppState *state, const DbContext *db, bool *out_has_guard,
                                      uint64_t *out_generation) {
    char account_buf[KEYCHAIN_MAX_ACCOUNT_BYTES];
    StrSlice account = app_storage_guard_account(state, db, account_buf, sizeof(account_buf));
    uint8_t stored[8] = {0};
    size_t len = 0;
    *out_has_guard = false;
    *out_generation = 0;
    ErrCode err = keychain_load(KEYCHAIN_DB_GUARD_SERVICE, account, stored, sizeof(stored), &len);
    if (err == ERR_NOT_FOUND) {
        return ERR_OK;
    }
    if (err != ERR_OK) {
        return err;
    }
    if (len != sizeof(stored)) {
        return ERR_IO;
    }
    *out_has_guard = true;
    *out_generation = clack_read_u64_le(stored);
    return ERR_OK;
}

static void app_storage_advance_guard(const AppState *state, DbContext *db, uint64_t min_generation) {
    uint64_t generation = 0;
    ErrCode err = db_advance_generation(db, min_generation, &generation);
    if (err == ERR_OK) {
        char account_buf[KEYCHAIN_MAX_ACCOUNT_BYTES];
        StrSlice account = app_storage_guard_account(state, db, account_buf, sizeof(account_buf));
        uint8_t stored[8];
        clack_write_u64_le(stored, generation);
        err = keychain_save(KEYCHAIN_DB_GUARD_SERVICE, account, bytes_make(stored, sizeof(stored)));
    }
    if (err != ERR_OK) {
        LOG_WARN("could not record the local database generation: %s", err_str(err));
    }
}

static ErrCode app_storage_replace_older_copy(AppState *state, const DbCipher *cipher, DbContext **db) {
    LOG_WARN("the local database was replaced by an older copy; setting it aside and starting a new cache");
    db_close(db);
    ErrCode err = db_set_aside_files(state->config.db_path);
    if (err == ERR_OK) {
        err = db_open_encrypted(state->config.db_path, cipher, db);
    }
    state->is_cache_replaced_notice_shown = err == ERR_OK;
    return err;
}

static ErrCode app_storage_check_guard(AppState *state, const DbCipher *cipher, DbContext **db) {
    bool has_guard = false;
    bool is_older = false;
    uint64_t expected = 0;
    ErrCode err = app_storage_load_guard(state, *db, &has_guard, &expected);
    if (err == ERR_OK && has_guard) {
        err = db_is_older_copy(*db, expected, &is_older);
    }
    if (err == ERR_OK && is_older) {
        err = app_storage_replace_older_copy(state, cipher, db);
    }
    if (err != ERR_OK) {
        LOG_ERROR("could not check the local database for a rollback: %s", err_str(err));
        db_close(db);
        return err;
    }
    app_storage_advance_guard(state, *db, expected);
    state->has_db_guard = true;
    return ERR_OK;
}

void app_storage_close(AppState *state) {
    DbContext *db = NULL;
    store_stop_and_take_db(&state->store, &db);
    if (db != NULL && state->has_db_guard) {
        app_storage_advance_guard(state, db, 0);
    }
    db_close(&db);
    crypto_wipe(&state->db_key, sizeof(state->db_key));
    state->has_db_guard = false;
    state->is_cache_replaced_notice_shown = false;
}

ErrCode app_storage_open(AppState *state, DbContext **out_db) {
    bool is_ephemeral = false;
    state->has_db_guard = false;
    state->is_cache_replaced_notice_shown = false;
    ErrCode err = app_storage_derive_key(state, &is_ephemeral);
    if (err != ERR_OK) {
        LOG_ERROR("no key for the local database: %s", err_str(err));
        return err;
    }
    if (is_ephemeral) {
        LOG_INFO("no keychain (%s): using a per-launch database key; local cache starts empty on every launch",
                 state->config.use_keychain ? "unavailable" : "--no-keychain");
    }
    DbCipher cipher = {.seal = page_cipher_seal, .open = page_cipher_open, .ctx = &state->db_key};
    err = db_open_encrypted(state->config.db_path, &cipher, out_db);
    if (err == ERR_CRYPTO) {
        LOG_WARN("the local history cannot be decrypted with this %s key; starting a new cache",
                 is_ephemeral ? "per-launch" : "keychain");
        db_delete_files(state->config.db_path);
        err = db_open_encrypted(state->config.db_path, &cipher, out_db);
    }
    if (err == ERR_OK && !is_ephemeral) {
        err = app_storage_check_guard(state, &cipher, out_db);
    }
    return err;
}
