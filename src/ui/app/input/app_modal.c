#include "crypto/crypto.h"
#include "ui/app/input/app_input_internal.h"

uint32_t app_modal_field_count(const AppState *state) {
    switch (state->modal) {
    case MODAL_CREATE_CHANNEL:
    case MODAL_INVITE:
    case MODAL_NEW_DM:
    case MODAL_ADD_EMOTE:
    case MODAL_SEARCH:
    case MODAL_QUICK_SWITCHER:
    case MODAL_FILES_BROWSER:
    case MODAL_REMIND:
    case MODAL_SCHEDULE_CUSTOM:  return 1;
    case MODAL_CREATE_SNIPPET:
    case MODAL_TRANSLATE_NOTICE: return 2;
    case MODAL_STATUS:    return 2;
    case MODAL_DEVICE_LINK:
        return (state->sec.needs_link && state->sec.link_stage == LINK_STAGE_IDLE) ? 1u : 0u;
    case MODAL_SIGN_IN:   return app_auth_field_count(state);
    case MODAL_PROFILE:   return app_settings_field_count(state);
    case MODAL_CHANNELS:  return app_channels_field_count(state);
    case MODAL_ADMIN:
    case MODAL_REPORT:    return app_admin_field_count(state);
    case MODAL_CALL_DEVICES:
    case MODAL_MEMBERS:
    case MODAL_FORWARD:
    case MODAL_CHANNEL_NOTIFY:
    case MODAL_SHORTCUTS:
    case MODAL_NONE:      return 0;
    }
    return 0;
}

uint32_t app_settings_field_count(const AppState *state) {
    switch (state->settings_tab) {
    case SETTINGS_TAB_PROFILE:       return (uint32_t)PROFILE_FIELD_CUSTOM + state->workspace.profile_field_count;
    case SETTINGS_TAB_NOTIFICATIONS: return (uint32_t)NOTIFY_FIELD_COUNT;
    case SETTINGS_TAB_SECURITY:      return (uint32_t)SECURITY_FIELD_COUNT;
    case SETTINGS_TAB_APPEARANCE:
    case SETTINGS_TAB_DISPLAY:
    case SETTINGS_TAB_DEVICES:
    case SETTINGS_TAB_ACCOUNT:
    case SETTINGS_TAB_ABOUT:
    case SETTINGS_TAB_COUNT:         return 0;
    }
    return 0;
}

bool app_modal_field_is_secret(const AppState *state, uint32_t field) {
    if (state->modal == MODAL_PROFILE && state->settings_tab == SETTINGS_TAB_SECURITY) {
        return field == SECURITY_FIELD_PASSWORD || field == SECURITY_FIELD_NEW_PASSWORD ||
               field == SECURITY_FIELD_CONFIRM;
    }
    if (state->modal != MODAL_SIGN_IN || field >= app_modal_field_count(state)) {
        return false;
    }
    switch (app_auth_field_kind(state, field)) {
    case AUTH_FIELD_PASSWORD:
    case AUTH_FIELD_CONFIRM:
    case AUTH_FIELD_NEW_PASSWORD: return true;
    case AUTH_FIELD_SERVER:
    case AUTH_FIELD_NAME:
    case AUTH_FIELD_RESET_CODE:
    case AUTH_FIELD_INVITE:
    case AUTH_FIELD_TOTP_CODE:    return false;
    }
    return false;
}

void app_modal_clear_fields(AppState *state) {
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        crypto_wipe(&state->modal_inputs[i], sizeof(state->modal_inputs[i]));
        input_edit_clear(&state->modal_inputs[i]);
    }
    state->modal_focus = 0;
}

static void app_modal_prepare(AppState *state, ModalKind kind) {
    if (kind == MODAL_STATUS) {
        app_status_open(state);
    } else if (kind == MODAL_PROFILE && state->settings_tab == SETTINGS_TAB_NOTIFICATIONS) {
        app_settings_notify_fill(state);
    } else if (kind == MODAL_PROFILE) {
        app_profile_discard_edit(state);
        if (state->settings_tab == SETTINGS_TAB_PROFILE) {
            app_profile_open(state);
        } else if (state->settings_tab == SETTINGS_TAB_DEVICES) {
            app_call_refresh_devices(state);
        }
    } else if (kind == MODAL_CALL_DEVICES) {
        app_call_refresh_devices(state);
    } else if (kind == MODAL_SEARCH) {
        app_search_open(state);
    } else if (kind == MODAL_QUICK_SWITCHER) {
        app_quick_switcher_open(state);
    }
}

void app_modal_open(AppState *state, ModalKind kind) {
    if ((kind == MODAL_INVITE || kind == MODAL_MEMBERS) && app_active_channel(state) == NULL) {
        return;
    }
    if (kind == MODAL_SEARCH && !state->has_account) {
        return;
    }
    if (state->modal == MODAL_SIGN_IN) {
        return;
    }
    app_sidebar_drag_cancel(state);
    app_emoji_close_picker(state);
    app_modal_clear_fields(state);
    state->modal = kind;
    state->modal_error[0] = '\0';
    state->add_emote_stage = ADD_EMOTE_NAMING;
    app_modal_prepare(state, kind);
    state->needs_redraw = true;
}

void app_modal_close(AppState *state) {
    if (state->modal == MODAL_SIGN_IN) {
        if (state->is_added_workspace && !state->has_account) {
            transport_stop(&state->transport);
            state->wants_close_workspace = true;
        }
        return;
    }
    if (state->modal == MODAL_PROFILE) {
        app_profile_discard_edit(state);
    }
    if (state->modal == MODAL_CHANNELS) {
        app_channels_on_modal_close(state);
    }
    state->modal = MODAL_NONE;
    state->modal_error[0] = '\0';
    state->add_emote_stage = ADD_EMOTE_NAMING;
    app_modal_clear_fields(state);
    state->needs_redraw = true;
}

void app_modal_focus(AppState *state, uint32_t field) {
    uint32_t count = app_modal_field_count(state);
    if (count == 0 || field >= count || field == state->modal_focus) {
        return;
    }
    InputEdit *old = app_focused_input(state);
    input_edit_select_range(old, old->cursor, old->cursor);
    state->modal_focus = field;
    state->needs_redraw = true;
}

void app_modal_cycle_focus(AppState *state, bool is_backwards) {
    uint32_t count = app_modal_field_count(state);
    if (count < 2) {
        return;
    }
    uint32_t step = is_backwards ? count - 1u : 1u;
    app_modal_focus(state, (state->modal_focus + step) % count);
}
