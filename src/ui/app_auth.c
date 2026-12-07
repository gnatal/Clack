// Accounts (Part 5), on the wiring layer: signing in, where the session
// token lives, and which hub we trust.
//
// Life of a session:
//   start: token in the keychain? -> connect with it (AUTH method TOKEN)
//          none                   -> sign-in dialog (no connection yet)
//   dialog: password -> connect with LOGIN or REGISTER -> WELCOME carries a
//          new signed token -> saved in the OS keychain (never in the
//          database or a config file) -> reconnects use the token.
//   refusal: AUTH_FAILED / SESSION_EXPIRED -> the token is deleted and the
//          dialog asks for the password again.
//   sign out: the hub revokes the session; the token is deleted locally.
//
// The hub's identity key is pinned the first time we see it (stored with
// the local database). A different key later stops the connection before
// any credential is sent: see transport.c and documentation/auth_and_profiles.md.

#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/keychain.h"
#include "ui/app_internal.h"

// ===========================================================================
// Token storage: the OS keychain, or memory only
// ===========================================================================

// One keychain item per account and server: "alice@chat.example:7200".
static StrSlice app_auth_account_key(const AppState *state, char *buf, size_t cap) {
    int n = snprintf(buf, cap, "%s@%s:%u", state->config.user_name, state->config.server_host,
                     (unsigned)state->config.server_port);
    if (n <= 0 || (size_t)n >= cap) {
        return (StrSlice){0};
    }
    return str_make(buf, (size_t)n);
}

static bool app_auth_uses_keychain(const AppState *state) {
    return state->config.use_keychain && keychain_is_available();
}

static bool app_auth_load_token(AppState *state, uint8_t out[PROTO_TOKEN_BYTES]) {
    if (state->account.has_memory_token) {
        memcpy(out, state->account.memory_token, PROTO_TOKEN_BYTES);
        return true;
    }
    if (!app_auth_uses_keychain(state)) {
        return false;
    }
    char key_buf[KEYCHAIN_MAX_ACCOUNT_BYTES];
    StrSlice key = app_auth_account_key(state, key_buf, sizeof(key_buf));
    uint8_t secret[KEYCHAIN_MAX_SECRET_BYTES];
    size_t len = 0;
    ErrCode err = (key.len > 0) ? keychain_load(KEYCHAIN_SERVICE, key, secret, sizeof(secret), &len) : ERR_INVALID_ARG;
    bool is_found = err == ERR_OK && len == PROTO_TOKEN_BYTES;
    if (is_found) {
        memcpy(out, secret, PROTO_TOKEN_BYTES);
    } else if (err != ERR_NOT_FOUND) {
        LOG_WARN("could not read the saved session from the keychain: %s", err_str(err));
    }
    crypto_wipe(secret, sizeof(secret));
    return is_found;
}

// Without a keychain the token is kept for this run only: writing it to a
// file would leave a credential in plaintext (CLAUDE.md §1).
static void app_auth_save_token(AppState *state, const uint8_t token[PROTO_TOKEN_BYTES]) {
    if (app_auth_uses_keychain(state)) {
        char key_buf[KEYCHAIN_MAX_ACCOUNT_BYTES];
        StrSlice key = app_auth_account_key(state, key_buf, sizeof(key_buf));
        ErrCode err = keychain_save(KEYCHAIN_SERVICE, key, (ByteSlice){token, PROTO_TOKEN_BYTES});
        if (err == ERR_OK) {
            return;
        }
        LOG_WARN("could not save the session in the keychain (%s); keeping it in memory", err_str(err));
    }
    memcpy(state->account.memory_token, token, PROTO_TOKEN_BYTES);
    state->account.has_memory_token = true;
}

static void app_auth_forget_token(AppState *state) {
    crypto_wipe(state->account.memory_token, sizeof(state->account.memory_token));
    state->account.has_memory_token = false;
    if (!app_auth_uses_keychain(state)) {
        return;
    }
    char key_buf[KEYCHAIN_MAX_ACCOUNT_BYTES];
    StrSlice key = app_auth_account_key(state, key_buf, sizeof(key_buf));
    ErrCode err = keychain_delete(KEYCHAIN_SERVICE, key);
    if (err != ERR_OK && err != ERR_NOT_FOUND) {
        LOG_WARN("could not delete the saved session: %s", err_str(err));
    }
}

// ===========================================================================
// Session record (database) and connecting
// ===========================================================================

