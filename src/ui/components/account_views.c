#include "ui/components/account_views.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "ui/clay_util.h"
#include "ui/components/avatar.h"
#include "ui/components/input_bar.h"
#include "ui/rich_view.h"
#include "ui/theme.h"
#include "ui/view.h"

// ===========================================================================
// Small building blocks
// ===========================================================================

static void av_text(StrSlice text, uint16_t font, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = font,
        .fontSize = (font == FONT_ID_BOLD) ? FONT_SIZE_BODY : FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_WORDS,
    }));
}

static void av_small(const char *text, Clay_Color color) {
    av_text(str_from_cstr(text), FONT_ID_SMALL, color);
}

static void av_heading(const char *text) {
    av_text(str_from_cstr(text), FONT_ID_BOLD, THEME_TEXT);
}

// One button: CLAY_IDI(ACCOUNT_ACTION_ID, action/param). A growing button
// shares its row's width evenly with its siblings and centers its label, so
// a row of choices lines up as a grid instead of overflowing the dialog.
static void av_button_sized(AccountAction action, uint32_t param, const char *label, bool is_primary,
                            bool is_selected, bool is_grow) {
    Clay_ElementId id = CLAY_IDI(ACCOUNT_ACTION_ID, account_action_index(action, param));
    bool is_hover = Clay_PointerOver(id);
    Clay_Color bg = is_primary ? THEME_BUTTON : THEME_BUTTON_QUIET;
    if (is_selected) {
        bg = THEME_ROW_ACTIVE;
    } else if (is_hover) {
        bg = is_primary ? THEME_BUTTON_HOVER : THEME_ROW_HOVER;
    }
    Clay_Color fg = is_primary ? THEME_TEXT_ON_ACCENT : THEME_TEXT;
    Clay_SizingAxis width = is_grow ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIT(0);
    CLAY({
        .id = id,
        .layout = {.sizing = {.width = width}, .padding = {12, 12, 7, 7},
                   .childAlignment = {.x = CLAY_ALIGN_X_CENTER}},
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = is_selected ? THEME_FOCUS_BORDER : THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = is_selected ? THEME_ROW_ACTIVE_TEXT : fg,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static void av_button(AccountAction action, uint32_t param, const char *label, bool is_primary, bool is_selected) {
    av_button_sized(action, param, label, is_primary, is_selected, false);
}

static void av_toggle(AccountAction action, uint32_t param, const char *label, bool is_on) {
    char text[96];
    snprintf(text, sizeof(text), "%s %s", is_on ? "[ON] " : "[OFF]", label);
    Clay_ElementId id = CLAY_IDI(ACCOUNT_ACTION_ID, account_action_index(action, param));
    CLAY({
        .id = id,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {12, 12, 8, 8}},
        .backgroundColor = Clay_PointerOver(id) ? THEME_ROW_HOVER : (is_on ? THEME_ROW_ACTIVE : THEME_INPUT_BG),
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(clay_str(str_from_cstr(text)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = is_on ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
        }));
    }
}

static void av_field(const AppState *state, uint32_t slot, const char *label, const char *placeholder,
                     Arena *frame) {
    if (label != NULL) {
        av_small(label, THEME_TEXT_DIM);
    }
    InputFieldIndex index = (InputFieldIndex)(INPUT_FIELD_MODAL + slot);
    input_bar_field(state, &state->modal_inputs[slot], str_from_cstr(placeholder), slot == state->modal_focus,
                    index, app_modal_field_is_secret(state, slot), frame);
}

static void av_result(const AppState *state) {
    if (state->sec.result[0] != '\0') {
        av_small(state->sec.result, state->sec.is_result_error ? THEME_STATUS_ERROR : THEME_STATUS_OK);
    }
}

Clay_Color account_presence_color(ProtoPresence presence) {
    switch (presence) {
    case PROTO_PRESENCE_ONLINE:  return THEME_STATUS_OK;
    case PROTO_PRESENCE_AWAY:    return THEME_STATUS_WAIT;
    case PROTO_PRESENCE_DND:     return THEME_STATUS_ERROR;
    case PROTO_PRESENCE_OFFLINE: return THEME_OFFLINE;
    }
    return THEME_OFFLINE;
}

static const char *av_presence_label(ProtoPresence presence) {
    switch (presence) {
    case PROTO_PRESENCE_ONLINE:  return "Active";
    case PROTO_PRESENCE_AWAY:    return "Away";
    case PROTO_PRESENCE_DND:     return "Do not disturb";
    case PROTO_PRESENCE_OFFLINE: return "Offline";
    }
    return "";
}

// ===========================================================================
// Status dialog
// ===========================================================================

static const char *const AV_CLEAR_LABELS[STATUS_CLEAR_COUNT] = {
    "Don't clear", "30 minutes", "1 hour", "4 hours", "Today", "This week",
};

static void av_status_presence(const AppState *state) {
    av_small("Show me as", THEME_TEXT_DIM);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 6}}) {
        ProtoPresence options[3] = {PROTO_PRESENCE_ONLINE, PROTO_PRESENCE_AWAY, PROTO_PRESENCE_DND};
        for (uint32_t i = 0; i < 3u; i++) {
            av_button_sized(ACCT_ACT_PRESENCE, (uint32_t)options[i], av_presence_label(options[i]), false,
                            state->notify.chosen == options[i], true);
        }
    }
}

