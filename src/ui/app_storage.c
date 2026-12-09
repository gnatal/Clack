// The local database's key (Part 10).
//
// Every page of the account's SQLite file is sealed with a key derived from
// a random 32-byte master secret held in the OS keychain ("app.clack.db",
// account "user@host:port"). Without a keychain (--no-keychain or an
// unsupported platform) the master is random per launch and lives only in
// memory, so the cache is rebuilt from the hub on every start, the same
// trade-off as session tokens there (Part 5).

#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/keychain.h"
#include "crypto/page_cipher.h"
#include "ui/app_internal.h"

static StrSlice app_storage_account(const AppState *state, char *buf, size_t cap) {
    int n = snprintf(buf, cap, "%s@%s:%u", state->config.user_name, state->config.server_host,
                     (unsigned)state->config.server_port);
    if (n <= 0 || (size_t)n >= cap) {
        return (StrSlice){0};
    }
    return str_make(buf, (size_t)n);
}

// Loads the master secret, creating it on first use. A keychain error other
// than "no such item" is returned as is: generating a new key then would
// make the existing history unreadable.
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
        return (err == ERR_OK) ? ERR_CRYPTO : err;  // A malformed item is not silently replaced.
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

ErrCode app_storage_open(AppState *state, DbContext **out_db) {
    bool is_ephemeral = false;
    ErrCode err = app_storage_derive_key(state, &is_ephemeral);
    if (err != ERR_OK) {
        LOG_ERROR("no key for the local database: %s", err_str(err));
        return err;
    }
    DbCipher cipher = {.seal = page_cipher_seal, .open = page_cipher_open, .ctx = &state->db_key};
    err = db_open_encrypted(state->config.db_path, &cipher, out_db);
    if (err == ERR_CRYPTO) {
        // The file was sealed with a key we no longer have (per-launch key,
        // or a keychain item that was deleted). It is only a cache of what
        // the hub holds: start a fresh one rather than lock the account out.
        LOG_WARN("the local history cannot be decrypted with this %s key; starting a new cache",
                 is_ephemeral ? "per-launch" : "keychain");
        db_delete_files(state->config.db_path);
        err = db_open_encrypted(state->config.db_path, &cipher, out_db);
    }
    return err;
}
