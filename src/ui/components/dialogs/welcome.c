#include "ui/components/dialogs/welcome.h"

#include "core/i18n.h"
#include "ui/render/clay_util.h"
#include "ui/components/chat/input_bar.h"
#include "ui/components/dialogs/modals.h"
#include "ui/theme/theme.h"
#include "ui/render/view.h"

#define WELCOME_CARD_WIDTH  380
#define WELCOME_HERO_PAD    56
#define WELCOME_HERO_MIN_WINDOW 900.0f

typedef struct {
    const char *label;
    const char *placeholder;
} WelcomeField;

static WelcomeField welcome_field_text(AuthField kind) {
    switch (kind) {
    case AUTH_FIELD_SERVER:       return (WelcomeField){TR("Server"), TR("host:port, [v6]:port, tls://... or a clack://invite link")};
    case AUTH_FIELD_NAME:         return (WelcomeField){TR("User name"), TR("e.g. alice")};
    case AUTH_FIELD_PASSWORD:     return (WelcomeField){TR("Password"), TR("8 or more characters")};
    case AUTH_FIELD_CONFIRM:      return (WelcomeField){TR("Confirm password"), TR("the same password again")};
    case AUTH_FIELD_RESET_CODE:   return (WelcomeField){TR("Reset code"), "XXXXX-XXXXX-XXXXX-XXXXX"};
    case AUTH_FIELD_NEW_PASSWORD: return (WelcomeField){TR("New password"), TR("8 or more characters")};
    case AUTH_FIELD_INVITE:       return (WelcomeField){TR("Invite code (if the server asks)"), "XXXXX-XXXXX-XXXXX-XXXXX"};
    case AUTH_FIELD_TOTP_CODE:    return (WelcomeField){TR("Authentication code"), TR("123456, or a recovery code")};
    }
    return (WelcomeField){"", ""};
}

static void welcome_text(StrSlice text, uint16_t font_id, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = font_id,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_WORDS,
    }));
}

static void welcome_logo(float side, uint16_t font_id) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(side), CLAY_SIZING_FIXED(side)},
                     .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
          .backgroundColor = THEME_BUTTON,
          .cornerRadius = CLAY_CORNER_RADIUS(side * 0.28f)}) {
        CLAY_TEXT(CLAY_STRING("C"), CLAY_TEXT_CONFIG({.fontId = font_id, .textColor = THEME_TEXT_ON_ACCENT}));
    }
}

static void welcome_feature(const char *text) {
    CLAY({.layout = {.childGap = 12, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(8), CLAY_SIZING_FIXED(8)}},
              .backgroundColor = THEME_ACCENT_PEER,
              .cornerRadius = CLAY_CORNER_RADIUS(4)}) {}
        welcome_text(str_from_cstr(text), FONT_ID_BODY, THEME_TEXT);
    }
}

static void welcome_hero(void) {
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_PERCENT(0.42f), CLAY_SIZING_GROW(0)},
            .padding = CLAY_PADDING_ALL(WELCOME_HERO_PAD),
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            .childGap = 20,
        },
        .backgroundColor = THEME_SIDEBAR,
    }) {
        CLAY({.layout = {.childGap = 12, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            welcome_logo(40.0f, FONT_ID_HEADING);
            welcome_text(str_from_cstr("Clack"), FONT_ID_HEADING, THEME_TEXT);
        }
        welcome_text(str_from_cstr(TR("Chat that opens instantly.")), FONT_ID_TITLE, THEME_TEXT);
        welcome_text(str_from_cstr(TR("A native desktop client for your own Clack server. There is no browser "
                                   "engine inside, so it starts in a blink and stays light.")),
                     FONT_ID_BODY, THEME_TEXT_DIM);
        CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 12, .padding = {0, 0, 8, 0}}}) {
            welcome_feature(TR("Channels and private messages"));
            welcome_feature(TR("Pictures, voice and video, played right in the chat"));
            welcome_feature(TR("Encrypted connection to a server key you can verify"));
        }
    }
}

static const char *welcome_title(AuthMode mode) {
    switch (mode) {
    case AUTH_MODE_SIGN_IN:  return TR("Sign in");
    case AUTH_MODE_REGISTER: return TR("Create your account");
    case AUTH_MODE_RESET:    return TR("Reset your password");
    case AUTH_MODE_SSO:      return TR("Single sign-on");
    case AUTH_MODE_TOTP:     return TR("Two-factor authentication");
    }
    return "";
}