static void av_status_snooze(const AppState *state) {
    bool is_snoozed = state->prefs.dnd_until_s != 0 && (int64_t)state->prefs.dnd_until_s > (int64_t)time(NULL);
    av_small(is_snoozed ? "Notifications are paused." : "Pause notifications", THEME_TEXT_DIM);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 6}}) {
        static const uint32_t MINUTES[4] = {30u, 60u, 120u, 480u};
        static const char *const LABELS[4] = {"30 min", "1 hour", "2 hours", "8 hours"};
        for (uint32_t i = 0; i < 4u; i++) {
            av_button_sized(ACCT_ACT_SNOOZE, MINUTES[i], LABELS[i], false, false, true);
        }
        if (is_snoozed) {
            av_button_sized(ACCT_ACT_SNOOZE, 0, "Resume", true, false, true);
        }
    }
}

static void av_status_body(const AppState *state, Arena *frame) {
    av_field(state, 0, "Emoji (a shortcode, e.g. palm_tree)", "speech_balloon", frame);
    av_field(state, 1, "Status", "What's happening?", frame);
    av_button(ACCT_ACT_STATUS_CLEAR, 0, "Clear status", false, false);
    av_small("Clear after", THEME_TEXT_DIM);
    // Six choices do not fit one row of the fixed-width dialog: two rows of three.
    const uint32_t per_row = 3u;
    for (uint32_t row = 0; row * per_row < (uint32_t)STATUS_CLEAR_COUNT; row++) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 6}}) {
            for (uint32_t i = row * per_row; i < (row + 1u) * per_row && i < (uint32_t)STATUS_CLEAR_COUNT; i++) {
                av_button_sized(ACCT_ACT_STATUS_CLEAR_CHOICE, i, AV_CLEAR_LABELS[i], false,
                                state->notify.status_clear == i, true);
            }
        }
    }
    av_status_presence(state);
    av_status_snooze(state);
}

// ===========================================================================
// Profile card
// ===========================================================================

static void av_card_line(const char *label, const char *value, Arena *frame) {
    if (value == NULL || value[0] == '\0') {
        return;
    }
    av_text(ui_frame_format(frame, "%s: %s", label, value), FONT_ID_SMALL, THEME_TEXT);
}

