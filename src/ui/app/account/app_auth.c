#include <stdio.h>
#include <string.h>

#include "core/i18n.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/keychain.h"
#include "ui/model/settings/account_file.h"
#include "ui/model/settings/workspace.h"
#include "ui/app/app_internal.h"

static StrSlice app_auth_account_key(const AppState *state, char *buf, size_t cap) {
    return app_account_namespace(&state->config, buf, cap);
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

static void app_auth_save_session(AppState *state) {
    DbSession session = {0};
    app_server_label(&state->config, session.server, sizeof(session.server));
    snprintf(session.user_name, sizeof(session.user_name), "%s", state->config.user_name);
    session.user_id = state->self_user_id;
    session.has_legacy_token = state->account.has_legacy_token;
    memcpy(session.legacy_token, state->account.legacy_token, sizeof(session.legacy_token));
    session.has_hub_identity = state->account.has_hub_identity;
    memcpy(session.hub_identity, state->account.hub_identity, sizeof(session.hub_identity));
    session.has_e2ee_sealed_identity = state->e2ee.has_sealed_backup;
    if (state->e2ee.has_sealed_backup) {
        memcpy(session.e2ee_sealed_identity, state->e2ee.sealed_identity,
               sizeof(session.e2ee_sealed_identity));
    }
    ErrCode err = store_save_session(state->store, &session);
    if (err != ERR_OK) {
        LOG_ERROR("could not queue the session record: %s", err_str(err));
    }
    crypto_wipe(&session, sizeof(session));
}

static void app_auth_remember_account(const AppState *state) {
    if (state->config.account_file_path[0] == '\0') {
        return;
    }
    AccountRef ref = {0};
    memcpy(ref.user_name, state->config.user_name, sizeof(ref.user_name));
    memcpy(ref.host, state->config.server_host, sizeof(ref.host));
    ref.port = state->config.server_port;
    ErrCode err = account_file_save(state->config.account_file_path, &ref);
    if (err != ERR_OK) {
        LOG_WARN("could not remember the account for the next start: %s", err_str(err));
    }
}

ErrCode app_auth_connect(AppState *state, NetCredentials *creds) {
    transport_stop(&state->transport);
    state->account.is_hub_key_changed = false;
    snprintf(creds->user_name, sizeof(creds->user_name), "%s", state->config.user_name);
    creds->has_pinned_identity = state->account.has_hub_identity;
    memcpy(creds->pinned_identity, state->account.hub_identity, sizeof(creds->pinned_identity));
    state->account.last_method = creds->method;
    state->account.is_sso_probe = net_credentials_are_sso_probe(creds);
    if (state->account.is_sso_probe) {
        state->workspace = (AppWorkspaceInfo){0};
    }
    ErrCode err = transport_start(creds, state->wake_fn, state->wake_userdata, &state->transport);
    net_credentials_wipe(creds);
    if (err != ERR_OK) {
        return err;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CONNECT;
    memcpy(cmd.data.connect.host, state->config.server_host, sizeof(cmd.data.connect.host));
    cmd.data.connect.port = state->config.server_port;
    cmd.data.connect.use_tls = state->config.use_tls;
    memcpy(cmd.data.connect.tls_ca_file, state->config.tls_ca_file, sizeof(cmd.data.connect.tls_ca_file));
    state->conn_status = CONN_STATUS_CONNECTING;
    return transport_send(state->transport, &cmd);
}

static const AuthField AUTH_FIELDS_SIGN_IN[] = {AUTH_FIELD_SERVER, AUTH_FIELD_NAME, AUTH_FIELD_PASSWORD};
static const AuthField AUTH_FIELDS_REGISTER[] = {AUTH_FIELD_SERVER, AUTH_FIELD_NAME, AUTH_FIELD_PASSWORD,
                                                 AUTH_FIELD_CONFIRM, AUTH_FIELD_INVITE};
static const AuthField AUTH_FIELDS_RESET[] = {AUTH_FIELD_SERVER, AUTH_FIELD_NAME, AUTH_FIELD_RESET_CODE,
                                              AUTH_FIELD_NEW_PASSWORD, AUTH_FIELD_CONFIRM};
static const AuthField AUTH_FIELDS_SSO[] = {AUTH_FIELD_SERVER, AUTH_FIELD_NAME};
static const AuthField AUTH_FIELDS_TOTP[] = {AUTH_FIELD_SERVER, AUTH_FIELD_NAME, AUTH_FIELD_TOTP_CODE};

uint32_t app_auth_field_count(const AppState *state) {
    switch (state->auth_mode) {
    case AUTH_MODE_SIGN_IN:  return (uint32_t)(sizeof(AUTH_FIELDS_SIGN_IN) / sizeof(AUTH_FIELDS_SIGN_IN[0]));
    case AUTH_MODE_REGISTER: return (uint32_t)(sizeof(AUTH_FIELDS_REGISTER) / sizeof(AUTH_FIELDS_REGISTER[0]));
    case AUTH_MODE_RESET:    return (uint32_t)(sizeof(AUTH_FIELDS_RESET) / sizeof(AUTH_FIELDS_RESET[0]));
    case AUTH_MODE_SSO:      return (uint32_t)(sizeof(AUTH_FIELDS_SSO) / sizeof(AUTH_FIELDS_SSO[0]));
    case AUTH_MODE_TOTP:     return (uint32_t)(sizeof(AUTH_FIELDS_TOTP) / sizeof(AUTH_FIELDS_TOTP[0]));
    }
    return 0;
}

AuthField app_auth_field_kind(const AppState *state, uint32_t index) {
    if (index >= app_auth_field_count(state)) {
        return AUTH_FIELD_SERVER;
    }
    switch (state->auth_mode) {
    case AUTH_MODE_SIGN_IN:  return AUTH_FIELDS_SIGN_IN[index];
    case AUTH_MODE_REGISTER: return AUTH_FIELDS_REGISTER[index];
    case AUTH_MODE_RESET:    return AUTH_FIELDS_RESET[index];
    case AUTH_MODE_SSO:      return AUTH_FIELDS_SSO[index];
    case AUTH_MODE_TOTP:     return AUTH_FIELDS_TOTP[index];
    }
    return AUTH_FIELD_SERVER;
}

static uint32_t app_auth_first_focus(const AppState *state) {
    return (app_auth_field_count(state) > 2u) ? 2u : 1u;
}

static InputEdit *app_auth_field(AppState *state, AuthField kind) {
    uint32_t count = app_auth_field_count(state);
    for (uint32_t i = 0; i < count && i < APP_MODAL_MAX_FIELDS; i++) {
        if (app_auth_field_kind(state, i) == kind) {
            return &state->modal_inputs[i];
        }
    }
    return NULL;
}

static void app_auth_wipe_fields(AppState *state, bool should_keep_invite) {
    for (uint32_t i = 2; i < APP_MODAL_MAX_FIELDS; i++) {
        bool is_invite = i < app_auth_field_count(state) && app_auth_field_kind(state, i) == AUTH_FIELD_INVITE;
        if (should_keep_invite && is_invite) {
            continue;
        }
        crypto_wipe(&state->modal_inputs[i], sizeof(state->modal_inputs[i]));
        input_edit_clear(&state->modal_inputs[i]);
    }
}

static void app_auth_wipe_secrets(AppState *state) {
    app_auth_wipe_fields(state, false);
}

static void app_auth_prefill(AppState *state) {
    char endpoint[ACCOUNT_ENDPOINT_MAX_BYTES];
    char server[ACCOUNT_ENDPOINT_MAX_BYTES + 8];
    app_server_label(&state->config, endpoint, sizeof(endpoint));
    snprintf(server, sizeof(server), "%s%s", state->config.use_tls ? "tls://" : "", endpoint);
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        crypto_wipe(&state->modal_inputs[i], sizeof(state->modal_inputs[i]));
        input_edit_clear(&state->modal_inputs[i]);
    }
    input_edit_insert(&state->modal_inputs[0], str_from_cstr(server));
    input_edit_insert(&state->modal_inputs[1], str_from_cstr(state->config.user_name));
    state->modal_focus = (state->config.user_name[0] == '\0') ? 1u : app_auth_first_focus(state);
}

void app_auth_open_welcome(AppState *state, const char *message) {
    if (state->modal == MODAL_PROFILE) {
        app_profile_discard_edit(state);
    }
    app_emoji_close_picker(state);
    if (state->viewer.is_open) {
        app_media_close_viewer(state);
    }
    state->modal = MODAL_SIGN_IN;
    state->auth_mode = state->account.has_legacy_token ? AUTH_MODE_REGISTER : AUTH_MODE_SIGN_IN;
    app_auth_prefill(state);
    snprintf(state->modal_error, sizeof(state->modal_error), "%s", message);
    state->conn_status = CONN_STATUS_SIGNED_OUT;
    state->needs_redraw = true;
}

ErrCode app_auth_start(AppState *state, NetCredentials *creds);

static ErrCode app_auth_start_stdin(AppState *state) {
    NetCredentials creds = {0};
    creds.method = NET_AUTH_LOGIN;
    size_t name_len = strlen(state->config.user_name);
    memcpy(creds.user_name, state->config.user_name, name_len + 1u);
    memcpy(creds.password, state->config.stdin_password, state->config.stdin_password_len);
    creds.password_len = state->config.stdin_password_len;
    crypto_wipe(state->config.stdin_password, sizeof(state->config.stdin_password));
    state->config.stdin_password_len = 0;
    ErrCode err = app_auth_start(state, &creds);
    net_credentials_wipe(&creds);
    return err;
}

static AuthMode app_auth_mode_for(NetAuthMethod method) {
    switch (method) {
    case NET_AUTH_REGISTER: return AUTH_MODE_REGISTER;
    case NET_AUTH_RESET:    return AUTH_MODE_RESET;
    case NET_AUTH_SSO:      return AUTH_MODE_SSO;
    case NET_AUTH_TOKEN:
    case NET_AUTH_LOGIN:    return AUTH_MODE_SIGN_IN;
    }
    return AUTH_MODE_SIGN_IN;
}

ErrCode app_auth_start(AppState *state, NetCredentials *creds) {
    if (creds != NULL) {
        state->modal = MODAL_SIGN_IN;
        state->auth_mode = app_auth_mode_for(creds->method);
        app_auth_prefill(state);
        InputEdit *invite = app_auth_field(state, AUTH_FIELD_INVITE);
        if (invite != NULL && creds->has_invite) {
            input_edit_insert(invite, str_make(creds->invite_code, RESET_CODE_CHARS));
        }
        return app_auth_connect(state, creds);
    }
    NetCredentials saved = {0};
    if (!app_auth_load_token(state, saved.token)) {
        if (state->config.stdin_password_len > 0) {
            return app_auth_start_stdin(state);
        }
        app_auth_open_welcome(state, "");
        return ERR_OK;
    }
    saved.method = NET_AUTH_TOKEN;
    return app_auth_connect(state, &saved);
}

void app_auth_shutdown(AppState *state) {
    sso_flow_stop(&state->account.sso_flow);
    crypto_wipe(&state->account, sizeof(state->account));
}

bool app_auth_is_busy(const AppState *state) {
    if (state->account.sso_flow != NULL) {
        return true;
    }
    return state->transport != NULL && (state->conn_status == CONN_STATUS_CONNECTING ||
                                         state->conn_status == CONN_STATUS_AUTHENTICATING);
}

void app_auth_set_mode(AppState *state, AuthMode mode) {
    if (state->auth_mode == AUTH_MODE_TOTP && mode != AUTH_MODE_TOTP) {
        state->auth_mode = AUTH_MODE_SIGN_IN;
        app_auth_back_to_form(state, "");
        return;
    }
    if (app_auth_is_busy(state) || mode == state->auth_mode) {
        return;
    }
    state->auth_mode = mode;
    app_auth_wipe_secrets(state);
    state->modal_error[0] = '\0';
    state->modal_focus = (input_edit_trimmed(&state->modal_inputs[1]).len == 0) ? 1u : app_auth_first_focus(state);
    state->needs_redraw = true;
}

static bool app_auth_fail(AppState *state, const char *message) {
    snprintf(state->modal_error, sizeof(state->modal_error), "%s", message);
    return false;
}

static bool app_auth_read_server(StrSlice server, AppConfig *next, WorkspaceInvite *out_invite, bool *out_has_invite) {
    *out_has_invite = false;
    if (workspace_invite_link_parse(server, out_invite)) {
        memcpy(next->server_host, out_invite->host, sizeof(next->server_host));
        next->server_port = out_invite->port;
        next->use_tls = out_invite->use_tls;
        *out_has_invite = true;
        return true;
    }
    StrSlice tls_prefix = str_from_cstr("tls://");
    bool has_tls = server.len > tls_prefix.len && memcmp(server.ptr, tls_prefix.ptr, tls_prefix.len) == 0;
    if (has_tls) {
        server = str_make(server.ptr + tls_prefix.len, server.len - tls_prefix.len);
    }
    if (!account_endpoint_parse(server, next->server_host, &next->server_port)) {
        return false;
    }
    next->use_tls = has_tls;
    return true;
}

static bool app_auth_read_invite(AppState *state, const WorkspaceInvite *link, bool has_link,
                                 NetCredentials *creds) {
    const InputEdit *field = app_auth_field(state, AUTH_FIELD_INVITE);
    StrSlice typed = (field != NULL) ? input_edit_trimmed(field) : (StrSlice){0};
    char code[RESET_CODE_CHARS + 1] = {0};
    bool is_ok = true;
    if (typed.len > 0) {
        is_ok = reset_code_normalize(typed, code);
    } else if (has_link) {
        memcpy(code, link->code, sizeof(code));
    }
    if (is_ok && code[0] != '\0') {
        creds->has_invite = true;
        memcpy(creds->invite_code, code, RESET_CODE_CHARS);
    }
    crypto_wipe(code, sizeof(code));
    return is_ok ? true : app_auth_fail(state, TR("An invite code has 20 letters and digits, like ABCDE-FGHJK-MNPQR-STVWX."));
}

static bool app_auth_read_account(AppState *state, AppConfig *next, NetCredentials *creds) {
    *next = state->config;
    StrSlice server = input_edit_trimmed(&state->modal_inputs[0]);
    WorkspaceInvite link = {0};
    bool has_link = false;
    bool is_server_ok = app_auth_read_server(server, next, &link, &has_link);
    bool is_invite_ok = !is_server_ok || state->auth_mode != AUTH_MODE_REGISTER ||
                        app_auth_read_invite(state, &link, has_link, creds);
    crypto_wipe(&link, sizeof(link));
    if (!is_server_ok) {
        return app_auth_fail(state, TR("Enter the server as host:port (or [v6]:port), for example 127.0.0.1:7200."));
    }
    if (!is_invite_ok) {
        return false;
    }
    StrSlice name = input_edit_trimmed(&state->modal_inputs[1]);
    if (!proto_user_name_is_valid(name)) {
        return app_auth_fail(state, TR("User names are 1 to 32 letters, digits, '.', '_' or '-'."));
    }
    memcpy(next->user_name, name.ptr, name.len);
    next->user_name[name.len] = '\0';
    return true;
}

static bool app_auth_read_password(AppState *state, NetCredentials *creds) {
    AuthField kind = (state->auth_mode == AUTH_MODE_RESET) ? AUTH_FIELD_NEW_PASSWORD : AUTH_FIELD_PASSWORD;
    const InputEdit *password = app_auth_field(state, kind);
    StrSlice text = (password != NULL) ? input_edit_text(password) : (StrSlice){0};
    if (!password_is_valid(text)) {
        char message[APP_MAX_NOTICE_BYTES];
        snprintf(message, sizeof(message), TR("Passwords are %u to %u characters, without control characters."),
                 PASSWORD_MIN_BYTES, PASSWORD_MAX_BYTES);
        return app_auth_fail(state, message);
    }
    const InputEdit *confirm = app_auth_field(state, AUTH_FIELD_CONFIRM);
    if (confirm != NULL && !str_equals(text, input_edit_text(confirm))) {
        return app_auth_fail(state, TR("The two passwords differ."));
    }
    memcpy(creds->password, text.ptr, text.len);
    creds->password_len = text.len;
    return true;
}

static bool app_auth_read_reset_code(AppState *state, NetCredentials *creds) {
    const InputEdit *field = app_auth_field(state, AUTH_FIELD_RESET_CODE);
    char code[RESET_CODE_CHARS + 1];
    bool is_valid = field != NULL && reset_code_normalize(input_edit_trimmed(field), code);
    if (is_valid) {
        memcpy(creds->reset_code, code, RESET_CODE_CHARS);
    }
    crypto_wipe(code, sizeof(code));
    return is_valid ? true
                    : app_auth_fail(state, TR("A reset code has 20 letters and digits, like ABCDE-FGHJK-MNPQR-STVWX."));
}

static bool app_auth_is_same_account(const AppState *state, const AppConfig *next) {
    return state->has_account && strcmp(next->user_name, state->config.user_name) == 0 &&
           strcmp(next->server_host, state->config.server_host) == 0 &&
           next->server_port == state->config.server_port && next->use_tls == state->config.use_tls;
}

static bool app_auth_read_form(AppState *state, AppConfig *next, NetCredentials *creds) {
    if (!app_auth_read_account(state, next, creds)) {
        return false;
    }
    if (state->auth_mode != AUTH_MODE_SSO && !app_auth_read_password(state, creds)) {
        return false;
    }
    switch (state->auth_mode) {
    case AUTH_MODE_SIGN_IN:  creds->method = NET_AUTH_LOGIN; break;
    case AUTH_MODE_REGISTER: creds->method = NET_AUTH_REGISTER; break;
    case AUTH_MODE_SSO:      net_credentials_set_sso_probe(creds); break;
    case AUTH_MODE_RESET:
        creds->method = NET_AUTH_RESET;
        if (!app_auth_read_reset_code(state, creds)) {
            return false;
        }
        break;
    case AUTH_MODE_TOTP:
        return false;
    }
    bool is_same = app_auth_is_same_account(state, next);
    if (!is_same && state->config.has_explicit_db && state->has_account) {
        return app_auth_fail(state, TR("This window was started with --db for one account. Restart Clack "
                                    "without --db to use another."));
    }
    if (is_same && creds->method == NET_AUTH_REGISTER && state->account.has_legacy_token) {
        creds->has_legacy_token = true;
        memcpy(creds->legacy_token, state->account.legacy_token, sizeof(creds->legacy_token));
    }
    return true;
}

static void app_auth_open_other(AppState *state, AppConfig *next, NetCredentials *creds) {
    if (!next->has_explicit_db) {
        AccountRef ref = {0};
        memcpy(ref.user_name, next->user_name, sizeof(ref.user_name));
        memcpy(ref.host, next->server_host, sizeof(ref.host));
        ref.port = next->server_port;
        ErrCode err = account_db_path(next->data_dir, &ref, next->db_path, sizeof(next->db_path));
        if (err != ERR_OK) {
            net_credentials_wipe(creds);
            app_auth_fail(state, TR("This account cannot be stored on this computer (path too long)."));
            return;
        }
    }
    next->initial_channel[0] = '\0';
    app_switch_account(state, next, creds);
}

void app_auth_back_to_form(AppState *state, const char *message) {
    char message_copy[sizeof(state->modal_error)];
    snprintf(message_copy, sizeof(message_copy), "%s", message);
    transport_stop(&state->transport);
    sso_flow_stop(&state->account.sso_flow);
    AuthMode mode = state->auth_mode;
    InputEdit server = state->modal_inputs[0];
    InputEdit name = state->modal_inputs[1];
    InputEdit *invite_field = app_auth_field(state, AUTH_FIELD_INVITE);
    InputEdit invite = {0};
    if (invite_field != NULL) {
        invite = *invite_field;
    }
    if (app_discard_unused_account(state)) {
        state->modal = MODAL_SIGN_IN;
        state->modal_inputs[0] = server;
        state->modal_inputs[1] = name;
        state->auth_mode = mode;
        invite_field = app_auth_field(state, AUTH_FIELD_INVITE);
        if (invite_field != NULL) {
            *invite_field = invite;
        }
    }
    crypto_wipe(&invite, sizeof(invite));
    state->auth_mode = mode;
    state->conn_status = CONN_STATUS_SIGNED_OUT;
    snprintf(state->modal_error, sizeof(state->modal_error), "%s", message_copy);
    state->modal_focus = app_auth_first_focus(state);
    state->needs_redraw = true;
}

void app_auth_submit(AppState *state) {
    if (state->modal != MODAL_SIGN_IN) {
        return;
    }
    if (state->auth_mode == AUTH_MODE_TOTP) {
        InputEdit *code = app_auth_field(state, AUTH_FIELD_TOTP_CODE);
        if (code != NULL) {
            app_sec_totp_submit_challenge(state, input_edit_trimmed(code));
            crypto_wipe(code, sizeof(*code));
            input_edit_clear(code);
        }
        return;
    }
    if (app_auth_is_busy(state)) {
        app_auth_back_to_form(state, "");
        return;
    }
    AppConfig next = {0};
    NetCredentials creds = {0};
    state->modal_error[0] = '\0';
    bool is_ok = app_auth_read_form(state, &next, &creds);
    app_auth_wipe_fields(state, true);
    if (!is_ok) {
        net_credentials_wipe(&creds);
        state->modal_focus = app_auth_first_focus(state);
        return;
    }
    if (!app_auth_is_same_account(state, &next)) {
        bool is_elsewhere = state->is_account_open_elsewhere != NULL &&
                            state->is_account_open_elsewhere(state, &next, state->workspace_ctx);
        if (is_elsewhere) {
            net_credentials_wipe(&creds);
            app_auth_fail(state, TR("This account is already open in another workspace of this window."));
            return;
        }
        app_auth_open_other(state, &next, &creds);
        return;
    }
    state->modal_focus = app_auth_first_focus(state);
    ErrCode err = app_auth_connect(state, &creds);
    if (err != ERR_OK) {
        state->conn_status = CONN_STATUS_SIGNED_OUT;
        snprintf(state->modal_error, sizeof(state->modal_error), TR("Could not start the network (%s)."),
                 err_str(err));
    }
}

void app_auth_sign_out(AppState *state) {
    if (state->transport != NULL && state->conn_status == CONN_STATUS_ONLINE) {
        NetCommand cmd = {0};
        cmd.type = NET_CMD_SIGN_OUT;
        app_send_command(state, &cmd);
    } else {
        transport_stop(&state->transport);
    }
    app_auth_forget_token(state);
    app_auth_open_welcome(state, TR("You signed out."));
}

void app_auth_on_secured(AppState *state, const NetEvent *evt) {
    state->conn_status = CONN_STATUS_AUTHENTICATING;
    memcpy(state->safety_code, evt->data.secured.safety_code, sizeof(state->safety_code));
    memcpy(state->account.hub_fingerprint, evt->data.secured.fingerprint, sizeof(state->account.hub_fingerprint));
    if (evt->data.secured.is_new_identity) {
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
    crypto_wipe(state->account.legacy_token, sizeof(state->account.legacy_token));
    state->account.has_legacy_token = false;
    state->account.last_method = NET_AUTH_TOKEN;
    app_auth_save_session(state);
    app_auth_remember_account(state);
    if (state->modal == MODAL_SIGN_IN) {
        state->modal = MODAL_NONE;
        state->modal_error[0] = '\0';
        app_auth_wipe_secrets(state);
    }
    state->auth_mode = AUTH_MODE_SIGN_IN;
}

static bool app_auth_is_password_method(NetAuthMethod method) {
    return method == NET_AUTH_LOGIN || method == NET_AUTH_REGISTER || method == NET_AUTH_RESET;
}

static const char *app_auth_refusal_text(const AppState *state, ErrCode code) {
    switch (code) {
    case ERR_AUTH_FAILED:
        switch (state->account.last_method) {
        case NET_AUTH_TOKEN:    return TR("Your saved session is no longer valid. Sign in again.");
        case NET_AUTH_REGISTER: return TR("This account already has a password: sign in instead.");
        case NET_AUTH_RESET:    return TR("That reset code is wrong, used or expired. Ask for a new one.");
        case NET_AUTH_LOGIN:    return TR("Wrong user name or password.");
        case NET_AUTH_SSO:      return TR("Single sign-on was refused: ask your workspace admin.");
        }
        return TR("Sign-in refused.");
    case ERR_SESSION_EXPIRED: return TR("Your session expired. Sign in again.");
    case ERR_FORBIDDEN:
        if (state->account.last_method == NET_AUTH_SSO) {
            return TR("Your organization's account may not sign in to this server: ask your workspace admin.");
        }
        return app_auth_is_password_method(state->account.last_method)
                   ? TR("This server only accepts single sign-on.")
                   : NULL;
    case ERR_NOT_FOUND:
        return (state->account.last_method == NET_AUTH_SSO)
                   ? TR("Your organization's account has another user name on this server. Enter that one.")
                   : NULL;
    case ERR_ACCOUNT_DISABLED: return TR("A workspace admin deactivated this account.");
    case ERR_NAME_TAKEN:      return TR("This name is already taken. Pick another, or sign in.");
    case ERR_RATE_LIMITED:    return TR("Too many attempts. Wait a few minutes, then try again.");
    case ERR_LIMIT_REACHED:   return TR("The server cannot take more accounts.");
    case ERR_INVALID_INVITE:
        return (state->workspace.registration == PROTO_REGISTRATION_INVITE_ONLY)
                   ? TR("This server is invite-only. The invite code is missing, wrong, used up, expired or revoked.")
                   : TR("That invite code is wrong, used up, expired or revoked.");
    case ERR_REGISTRATION_CLOSED:
        return TR("This server is not accepting new accounts (or not with that name).");
    default:                  return NULL;
    }
}

bool app_auth_on_server_error(AppState *state, ErrCode code) {
    if (state->conn_status == CONN_STATUS_ONLINE) {
        return false;
    }
    if (app_sso_on_probe_refused(state, code)) {
        return true;
    }
    const char *message = app_auth_refusal_text(state, code);
    if (message == NULL) {
        return false;
    }
    if (code == ERR_FORBIDDEN && state->workspace.has_sso && state->modal == MODAL_SIGN_IN) {
        app_auth_wipe_secrets(state);
        state->auth_mode = AUTH_MODE_SSO;
    }
    bool was_token = state->account.last_method == NET_AUTH_TOKEN;
    if (was_token || state->modal != MODAL_SIGN_IN) {
        app_auth_forget_token(state);
        transport_stop(&state->transport);
        app_auth_open_welcome(state, message);
        return true;
    }
    app_auth_back_to_form(state, message);
    return true;
}

const char *app_auth_hub_key_warning(void) {
    return TR("This server's identity key changed: it may not be the server you used before. "
              "Nothing was sent. If its operator confirms a reinstall, restart Clack with "
              "--forget-hub-key.");
}

const char *app_auth_ephemeral_cache_notice(const AppState *state) {
    if (state == NULL) {
        return NULL;
    }
    if (!state->config.use_keychain) {
        return TR("Started with --no-keychain: your session is not saved, and every launch starts with an empty local cache.");
    }
    if (!keychain_is_available()) {
        return TR("No OS keychain is available: your session is not saved, and every launch starts with an empty local cache.");
    }
    return NULL;
}

void app_auth_on_disconnected(AppState *state, const NetEvent *evt) {
    if (evt->data.disconnected.reason != ERR_IDENTITY_CHANGED) {
        return;
    }
    state->conn_status = CONN_STATUS_REFUSED;
    state->account.is_hub_key_changed = true;
    state->needs_redraw = true;
    if (state->modal == MODAL_SIGN_IN) {
        snprintf(state->modal_error, sizeof(state->modal_error), "%s", app_auth_hub_key_warning());
    }
}

void app_auth_store_token(AppState *state, const uint8_t token[PROTO_TOKEN_BYTES]) {
    app_auth_save_token(state, token);
    state->account.last_method = NET_AUTH_TOKEN;
}

void app_auth_persist_session(AppState *state) {
    app_auth_save_session(state);
}

void app_auth_forget_saved_token(AppState *state) {
    app_auth_forget_token(state);
}

void app_auth_enter_totp(AppState *state, bool is_retry) {
    state->modal = MODAL_SIGN_IN;
    state->auth_mode = AUTH_MODE_TOTP;
    state->modal_focus = 2;
    snprintf(state->modal_error, sizeof(state->modal_error), "%s",
             is_retry ? TR("That code did not work. Check your authenticator's clock, or use a recovery code.") : "");
    state->needs_redraw = true;
}