static const char *welcome_subtitle(AuthMode mode) {
    switch (mode) {
    case AUTH_MODE_SIGN_IN:  return TR("Welcome back. Sign in to your Clack server.");
    case AUTH_MODE_REGISTER: return TR("Pick a user name and a password for this server.");
    case AUTH_MODE_RESET:
        return TR("Ask the server's operator for a reset code (they run clack_server --reset-code with your "
               "name). It works once, for an hour, and signs you out on every other device.");
    case AUTH_MODE_SSO:
        return TR("Your web browser opens so you can sign in with your organization's account.");
    case AUTH_MODE_TOTP:
        return TR("Enter the 6-digit code from your authenticator app. Lost it? Type one of your recovery codes.");
    }
    return "";
}

static const char *welcome_submit_label(AuthMode mode) {
    switch (mode) {
    case AUTH_MODE_SIGN_IN:  return TR("Sign in");
    case AUTH_MODE_REGISTER: return TR("Create account");
    case AUTH_MODE_RESET:    return TR("Set new password");
    case AUTH_MODE_SSO:      return TR("Continue in browser");
    case AUTH_MODE_TOTP:     return TR("Verify");
    }
    return "";
}

static StrSlice welcome_status(const AppState *state, Arena *frame) {
    if (!app_auth_is_busy(state) || state->auth_mode == AUTH_MODE_TOTP) {
        return (StrSlice){0};
    }
    if (state->account.sso_flow != NULL) {
        return str_from_cstr(TR("Finish the sign-in in your web browser..."));
    }
    if (state->conn_status == CONN_STATUS_CONNECTING) {
        char server[ACCOUNT_ENDPOINT_MAX_BYTES];
        app_server_label(&state->config, server, sizeof(server));
        return ui_frame_format(frame, TR("Connecting to %s..."), server);
    }
    switch (state->auth_mode) {
    case AUTH_MODE_SIGN_IN:
    case AUTH_MODE_SSO:      return str_from_cstr(TR("Signing in..."));
    case AUTH_MODE_REGISTER: return str_from_cstr(TR("Creating your account..."));
    case AUTH_MODE_RESET:    return str_from_cstr(TR("Setting your new password..."));
    case AUTH_MODE_TOTP:     return (StrSlice){0};
    }
    return (StrSlice){0};
}

static void welcome_fields(const AppState *state, Arena *frame) {
    uint32_t count = app_auth_field_count(state);
    for (uint32_t i = 0; i < count && i < APP_MODAL_MAX_FIELDS; i++) {
        AuthField kind = app_auth_field_kind(state, i);
        if (state->auth_mode == AUTH_MODE_TOTP && kind != AUTH_FIELD_TOTP_CODE) {
            continue;
        }
        WelcomeField text = welcome_field_text(kind);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 6}}) {
            welcome_text(str_from_cstr(text.label), FONT_ID_SMALL, THEME_TEXT_DIM);
            InputFieldIndex index = (InputFieldIndex)(INPUT_FIELD_MODAL + i);
            input_bar_field(state, &state->modal_inputs[i], str_from_cstr(text.placeholder), i == state->modal_focus,
                            index, app_modal_field_is_secret(state, i), frame);
        }
    }
}

static void welcome_link(AuthMode mode, const char *label) {
    Clay_ElementId link_id = CLAY_IDI(WELCOME_MODE_ID, (uint32_t)mode);
    CLAY({.id = link_id}) {
        CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL,
            .textColor = Clay_PointerOver(link_id) ? THEME_LINK_HOVER : THEME_LINK,
        }));
    }
}

static void welcome_link_line(const char *prompt, AuthMode mode, const char *label) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 6,
                     .childAlignment = {.x = CLAY_ALIGN_X_CENTER}}}) {
        welcome_text(str_from_cstr(prompt), FONT_ID_SMALL, THEME_TEXT_DIM);
        welcome_link(mode, label);
    }
}

static void welcome_submit(const AppState *state) {
    bool is_busy = app_auth_is_busy(state) && state->auth_mode != AUTH_MODE_TOTP;
    Clay_Color idle = is_busy ? THEME_BUTTON_QUIET : THEME_BUTTON;
    Clay_Color hover = is_busy ? THEME_ROW_HOVER : THEME_BUTTON_HOVER;
    const char *label = is_busy ? TR("Cancel") : welcome_submit_label(state->auth_mode);
    Clay_ElementId submit_id = CLAY_ID(MODAL_SUBMIT_ID);
    CLAY({
        .id = submit_id,
        .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(40)},
                   .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = Clay_PointerOver(submit_id) ? hover : idle,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(clay_str(str_from_cstr(label)),
                  CLAY_TEXT_CONFIG({.fontId = FONT_ID_BOLD, .textColor = is_busy ? THEME_TEXT : THEME_TEXT_ON_ACCENT}));
    }
}