static void av_card_local_time(const DirUser *user, Arena *frame) {
    if (!user->has_extras || (user->extras.timezone[0] == '\0' && user->extras.utc_offset_min == 0)) {
        return;
    }
    time_t shifted = time(NULL) + (time_t)user->extras.utc_offset_min * 60;
    struct tm utc = {0};
    if (gmtime_r(&shifted, &utc) == NULL) {
        return;
    }
    const char *zone = user->extras.timezone[0] != '\0' ? user->extras.timezone : "UTC";
    av_text(ui_frame_format(frame, "Local time: %02d:%02d (%s)", utc.tm_hour, utc.tm_min, zone), FONT_ID_SMALL,
            THEME_TEXT_DIM);
}

static void av_card_header(const AppState *state, const DirUser *user, Arena *frame) {
    CLAY({.layout = {.childGap = 12, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(72), CLAY_SIZING_FIXED(72)}}}) {
            avatar_view(state, user, 72.0f, true, frame);
        }
        CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 3}}) {
            rich_view_inline(state, str_from_cstr(dir_user_label(user)), FONT_ID_BOLD, THEME_TEXT, frame);
            const char *pronouns = user->has_extras ? user->extras.pronouns : "";
            av_text(ui_frame_format(frame, "@%s%s%s", user->name, pronouns[0] != '\0' ? "  ·  " : "", pronouns),
                    FONT_ID_SMALL, THEME_TEXT_DIM);
            CLAY({.layout = {.childGap = 5, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(8), CLAY_SIZING_FIXED(8)}},
                      .backgroundColor = account_presence_color(user->presence),
                      .cornerRadius = CLAY_CORNER_RADIUS(4)}) {}
                av_small(user->is_deactivated ? "Account deleted" : av_presence_label(user->presence), THEME_TEXT_DIM);
            }
        }
    }
}

static void av_card_body(const AppState *state, Arena *frame) {
    const DirUser *user = dir_find_user(&state->dir, state->notify.card_user_id);
    if (user == NULL) {
        av_small("This person is not known here any more.", THEME_TEXT_DIM);
        return;
    }
    av_card_header(state, user, frame);
    if (user->status[0] != '\0' || (user->has_extras && user->extras.status_emoji[0] != '\0')) {
        const char *emoji = user->has_extras ? user->extras.status_emoji : "";
        StrSlice line = (emoji[0] != '\0') ? ui_frame_format(frame, ":%s: %s", emoji, user->status)
                                           : str_from_cstr(user->status);
        rich_view_inline(state, line, FONT_ID_SMALL, THEME_TEXT, frame);
    }
    av_card_line("Title", user->has_extras ? user->extras.title : "", frame);
    for (uint32_t i = 0; user->has_extras && i < state->workspace.profile_field_count; i++) {
        av_card_line(state->workspace.profile_fields[i], user->extras.field_values[i], frame);
    }
    av_card_local_time(user, frame);
    if (user->bio[0] != '\0') {
        av_text(str_from_cstr(user->bio), FONT_ID_SMALL, THEME_TEXT);
    }
    if (!user->is_deactivated) {
        av_button(ACCT_ACT_CARD_MESSAGE, 0, (user->id == state->self_user_id) ? "Open notes" : "Message", true,
                  false);
    }
}

// ===========================================================================
// Device linking
// ===========================================================================

static void av_link_sas(const AppState *state) {
    av_small("Check that both devices show the same number:", THEME_TEXT_DIM);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childAlignment = {.x = CLAY_ALIGN_X_CENTER},
                     .padding = {0, 0, 8, 8}},
          .backgroundColor = THEME_INPUT_BG,
          .cornerRadius = CLAY_CORNER_RADIUS(8)}) {
        CLAY_TEXT(clay_str(str_from_cstr(state->sec.link_sas)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_HEADING,
            .textColor = THEME_TEXT,
        }));
    }
}

