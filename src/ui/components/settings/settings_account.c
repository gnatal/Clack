#include "ui/components/settings/settings_internal.h"

#include "core/i18n.h"
#include "ui/components/dialogs/modals.h"
#include "ui/render/view.h"

void settings_tab_account(const AppState *state, Arena *frame) {
    settings_heading(TR("Account & Security"));
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = CLAY_PADDING_ALL(12),
                     .childGap = 6},
          .backgroundColor = THEME_INPUT_BG,
          .cornerRadius = CLAY_CORNER_RADIUS(6),
          .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)}}) {
        settings_small(ui_frame_format(frame, TR("Account: @%s"), state->config.user_name), THEME_TEXT);
        char server[ACCOUNT_ENDPOINT_MAX_BYTES];
        app_server_label(&state->config, server, sizeof(server));
        settings_small(ui_frame_format(frame, TR("Server: %s%s"), server, state->config.use_tls ? " (TLS)" : ""),
                       THEME_TEXT_DIM);
        if (state->e2ee.has_identity) {
            settings_small(ui_frame_format(frame, TR("E2EE Identity: %.*s"),
                                           (int)E2EE_FINGERPRINT_CHARS,
                                           state->e2ee.self_fingerprint),
                           THEME_TEXT_DIM);
        }
        if (state->account.has_hub_identity) {
            settings_small(ui_frame_format(frame, TR("Pinned Hub Key: %.*s"),
                                           (int)AUTH_FINGERPRINT_CHARS,
                                           state->account.hub_fingerprint),
                           THEME_TEXT_DIM);
        }
    }
    const char *keychain_notice = app_auth_ephemeral_cache_notice(state);
    if (keychain_notice != NULL) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = CLAY_PADDING_ALL(12)},
              .backgroundColor = THEME_INPUT_BG,
              .cornerRadius = CLAY_CORNER_RADIUS(6),
              .border = {.color = THEME_STATUS_WAIT, .width = CLAY_BORDER_OUTSIDE(1)}}) {
            settings_small(str_from_cstr(keychain_notice), THEME_TEXT);
        }
    }
    if (app_workspace_can_invite(state)) {
        CLAY({.layout = {.padding = {0, 0, 6, 0}}}) {
            settings_action(SETTINGS_INVITE_LINK_ID, UI_ICON_FORWARD,
                            str_from_cstr(TR("Copy a new invite link")), frame);
        }
    }
    CLAY({.layout = {.padding = {0, 0, 6, 0}}}) {
        settings_action(MODAL_SIGN_OUT_ID, UI_ICON_CLOSE, str_from_cstr(TR("Sign out")), frame);
    }
}
