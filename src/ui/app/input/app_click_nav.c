#include "ui/app/input/app_input_internal.h"

static void app_click_remove_member(AppState *state, uint32_t position) {
    const DirChannel *channel = app_active_channel(state);
    if (channel == NULL) {
        return;
    }
    size_t first = 0;
    size_t count = dir_channel_members(&state->dir, channel->id, &first);
    if (position < count) {
        app_group_kick(state, state->dir.members[first + position].user_id);
    }
}

bool app_click_nav(AppState *state, const UiHit *hit) {
    switch (hit->kind) {
    case UI_HIT_WORKSPACE_TILE:
        if (hit->index < state->rail.count) {
            state->requested_workspace = hit->index + 1u;
        }
        break;
    case UI_HIT_WORKSPACE_ADD:
        state->wants_add_workspace = true;
        break;
    case UI_HIT_USER_MENU_TOGGLE:
        if (state->modal == MODAL_NONE) {
            state->notify.is_user_menu_open = !state->notify.is_user_menu_open;
        }
        break;
    case UI_HIT_WORKSPACE_INVITE_CREATE:
        app_workspace_create_invite(state);
        break;
    case UI_HIT_CHANNEL:
        if (hit->index < state->dir.channel_count) {
            app_switch_channel(state, state->dir.channels[hit->index].id);
        }
        break;
    case UI_HIT_NEW_CHANNEL:    app_modal_open(state, MODAL_CREATE_CHANNEL); break;
    case UI_HIT_NEW_DM:         app_modal_open(state, MODAL_NEW_DM); break;
    case UI_HIT_MEMBER:
    case UI_HIT_USER_CARD:
        if (hit->index < state->dir.user_count) {
            app_user_card_open(state, state->dir.users[hit->index].id);
        }
        break;
    case UI_HIT_INVITE:         app_modal_open(state, MODAL_INVITE); break;
    case UI_HIT_E2EE_TRUST_KEY:
        if (hit->index == 0) {
            app_e2ee_trust_active_dm_peer(state);
        } else if (hit->index - 1u < state->dir.user_count) {
            app_e2ee_trust_peer(state, state->dir.users[hit->index - 1u].id);
        }
        break;
    case UI_HIT_SEARCH_OPEN:    app_modal_open(state, MODAL_SEARCH); break;
    case UI_HIT_SEARCH_RESULT:
        if (state->modal == MODAL_QUICK_SWITCHER) {
            app_quick_switcher_activate(state, hit->index);
        } else {
            app_search_open_selected(state, hit->index);
        }
        break;
    case UI_HIT_MEMBERS_OPEN:   app_modal_open(state, MODAL_MEMBERS); break;
    case UI_HIT_MEMBER_REMOVE:  app_click_remove_member(state, hit->index); break;
    case UI_HIT_LEAVE_CHANNEL:
        app_group_leave_active(state);
        app_modal_close(state);
        break;
    case UI_HIT_UNREADS_VIEW:
        app_alt_view_set(state, &state->prod.is_unreads_open, !state->prod.is_unreads_open);
        break;
    case UI_HIT_JUMP_UNREAD:    app_prod_jump_to_unread(state); break;
    default: return false;
    }
    return true;
}

bool app_click_panel_action(AppState *state, const UiHit *hit) {
    switch (hit->kind) {
    case UI_HIT_ACCOUNT_ACTION:
        app_account_on_action(state, (AccountAction)(hit->index >> 16), hit->index & 0xFFFFu);
        break;
    case UI_HIT_CHANNEL_ACTION:
        app_channels_on_action(state, (ChannelAction)(hit->index >> 16), hit->index & 0xFFFFu);
        break;
    case UI_HIT_POLISH_ACTION:
        app_polish_on_action(state, (PolishAction)(hit->index >> 16), hit->index & 0xFFFFu);
        break;
    case UI_HIT_ADMIN_ACTION:
        app_admin_on_action(state, (AdminAction)(hit->index >> 16), hit->index & 0xFFFFu);
        break;
    default: return false;
    }
    return true;
}