static void av_link_stage(const AppState *state) {
    switch (state->sec.link_stage) {
    case LINK_STAGE_IDLE:
        av_button(ACCT_ACT_LINK_REQUEST, 0, "Link with another device", true, false);
        break;
    case LINK_STAGE_REQUESTED:
        av_small("Waiting for one of your signed-in devices to approve...", THEME_TEXT_DIM);
        av_button(ACCT_ACT_LINK_CANCEL, 0, "Cancel", false, false);
        break;
    case LINK_STAGE_PROMPT:
        av_small("A new device asks to get this account's encryption keys. Approve only if you are setting it "
                 "up right now.", THEME_TEXT);
        CLAY({.layout = {.childGap = 6}}) {
            av_button(ACCT_ACT_LINK_APPROVE, 0, "Approve", true, false);
            av_button(ACCT_ACT_LINK_CANCEL, 0, "Decline", false, false);
        }
        break;
    case LINK_STAGE_OFFERED:
        av_small("Waiting for the new device...", THEME_TEXT_DIM);
        break;
    case LINK_STAGE_COMPARE:
        av_link_sas(state);
        CLAY({.layout = {.childGap = 6}}) {
            if (!state->sec.link.is_requester) {
                av_button(ACCT_ACT_LINK_CONFIRM, 0, "They match: send keys", true, false);
            }
            av_button(ACCT_ACT_LINK_CANCEL, 0, "They differ: stop", false, false);
        }
        break;
    case LINK_STAGE_SENT:
        av_small("Keys sent. The new device can read your encrypted messages now.", THEME_STATUS_OK);
        break;
    }
}

static void av_link_body(const AppState *state, Arena *frame) {
    if (state->sec.needs_link && state->sec.link_stage == LINK_STAGE_IDLE) {
        av_small("You already use Clack on another device. To read your encrypted messages here, link this "
                 "device to it, or restore your keys with your recovery key.", THEME_TEXT);
    }
    av_link_stage(state);
    if (state->sec.needs_link && state->sec.link_stage == LINK_STAGE_IDLE) {
        av_field(state, 0, "Recovery key", "XXXX-XXXX-XXXX-XXXX-XXXX-XXXX-XXXX-XXXX", frame);
        av_small("Lost every device and the key? Start over with new keys: older encrypted messages stay "
                 "unreadable on this device.", THEME_TEXT_DIM);
        av_button(ACCT_ACT_IDENTITY_RESET, 0, "Use new keys", false, false);
    }
    av_result(state);
}

// ===========================================================================
// Channel notifications
// ===========================================================================

static void av_channel_notify_body(const AppState *state, Arena *frame) {
    const DirChannel *channel = dir_find_channel(&state->dir, state->notify.notify_channel_id);
    if (channel == NULL) {
        return;
    }
    bool is_dm = channel->dm_peer_id != 0;
    av_text(ui_frame_format(frame, "Notify me about %s:",
                            is_dm ? "this conversation" : "messages in this channel"),
            FONT_ID_SMALL, THEME_TEXT_DIM);
    static const char *const LABELS[NOTIFY_LEVEL_COUNT] = {"Default", "Every message", "Mentions only",
                                                           "Nothing"};
    CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 6}}) {
        for (uint32_t i = 0; i < NOTIFY_LEVEL_COUNT; i++) {
            av_button(ACCT_ACT_CHANNEL_LEVEL, i, LABELS[i], false, channel->notify_level == i);
        }
    }
    av_toggle(ACCT_ACT_CHANNEL_MUTE, 0, "Mute (no badge, no sound; personal mentions still count)",
              channel->is_muted);
    av_small(is_dm ? "Default for direct messages: every message." : "Default for channels: mentions only.",
             THEME_TEXT_DIM);
}

// ===========================================================================
// Dialog dispatch
// ===========================================================================

void account_modal_body(const AppState *state, Arena *frame) {
    switch (state->modal) {
    case MODAL_STATUS:         av_status_body(state, frame); break;
    case MODAL_USER_CARD:      av_card_body(state, frame); break;
    case MODAL_DEVICE_LINK:    av_link_body(state, frame); break;
    case MODAL_CHANNEL_NOTIFY: av_channel_notify_body(state, frame); break;
    default:                   break;
    }
}

