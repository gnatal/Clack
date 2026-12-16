// Part 13 on the wiring layer: what the hub says about its workspace, and
// invite links created from inside the app.
//
// An invite code arrives exactly once (INVITE_LINK with has_code). It goes
// to the clipboard as a clack://invite link and is wiped; it is never
// logged, stored or shown in a notice.

#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "ui/app_internal.h"
#include "ui/workspace.h"

#define APP_INVITE_DEFAULT_TTL_MS (7ull * 24ull * 3600ull * 1000ull)
#define APP_INVITE_DEFAULT_USES   10u

void app_server_label(const AppConfig *config, char *out, size_t cap) {
    if (out == NULL || cap == 0) {
        return;
    }
    if (account_endpoint_format(config->server_host, config->server_port, out, cap) != ERR_OK) {
        snprintf(out, cap, "%s", config->server_host);
    }
}

StrSlice app_account_namespace(const AppConfig *config, char *buf, size_t cap) {
    char endpoint[ACCOUNT_ENDPOINT_MAX_BYTES];
    if (account_endpoint_format(config->server_host, config->server_port, endpoint, sizeof(endpoint)) != ERR_OK) {
        return (StrSlice){0};
    }
    int n = snprintf(buf, cap, "%s@%s", config->user_name, endpoint);
    if (n <= 0 || (size_t)n >= cap) {
        return (StrSlice){0};
    }
    return str_make(buf, (size_t)n);
}

uint32_t app_unread_total(const AppState *state) {
    uint64_t total = 0;
    for (size_t i = 0; i < state->dir.channel_count; i++) {
        total += state->dir.channels[i].unread_count;
    }
    return (total > UINT32_MAX) ? UINT32_MAX : (uint32_t)total;
}

static void app_workspace_on_info(AppState *state, const NetEvent *evt) {
    AppWorkspaceInfo info = {0};
    info.has_info = true;
    memcpy(info.name, evt->data.workspace_info.name, sizeof(info.name));
    info.name[sizeof(info.name) - 1u] = '\0';
    info.registration = evt->data.workspace_info.registration;
    info.features = evt->data.workspace_info.features;
    // Part 15: the admin's custom profile field labels (validated by transport).
    uint8_t field_count = evt->data.workspace_info.profile_field_count;
    if (field_count > PROFILE_MAX_CUSTOM_FIELDS) {
        field_count = PROFILE_MAX_CUSTOM_FIELDS;
    }
    for (uint8_t i = 0; i < field_count; i++) {
        memcpy(info.profile_fields[i], evt->data.workspace_info.profile_fields[i], sizeof(info.profile_fields[i]));
        info.profile_fields[i][sizeof(info.profile_fields[i]) - 1u] = '\0';
    }
    info.profile_field_count = field_count;
    // Part 21: compliance mode (signed by the pinned hub identity) and SSO.
    info.compliance_flags = evt->data.workspace_info.compliance_flags;
    info.is_policy_verified = evt->data.workspace_info.is_policy_verified;
    info.emoji_policy = evt->data.workspace_info.emoji_policy;
    info.has_sso = evt->data.workspace_info.has_sso;
    memcpy(info.sso_authorize_url, evt->data.workspace_info.sso_authorize_url, sizeof(info.sso_authorize_url));
    memcpy(info.sso_token_url, evt->data.workspace_info.sso_token_url, sizeof(info.sso_token_url));
    memcpy(info.sso_client_id, evt->data.workspace_info.sso_client_id, sizeof(info.sso_client_id));
    info.sso_authorize_url[sizeof(info.sso_authorize_url) - 1u] = '\0';
    info.sso_token_url[sizeof(info.sso_token_url) - 1u] = '\0';
    info.sso_client_id[sizeof(info.sso_client_id) - 1u] = '\0';
    state->workspace = info;
}

static void app_workspace_on_invite(AppState *state, NetEvent *evt) {
    if (!evt->data.invite_link.has_code) {
        return;  // A list row: the settings dialog does not list them (yet).
    }
    WorkspaceInvite invite = {0};
    memcpy(invite.host, state->config.server_host, sizeof(invite.host));
    invite.port = state->config.server_port;
    invite.use_tls = state->config.use_tls;
    memcpy(invite.code, evt->data.invite_link.code, PROTO_INVITE_CODE_CHARS);
    char link[WORKSPACE_INVITE_LINK_MAX_BYTES];
    ErrCode err = workspace_invite_link_format(&invite, link, sizeof(link));
    bool is_copied = err == ERR_OK && SDL_SetClipboardText(link);
    crypto_wipe(&invite, sizeof(invite));
    crypto_wipe(link, sizeof(link));
    crypto_wipe(evt->data.invite_link.code, sizeof(evt->data.invite_link.code));
    if (is_copied) {
        app_notice(state, "Invite link copied to the clipboard (valid 7 days, 10 uses). It is shown only once.");
    } else {
        app_notice(state, "The invite was created, but it could not be copied to the clipboard.");
    }
}

void app_workspace_on_net_event(AppState *state, NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_WORKSPACE_INFO:
        app_workspace_on_info(state, evt);
        break;
    case NET_EVT_INVITE_LINK:
        app_workspace_on_invite(state, evt);
        break;
    case NET_EVT_INVITE_LIST_DONE:
        break;
    default:
        break;
    }
}

bool app_workspace_can_invite(const AppState *state) {
    return state->conn_status == CONN_STATUS_ONLINE && state->workspace.has_info &&
           (state->workspace.features & (uint32_t)PROTO_FEATURE_INVITES) != 0;
}

void app_workspace_create_invite(AppState *state) {
    if (!app_workspace_can_invite(state)) {
        app_notice(state, "This server does not let members create invite links.");
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_INVITE_LINK_CREATE;
    cmd.data.invite_link_create.expires_in_ms = APP_INVITE_DEFAULT_TTL_MS;
    cmd.data.invite_link_create.max_uses = APP_INVITE_DEFAULT_USES;
    app_send_command(state, &cmd);
}