static void app_auth_save_session(AppState *state) {
    DbSession session = {0};
    snprintf(session.server, sizeof(session.server), "%s:%u", state->config.server_host,
             (unsigned)state->config.server_port);
    snprintf(session.user_name, sizeof(session.user_name), "%s", state->config.user_name);
    session.user_id = state->self_user_id;
    session.has_legacy_token = state->account.has_legacy_token;
    memcpy(session.legacy_token, state->account.legacy_token, sizeof(session.legacy_token));
    session.has_hub_identity = state->account.has_hub_identity;
    memcpy(session.hub_identity, state->account.hub_identity, sizeof(session.hub_identity));
    ErrCode err = store_save_session(state->store, &session);
    if (err != ERR_OK) {
        LOG_ERROR("could not queue the session record: %s", err_str(err));
    }
    crypto_wipe(&session, sizeof(session));
}

// Starts a fresh transport with `creds` (wiped here) and dials the hub.
static ErrCode app_auth_connect(AppState *state, NetCredentials *creds) {
    transport_stop(&state->transport);  // A previous attempt, if any.
    snprintf(creds->user_name, sizeof(creds->user_name), "%s", state->config.user_name);
    creds->has_pinned_identity = state->account.has_hub_identity;
    memcpy(creds->pinned_identity, state->account.hub_identity, sizeof(creds->pinned_identity));
    state->account.last_method = creds->method;
    ErrCode err = transport_start(creds, state->wake_fn, state->wake_userdata, &state->transport);
    net_credentials_wipe(creds);
    if (err != ERR_OK) {
        return err;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CONNECT;
    memcpy(cmd.data.connect.host, state->config.server_host, sizeof(cmd.data.connect.host));
    cmd.data.connect.port = state->config.server_port;
    state->conn_status = CONN_STATUS_CONNECTING;
    return transport_send(state->transport, &cmd);
}

static void app_auth_open_dialog(AppState *state, const char *message) {
    if (state->modal == MODAL_PROFILE) {
        app_profile_discard_edit(state);
    }
    app_emoji_close_picker(state);
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        crypto_wipe(&state->modal_inputs[i], sizeof(state->modal_inputs[i]));
        input_edit_clear(&state->modal_inputs[i]);
    }
    state->modal = MODAL_SIGN_IN;
    state->modal_focus = 0;
    snprintf(state->modal_error, sizeof(state->modal_error), "%s", message);
    state->conn_status = CONN_STATUS_SIGNED_OUT;
    state->needs_redraw = true;
}

ErrCode app_auth_start(AppState *state, AppWakeFn wake_fn, void *wake_userdata) {
    state->wake_fn = wake_fn;
    state->wake_userdata = wake_userdata;
    NetCredentials creds = {0};
    if (!app_auth_load_token(state, creds.token)) {
        // A pre-v5 account (legacy token on file) sets its first password.
        state->is_registering = state->account.has_legacy_token;
        app_auth_open_dialog(state, "");
        return ERR_OK;
    }
    creds.method = NET_AUTH_TOKEN;
    return app_auth_connect(state, &creds);
}

void app_auth_shutdown(AppState *state) {
    crypto_wipe(&state->account, sizeof(state->account));
}

// ===========================================================================
// The sign-in dialog
// ===========================================================================

static bool app_auth_is_busy(const AppState *state) {
    return state->transport != NULL && (state->conn_status == CONN_STATUS_CONNECTING ||
                                         state->conn_status == CONN_STATUS_AUTHENTICATING);
}

// The typed password, checked; NULL with modal_error set when unusable.
static const InputEdit *app_auth_checked_password(AppState *state) {
    const InputEdit *password = &state->modal_inputs[0];
    if (!password_is_valid(input_edit_text(password))) {
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "Passwords are %u to %u bytes, without control characters.", PASSWORD_MIN_BYTES,
                 PASSWORD_MAX_BYTES);
        return NULL;
    }
    const InputEdit *confirm = &state->modal_inputs[1];
    if (state->is_registering && !str_equals(input_edit_text(password), input_edit_text(confirm))) {
        snprintf(state->modal_error, sizeof(state->modal_error), "The two passwords differ.");
        return NULL;
    }
    return password;
}

void app_auth_submit(AppState *state) {
    if (state->modal != MODAL_SIGN_IN || app_auth_is_busy(state)) {
        return;
    }
    const InputEdit *password = app_auth_checked_password(state);
    if (password == NULL) {
        return;
    }
    NetCredentials creds = {0};
    creds.method = state->is_registering ? NET_AUTH_REGISTER : NET_AUTH_LOGIN;
    StrSlice text = input_edit_text(password);
    memcpy(creds.password, text.ptr, text.len);  // password_is_valid bounds len.
    creds.password_len = text.len;
    if (state->is_registering && state->account.has_legacy_token) {
        creds.has_legacy_token = true;
        memcpy(creds.legacy_token, state->account.legacy_token, sizeof(creds.legacy_token));
    }
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        crypto_wipe(&state->modal_inputs[i], sizeof(state->modal_inputs[i]));
        input_edit_clear(&state->modal_inputs[i]);
    }
    state->modal_focus = 0;
    state->modal_error[0] = '\0';
    ErrCode err = app_auth_connect(state, &creds);
    if (err != ERR_OK) {
        state->conn_status = CONN_STATUS_SIGNED_OUT;
        snprintf(state->modal_error, sizeof(state->modal_error), "Could not start the network (%s).",
                 err_str(err));
    }
}