const char *account_modal_title(const AppState *state) {
    switch (state->modal) {
    case MODAL_STATUS:         return "Set a status";
    case MODAL_USER_CARD:      return "Profile";
    case MODAL_DEVICE_LINK:    return state->sec.needs_link ? "Link this device" : "Link a device";
    case MODAL_CHANNEL_NOTIFY: return "Notifications";
    default:                   return "";
    }
}

const char *account_modal_submit_label(const AppState *state) {
    switch (state->modal) {
    case MODAL_STATUS:      return "Save";
    case MODAL_DEVICE_LINK: return state->sec.needs_link ? "Restore with key" : NULL;
    default:                return NULL;
    }
}

// ===========================================================================
// Settings: profile extras, notifications, security
// ===========================================================================

void account_settings_profile_extras(const AppState *state, Arena *frame) {
    av_field(state, PROFILE_FIELD_PRONOUNS, "Pronouns", "e.g. they/them (optional)", frame);
    av_field(state, PROFILE_FIELD_TITLE, "Title", "what you do (optional)", frame);
    av_field(state, PROFILE_FIELD_TIMEZONE, "Time zone", "e.g. Europe/Lisbon (optional)", frame);
    for (uint32_t i = 0; i < state->workspace.profile_field_count && i < PROFILE_MAX_CUSTOM_FIELDS; i++) {
        av_field(state, PROFILE_FIELD_CUSTOM + i, state->workspace.profile_fields[i], "(optional)", frame);
    }
    av_small("Your local time is shown on your profile card, from this computer's clock.", THEME_TEXT_DIM);
}

static void av_group_rows(const AppState *state, Arena *frame) {
    for (uint32_t i = 0; i < state->notify.group_count; i++) {
        const AppUserGroup *group = &state->notify.groups[i];
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 6,
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
                av_text(ui_frame_format(frame, "@%s  (%zu)", group->name, group->member_count), FONT_ID_SMALL,
                        THEME_TEXT);
            }
            if (group->creator_id == state->self_user_id) {
                av_button(ACCT_ACT_GROUP_EDIT, i, "Edit", false, false);
                av_button(ACCT_ACT_GROUP_DELETE, i, "Delete", false, false);
            }
        }
    }
}

static void av_notify_toggles(const AppState *state) {
    av_toggle(ACCT_ACT_NOTIFY_TOGGLE, APP_NOTIFY_TOGGLE_DESKTOP, "Desktop notifications", state->prefs.notify_desktop);
    av_toggle(ACCT_ACT_NOTIFY_TOGGLE, APP_NOTIFY_TOGGLE_PREVIEWS, "Show message text in notifications",
              state->prefs.notify_previews);
    av_toggle(ACCT_ACT_NOTIFY_TOGGLE, APP_NOTIFY_TOGGLE_SOUNDS, "Sounds", state->prefs.notify_sounds);
    av_toggle(ACCT_ACT_NOTIFY_TOGGLE, APP_NOTIFY_TOGGLE_BADGE, "Badge on the Dock / taskbar icon",
              state->prefs.notify_badge);
}

void account_settings_notifications(const AppState *state, Arena *frame) {
    av_heading("Notifications");
    av_small("Decided on this device after decryption: the server never learns who was mentioned.", THEME_TEXT_DIM);
    av_notify_toggles(state);
    av_toggle(ACCT_ACT_NOTIFY_TOGGLE, APP_NOTIFY_TOGGLE_QUIET, "Quiet hours every day", state->prefs.quiet_hours);
    CLAY({.layout = {.childGap = 8, .sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
        CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
            av_field(state, NOTIFY_FIELD_QUIET_START, "From (HH:MM)", "22:00", frame);
        }
        CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
            av_field(state, NOTIFY_FIELD_QUIET_END, "To (HH:MM)", "08:00", frame);
        }
    }
    av_field(state, NOTIFY_FIELD_KEYWORDS, "Keywords that notify you (comma-separated)", "release, on-call",
             frame);
    const char *idle = (state->prefs.idle_minutes == 0)
                           ? "Never set me away automatically"
                           : ui_frame_format(frame, "Set me away after %u minutes idle", state->prefs.idle_minutes).ptr;
    av_button(ACCT_ACT_IDLE_CYCLE, 0, idle, false, false);
    av_heading("User groups");
    av_small("Mention a group with @name to notify all its members.", THEME_TEXT_DIM);
    av_group_rows(state, frame);
    av_field(state, NOTIFY_FIELD_GROUP_NAME, "Group name", "e.g. design", frame);
    av_field(state, NOTIFY_FIELD_GROUP_MEMBERS, "Members (user names, comma-separated)", "ana, bo", frame);
    av_button(ACCT_ACT_GROUP_SAVE, 0, "Save group", false, false);
    if (state->modal_error[0] != '\0') {
        av_small(state->modal_error, THEME_STATUS_ERROR);
    }
}