static void welcome_message(const AppState *state, Arena *frame) {
    StrSlice status = welcome_status(state, frame);
    if (status.len > 0) {
        welcome_text(status, FONT_ID_SMALL, THEME_TEXT_DIM);
    } else if (state->modal_error[0] != '\0') {
        welcome_text(str_from_cstr(state->modal_error), FONT_ID_SMALL, THEME_STATUS_ERROR);
    }
}

static void welcome_links(const AppState *state) {
    switch (state->auth_mode) {
    case AUTH_MODE_SIGN_IN:
        welcome_link_line(TR("New to this server?"), AUTH_MODE_REGISTER, TR("Create an account"));
        welcome_link_line(TR("Have an organization account?"), AUTH_MODE_SSO, TR("Use single sign-on"));
        break;
    case AUTH_MODE_REGISTER:
        welcome_link_line(TR("Already have an account?"), AUTH_MODE_SIGN_IN, TR("Sign in"));
        break;
    case AUTH_MODE_RESET:
        welcome_link_line(TR("Remembered it?"), AUTH_MODE_SIGN_IN, TR("Back to sign in"));
        break;
    case AUTH_MODE_SSO:
        welcome_link_line(TR("Have a password?"), AUTH_MODE_SIGN_IN, TR("Back to sign in"));
        break;
    case AUTH_MODE_TOTP:
        welcome_link_line(TR("Wrong account?"), AUTH_MODE_SIGN_IN, TR("Cancel"));
        break;
    }
}

static void welcome_forgot_link(const AppState *state) {
    if (state->auth_mode != AUTH_MODE_SIGN_IN) {
        return;
    }
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childAlignment = {.x = CLAY_ALIGN_X_RIGHT}}}) {
        welcome_link(AUTH_MODE_RESET, TR("Forgot password?"));
    }
}

static void welcome_keychain_notice(const AppState *state) {
    const char *notice = app_auth_ephemeral_cache_notice(state);
    if (notice == NULL) {
        return;
    }
    CLAY({
        .id = CLAY_ID(WELCOME_KEYCHAIN_NOTICE_ID),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_M, THEME_PAD_M, THEME_PAD_S, THEME_PAD_S},
        },
        .backgroundColor = THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = THEME_STATUS_WAIT, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        welcome_text(str_from_cstr(notice), FONT_ID_SMALL, THEME_TEXT);
    }
}

static void welcome_card(const AppState *state, Arena *frame) {
    CLAY({
        .id = CLAY_ID(MODAL_PANEL_ID),
        .layout = {
            .sizing = {.width = CLAY_SIZING_FIXED(WELCOME_CARD_WIDTH)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 16,
        },
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 6, .padding = {0, 0, 0, 6}}}) {
            welcome_text(str_from_cstr(welcome_title(state->auth_mode)), FONT_ID_HEADING, THEME_TEXT);
            welcome_text(str_from_cstr(welcome_subtitle(state->auth_mode)), FONT_ID_BODY, THEME_TEXT_DIM);
        }
        welcome_keychain_notice(state);
        welcome_fields(state, frame);
        welcome_forgot_link(state);
        welcome_message(state, frame);
        welcome_submit(state);
        welcome_links(state);
        if (state->account.hub_fingerprint[0] != '\0') {
            welcome_text(ui_frame_format(frame, TR("Server key %.*s"), (int)AUTH_FINGERPRINT_CHARS,
                                         state->account.hub_fingerprint),
                         FONT_ID_SMALL, THEME_OFFLINE);
        }
    }
}

void welcome_layout(const AppState *state, Arena *frame) {
    bool is_wide = state->window_w >= WELCOME_HERO_MIN_WINDOW;
    CLAY({
        .id = CLAY_ID(MODAL_BACKDROP_ID),
        .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}},
        .backgroundColor = THEME_BG,
    }) {
        if (is_wide) {
            welcome_hero();
        }
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                         .padding = CLAY_PADDING_ALL(32),
                         .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
            if (!is_wide) {
                CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 24}}) {
                    CLAY({.layout = {.childGap = 10, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                        welcome_logo(32.0f, FONT_ID_BOLD);
                        welcome_text(str_from_cstr("Clack"), FONT_ID_HEADING, THEME_TEXT);
                    }
                    welcome_card(state, frame);
                }
            } else {
                welcome_card(state, frame);
            }
        }
    }
}