static void app_click_settings_tab(AppState *state, uint32_t index) {
    if (index >= (uint32_t)SETTINGS_TAB_COUNT || index == (uint32_t)state->settings_tab) {
        return;
    }
    app_modal_clear_fields(state);
    app_profile_discard_edit(state);
    state->modal_error[0] = '\0';
    state->sec.result[0] = '\0';
    state->settings_tab = (SettingsTab)index;
    if (state->settings_tab == SETTINGS_TAB_DEVICES) {
        app_call_refresh_devices(state);
    } else if (state->settings_tab == SETTINGS_TAB_PROFILE) {
        app_profile_open(state);
    } else if (state->settings_tab == SETTINGS_TAB_NOTIFICATIONS) {
        app_settings_notify_fill(state);
    }
}

bool app_click_modal(AppState *state, const UiHit *hit) {
    switch (hit->kind) {
    case UI_HIT_MODAL_CLOSE:    app_modal_close(state); break;
    case UI_HIT_MODAL_SUBMIT:   app_modal_submit(state); break;
    case UI_HIT_MODAL_CANCEL:
    case UI_HIT_MODAL_BACKDROP: app_modal_close(state); break;
    case UI_HIT_MODAL_PANEL:    break;
    case UI_HIT_MODAL_FIELD:    app_modal_focus(state, hit->index); break;
    case UI_HIT_AUTH_MODE:
        if (state->modal == MODAL_SIGN_IN && hit->index <= (uint32_t)AUTH_MODE_RESET) {
            app_auth_set_mode(state, (AuthMode)hit->index);
        }
        break;
    case UI_HIT_PROFILE_OPEN:
        state->settings_tab = SETTINGS_TAB_PROFILE;
        app_modal_open(state, MODAL_PROFILE);
        break;
    case UI_HIT_SETTINGS_OPEN:
        state->settings_tab = SETTINGS_TAB_APPEARANCE;
        app_modal_open(state, MODAL_PROFILE);
        break;
    case UI_HIT_SETTINGS_TAB:   app_click_settings_tab(state, hit->index); break;
    case UI_HIT_AVATAR_PICK:    app_profile_pick_avatar(state); break;
    case UI_HIT_AVATAR_REMOVE:  app_profile_remove_avatar(state); break;
    case UI_HIT_AVATAR_CROP:    break;
    case UI_HIT_AVATAR_ZOOM:
        app_avatar_crop_set_zoom(state, avatar_crop_zoom_at_fraction(hit->fraction));
        break;
    case UI_HIT_AVATAR_ZOOM_STEP: app_avatar_crop_step_zoom(state, hit->index == 1u); break;
    case UI_HIT_SIGN_OUT:
        app_profile_discard_edit(state);
        state->modal = MODAL_NONE;
        app_modal_clear_fields(state);
        app_auth_sign_out(state);
        break;
    default: return false;
    }
    return true;
}

bool app_click_prefs(AppState *state, const UiHit *hit) {
    switch (hit->kind) {
    case UI_HIT_THEME_SELECT_PRESET:   app_prefs_select_preset(state, hit->index); break;
    case UI_HIT_THEME_SELECT_CUSTOM:   app_prefs_select_custom(state, hit->index); break;
    case UI_HIT_THEME_IMPORT:          app_media_pick_theme_file(state); break;
    case UI_HIT_ZOOM_OUT:              app_prefs_step_zoom(state, -(int32_t)UI_ZOOM_STEP_PCT); break;
    case UI_HIT_ZOOM_IN:               app_prefs_step_zoom(state, (int32_t)UI_ZOOM_STEP_PCT); break;
    case UI_HIT_ZOOM_RESET:            app_prefs_set_zoom(state, UI_ZOOM_DEFAULT_PCT); break;
    case UI_HIT_DENSITY_SET:
        if (hit->index <= (uint32_t)UI_DENSITY_COMPACT) {
            app_prefs_set_density(state, (UiDensity)hit->index);
        }
        break;
    case UI_HIT_REDUCED_MOTION_TOGGLE: app_prefs_toggle_reduced_motion(state); break;
    case UI_HIT_LINK_UNFURL_TOGGLE:
        app_prefs_toggle_link_unfurling(state);
        if (state->prefs.link_unfurling) {
            app_unfurl_scan_window(state);
        }
        break;
    case UI_HIT_READ_RECEIPTS_TOGGLE:  app_prefs_toggle_read_receipts(state); break;
    case UI_HIT_TRANSLATE_TOGGLE:      app_prefs_toggle_translate(state); break;
    case UI_HIT_TRANSLATE_CONFIGURE:   app_prod_open_translate_config(state); break;
    default: return false;
    }
    return true;
}