static void av_qr(const QrCode *qr) {
    const float module = 4.0f;
    float side = (float)(qr->size + 8u) * module;  // 4-module quiet zone.
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(side), CLAY_SIZING_FIXED(side)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = CLAY_PADDING_ALL((uint16_t)(4.0f * module))},
          .backgroundColor = {255, 255, 255, 255}}) {
        for (uint32_t y = 0; y < qr->size; y++) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(module)}}}) {
                for (uint32_t x = 0; x < qr->size; x++) {
                    Clay_Color c = qr_is_dark(qr, x, y) ? (Clay_Color){0, 0, 0, 255} : (Clay_Color){255, 255, 255, 255};
                    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(module), CLAY_SIZING_FIXED(module)}},
                          .backgroundColor = c}) {}
                }
            }
        }
    }
}

static void av_totp_codes(const AppState *state, Arena *frame) {
    av_small("Recovery codes: each signs you in once if you lose your phone. Store them somewhere safe.",
             THEME_TEXT);
    for (uint8_t i = 0; i < state->sec.recovery_count; i++) {
        const char *c = state->sec.recovery_codes[i];
        av_text(ui_frame_format(frame, "%.5s-%.5s-%.5s-%.5s", c, c + 5, c + 10, c + 15), FONT_ID_SMALL_BOLD,
                THEME_TEXT);
    }
    av_button(ACCT_ACT_TOTP_DONE, 0, "I saved them", true, false);
}

static void av_security_totp(const AppState *state, Arena *frame) {
    av_heading("Two-factor authentication");
    bool is_on = (state->sec.account_flags & PROTO_ACCOUNT_TOTP_ENABLED) != 0;
    const QrCode *qr = NULL;
    if (state->sec.totp_setup == TOTP_SETUP_CODES) {
        av_totp_codes(state, frame);
    } else if (app_sec_totp_qr(state, &qr)) {
        av_small("Scan this with your authenticator app, then type the 6-digit code it shows below.", THEME_TEXT);
        av_qr(qr);
        av_text(ui_frame_format(frame, "Or type this key: %s", state->sec.totp_secret_b32), FONT_ID_SMALL,
                THEME_TEXT_DIM);
        av_button(ACCT_ACT_TOTP_CONFIRM, 0, "Confirm code", true, false);
    } else if (is_on) {
        av_small("On. Signing in with your password also asks for a code from your authenticator.",
                 THEME_STATUS_OK);
        av_button(ACCT_ACT_TOTP_DISABLE, 0, "Turn off (password + code)", false, false);
    } else if ((state->workspace.features & PROTO_FEATURE_TOTP) != 0) {
        av_small("Off. Turn it on to require a code from an authenticator app at sign-in.", THEME_TEXT_DIM);
        av_button(ACCT_ACT_TOTP_BEGIN, 0, "Turn on (needs your password)", true, false);
    } else {
        av_small("This server does not offer two-factor authentication.", THEME_TEXT_DIM);
    }
}

