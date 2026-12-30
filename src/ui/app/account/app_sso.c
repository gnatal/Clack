#include <stdio.h>
#include <string.h>

#include "core/i18n.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "net/sso_flow.h"
#include "ui/app/app_internal.h"

static bool app_sso_open_browser(AppState *state, const char *url) {
    if (state->on_open_url != NULL) {
        state->on_open_url(str_from_cstr(url), state->on_open_url_userdata);
        return true;
    }
    if (!SDL_OpenURL(url)) {
        LOG_WARN("could not open the browser: %s", SDL_GetError());
        return false;
    }
    return true;
}

static ErrCode app_sso_start_flow(AppState *state) {
    SsoFlowConfig config = {0};
    memcpy(config.authorize_url, state->workspace.sso_authorize_url, sizeof(config.authorize_url));
    memcpy(config.token_url, state->workspace.sso_token_url, sizeof(config.token_url));
    memcpy(config.client_id, state->workspace.sso_client_id, sizeof(config.client_id));
    return sso_flow_start(&config, state->wake_fn, state->wake_userdata, &state->account.sso_flow);
}

static void app_sso_fail(AppState *state, ErrCode err) {
    char message[APP_MAX_NOTICE_BYTES];
    if (err == ERR_FORBIDDEN) {
        snprintf(message, sizeof(message), "%s", TR("The sign-in was refused in the browser."));
    } else if (err == ERR_TIMEOUT) {
        snprintf(message, sizeof(message), "%s", TR("The browser sign-in took too long. Try again."));
    } else {
        snprintf(message, sizeof(message), TR("Could not finish the browser sign-in (%s)."), err_str(err));
    }
    app_auth_back_to_form(state, message);
}

bool app_sso_on_probe_refused(AppState *state, ErrCode code) {
    if (!state->account.is_sso_probe) {
        return false;
    }
    state->account.is_sso_probe = false;
    if (code != ERR_AUTH_FAILED) {
        return false;
    }
    if (!state->workspace.has_sso) {
        app_auth_back_to_form(state, TR("This server does not offer single sign-on."));
        return true;
    }
    transport_stop(&state->transport);
    state->conn_status = CONN_STATUS_SIGNED_OUT;
    state->modal_error[0] = '\0';
    state->needs_redraw = true;
    ErrCode err = app_sso_start_flow(state);
    if (err != ERR_OK) {
        app_sso_fail(state, err);
        return true;
    }
    if (!app_sso_open_browser(state, sso_flow_browser_url(state->account.sso_flow))) {
        app_auth_back_to_form(state, TR("Could not open your web browser."));
    }
    return true;
}

static ErrCode app_sso_connect(AppState *state, const SsoFlowResult *result) {
    NetCredentials creds = {0};
    creds.method = NET_AUTH_SSO;
    memcpy(creds.sso_nonce, result->nonce, sizeof(creds.sso_nonce));
    if (result->id_token_len > sizeof(creds.id_token)) {
        return ERR_TOO_LARGE;
    }
    memcpy(creds.id_token, result->id_token, result->id_token_len);
    creds.id_token_len = result->id_token_len;
    ErrCode err = app_auth_connect(state, &creds);
    net_credentials_wipe(&creds);
    return err;
}

void app_sso_drain(AppState *state) {
    SsoFlowResult result = {0};
    if (!sso_flow_poll(state->account.sso_flow, &result)) {
        return;
    }
    sso_flow_stop(&state->account.sso_flow);
    ErrCode err = (result.status == ERR_OK) ? app_sso_connect(state, &result) : result.status;
    crypto_wipe(&result, sizeof(result));
    if (err != ERR_OK) {
        app_sso_fail(state, err);
    }
    state->needs_redraw = true;
}