void app_auth_toggle_register(AppState *state) {
    if (app_auth_is_busy(state)) {
        return;
    }
    state->is_registering = !state->is_registering;
    state->modal_error[0] = '\0';
    crypto_wipe(&state->modal_inputs[1], sizeof(state->modal_inputs[1]));
    input_edit_clear(&state->modal_inputs[1]);
    state->modal_focus = 0;
    state->needs_redraw = true;
}

void app_auth_sign_out(AppState *state) {
    if (state->transport != NULL && state->conn_status == CONN_STATUS_ONLINE) {
        NetCommand cmd = {0};
        cmd.type = NET_CMD_SIGN_OUT;  // The hub revokes the session, then we disconnect.
        app_send_command(state, &cmd);
    } else {
        transport_stop(&state->transport);
    }
    app_auth_forget_token(state);
    state->is_registering = false;
    app_auth_open_dialog(state, "Signed out.");
}

// ===========================================================================
// Network events
// ===========================================================================

void app_auth_on_secured(AppState *state, const NetEvent *evt) {
    state->conn_status = CONN_STATUS_AUTHENTICATING;
    memcpy(state->safety_code, evt->data.secured.safety_code, sizeof(state->safety_code));
    memcpy(state->account.hub_fingerprint, evt->data.secured.fingerprint, sizeof(state->account.hub_fingerprint));
    if (evt->data.secured.is_new_identity) {
        // Trust on first use: every later connection must show this key.
        state->account.has_hub_identity = true;
        memcpy(state->account.hub_identity, evt->data.secured.identity, sizeof(state->account.hub_identity));
        app_auth_save_session(state);
        LOG_INFO("pinned the hub's identity key %.*s", (int)strnlen(evt->data.secured.fingerprint,
                                                                   AUTH_FINGERPRINT_CHARS),
                 evt->data.secured.fingerprint);
    }
}

void app_auth_on_welcome(AppState *state, const NetEvent *evt) {
    state->conn_status = CONN_STATUS_ONLINE;
    state->self_user_id = evt->data.welcome.user_id;
    if (evt->data.welcome.has_new_token) {
        app_auth_save_token(state, evt->data.welcome.token);
    }
    // Signed in with v5 credentials: a pre-v5 token has nothing left to do.
    crypto_wipe(state->account.legacy_token, sizeof(state->account.legacy_token));
    state->account.has_legacy_token = false;
    app_auth_save_session(state);
    if (state->modal == MODAL_SIGN_IN) {
        state->modal = MODAL_NONE;
        state->modal_error[0] = '\0';
    }
    state->is_registering = false;
    app_notice(state, "Signed in as %s.", state->config.user_name);
}

// Refusals of the sign-in itself (never of a later request, which only
// happen once ONLINE).
bool app_auth_on_server_error(AppState *state, ErrCode code) {
    if (state->conn_status == CONN_STATUS_ONLINE) {
        return false;
    }
    const char *message = NULL;
    switch (code) {
    case ERR_AUTH_FAILED:
        if (state->account.last_method == NET_AUTH_TOKEN) {
            message = "The server did not accept the saved session. Sign in again.";
        } else if (state->account.last_method == NET_AUTH_REGISTER) {
            message = "This account already has a password: sign in instead.";
        } else {
            message = "Wrong password, or no account with this name.";
        }
        break;
    case ERR_SESSION_EXPIRED: message = "Your session expired. Sign in again."; break;
    case ERR_NAME_TAKEN:      message = "This name is already registered. Sign in instead."; break;
    case ERR_RATE_LIMITED:    message = "Too many attempts. Wait a few minutes, then try again."; break;
    case ERR_LIMIT_REACHED:   message = "The server cannot take more accounts."; break;
    default:                  return false;
    }
    // A refused token is useless now: forget it so the next start asks.
    app_auth_forget_token(state);
    transport_stop(&state->transport);
    app_auth_open_dialog(state, message);
    return true;
}

void app_auth_on_disconnected(AppState *state, const NetEvent *evt) {
    if (evt->data.disconnected.reason != ERR_IDENTITY_CHANGED) {
        return;
    }
    state->conn_status = CONN_STATUS_REFUSED;
    app_notice(state, "This server's identity key changed: it may not be the server you used before. Nothing "
                      "was sent. If its operator confirms a reinstall, restart Clack with --forget-hub-key.");
}