static void av_security_keys(const AppState *state, Arena *frame) {
    av_heading("Encryption keys");
    bool has_backup = (state->sec.account_flags & PROTO_ACCOUNT_HAS_KEY_BACKUP) != 0;
    av_small("A recovery key restores your encrypted messages on a new device when no other device is at hand. "
             "The server stores only a sealed copy it cannot open.", THEME_TEXT_DIM);
    if (state->sec.new_recovery_key[0] != '\0') {
        av_text(ui_frame_format(frame, "Your recovery key: %s", state->sec.new_recovery_key), FONT_ID_SMALL_BOLD,
                THEME_TEXT);
        av_button(ACCT_ACT_BACKUP_DONE, 0, "I wrote it down", true, false);
    } else {
        CLAY({.layout = {.childGap = 6}}) {
            av_button(ACCT_ACT_BACKUP_CREATE, 0, has_backup ? "Make a new recovery key" : "Create a recovery key",
                      !has_backup, false);
            if (has_backup) {
                av_button(ACCT_ACT_BACKUP_DELETE, 0, "Delete backup", false, false);
            }
            av_button(ACCT_ACT_LINK_OPEN, 0, "Link a device...", false, false);
        }
    }
}

void account_settings_security(const AppState *state, Arena *frame) {
    av_heading("Password");
    av_field(state, SECURITY_FIELD_PASSWORD, "Current password", "needed for every change here", frame);
    av_field(state, SECURITY_FIELD_NEW_PASSWORD, "New password", "8 or more characters", frame);
    av_field(state, SECURITY_FIELD_CONFIRM, "Confirm new password", "the same again", frame);
    av_button(ACCT_ACT_PASSWORD_CHANGE, 0, "Change password (signs out other devices)", false, false);
    av_field(state, SECURITY_FIELD_CODE, "Code", "6-digit code, or your user name to delete the account", frame);
    av_result(state);
    av_security_totp(state, frame);
    av_security_keys(state, frame);
    av_heading("Delete account");
    av_small("Deletes your account on this server: you are removed from every channel and signed out "
             "everywhere. Your name stays reserved. Type your password and your user name above.",
             THEME_TEXT_DIM);
    av_button(ACCT_ACT_DELETE_ACCOUNT, 0, "Delete my account", false, false);
}

// ===========================================================================
// Activity
// ===========================================================================

static const char *av_activity_kind(AppActivityKind kind) {
    switch (kind) {
    case APP_ACTIVITY_MENTION: return "mentioned you";
    case APP_ACTIVITY_KEYWORD: return "used a keyword";
    case APP_ACTIVITY_DM:      return "messaged you";
    case APP_ACTIVITY_REPLY:   return "replied";
    }
    return "";
}

static void av_activity_row(const AppState *state, uint32_t index, Arena *frame) {
    const AppActivityItem *item = &state->notify.activity[index];
    const DirChannel *channel = dir_find_channel(&state->dir, item->channel_id);
    const DirUser *author = dir_find_user(&state->dir, item->author_id);
    Clay_ElementId id = CLAY_IDI(ACCOUNT_ACTION_ID, account_action_index(ACCT_ACT_ACTIVITY_ITEM, index));
    CLAY({
        .id = id,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                   .padding = {THEME_PAD_M, THEME_PAD_M, 8, 8}, .childGap = 3},
        .backgroundColor = Clay_PointerOver(id) ? THEME_ROW_HOVER : (item->is_read ? THEME_BG : THEME_INPUT_BG),
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        StrSlice where = (channel != NULL) ? ui_channel_title(state, channel, frame) : str_from_cstr("(gone)");
        av_text(ui_frame_format(frame, "%s %s in %.*s", dir_user_label(author), av_activity_kind(item->kind),
                                (int)where.len, where.ptr),
                item->is_read ? FONT_ID_SMALL : FONT_ID_SMALL_BOLD, THEME_TEXT);
        rich_view_inline(state, str_from_cstr(item->preview), FONT_ID_SMALL, THEME_TEXT_DIM, frame);
    }
}

void account_activity_view(const AppState *state, Arena *frame) {
    CLAY({
        .id = CLAY_ID("ActivityView"),
        .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                   .padding = CLAY_PADDING_ALL(THEME_PAD_L), .childGap = THEME_PAD_S},
        .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
                av_heading("Activity");
            }
            av_button(ACCT_ACT_ACTIVITY_MARK_ALL, 0, "Mark all read", false, false);
        }
        if (state->notify.activity_count == 0) {
            av_small("Mentions of you, your groups and your keywords show up here.", THEME_TEXT_DIM);
        }
        for (uint32_t i = 0; i < state->notify.activity_count; i++) {
            av_activity_row(state, i, frame);
        }
    }
}

void account_sidebar_activity_row(const AppState *state, Arena *frame) {
    bool is_open = state->notify.is_activity_open;
    uint32_t unread = app_notify_unread_activity(state);
    Clay_ElementId id = CLAY_IDI(ACCOUNT_ACTION_ID, account_action_index(ACCT_ACT_ACTIVITY_TOGGLE, 0));
    CLAY({
        .id = id,
        .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)}, .padding = {THEME_PAD_M, THEME_PAD_S, 0, 0},
                   .childGap = 8, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = is_open ? THEME_ROW_ACTIVE : (Clay_PointerOver(id) ? THEME_ROW_HOVER : THEME_SIDEBAR),
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
            CLAY_TEXT(CLAY_STRING("Activity"), CLAY_TEXT_CONFIG({
                .fontId = (is_open || unread > 0) ? FONT_ID_BOLD : FONT_ID_BODY,
                .fontSize = FONT_SIZE_BODY,
                .textColor = is_open ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
            }));
        }
        if (unread > 0) {
            CLAY({.layout = {.padding = {6, 6, 1, 1}}, .backgroundColor = THEME_BADGE,
                  .cornerRadius = CLAY_CORNER_RADIUS(8)}) {
                av_text(ui_frame_format(frame, "%u", unread), FONT_ID_SMALL_BOLD, THEME_TEXT_ON_ACCENT);
            }
        }
    }
}

void account_header_notify_button(const AppState *state, const DirChannel *channel) {
    const char *label = channel->is_muted ? "Muted" : "Notify";
    (void)state;
    av_button(ACCT_ACT_CHANNEL_NOTIFY_OPEN, 0, label, false, channel->is_muted);
}

// ===========================================================================
// @ / # suggestions
// ===========================================================================

void account_mention_popup(const AppState *state, Arena *frame) {
    AppMentionSuggestions s = {0};
    if (state->modal != MODAL_NONE || !app_mention_suggestions(state, &s)) {
        return;
    }
    CLAY({
        .id = CLAY_ID("MentionPopup"),
        .layout = {.sizing = {.width = CLAY_SIZING_FIXED(320)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                   .padding = CLAY_PADDING_ALL(4), .childGap = 2},
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(8),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .offset = {12, -6}, .zIndex = 8,
                     .attachPoints = {.element = CLAY_ATTACH_POINT_LEFT_BOTTOM, .parent = CLAY_ATTACH_POINT_LEFT_TOP}},
    }) {
        for (uint32_t i = 0; i < s.count; i++) {
            Clay_ElementId id = CLAY_IDI(ACCOUNT_ACTION_ID, account_action_index(ACCT_ACT_MENTION_PICK, i));
            bool is_selected = i == state->notify.mention_index % s.count;
            CLAY({.id = id,
                  .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {8, 8, 5, 5}, .childGap = 8},
                  .backgroundColor = (is_selected || Clay_PointerOver(id)) ? THEME_ROW_HOVER : THEME_MODAL,
                  .cornerRadius = CLAY_CORNER_RADIUS(5)}) {
                av_text(ui_frame_format(frame, "%c%s", s.sigil, s.labels[i]), FONT_ID_SMALL_BOLD, THEME_TEXT);
                av_text(str_from_cstr(s.details[i]), FONT_ID_SMALL, THEME_TEXT_DIM);
            }
        }
    }
}
