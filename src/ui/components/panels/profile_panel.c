#include "ui/components/panels/profile_panel.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "core/i18n.h"
#include "ui/render/clay_util.h"
#include "ui/components/settings/account_views.h"
#include "ui/components/widgets/avatar.h"
#include "ui/components/widgets/icon.h"
#include "ui/render/rich_view.h"
#include "ui/theme/theme.h"
#include "ui/render/view.h"

#define PROFILE_PANEL_WIDTH 360.0f
#define PROFILE_HERO_SIDE   232.0f
#define PROFILE_FACT_ICON   16.0f
#define PROFILE_BUTTON_H    34.0f
#define PROFILE_MENU_WIDTH  260.0f
#define PROFILE_RECENT_MAX  5u
#define PROFILE_ROW_PAD     6

static Clay_ElementId pp_action_id(AccountAction action, uint32_t param) {
    return CLAY_IDI(ACCOUNT_ACTION_ID, account_action_index(action, param));
}

static uint16_t pp_font_size(uint16_t font) {
    switch (font) {
    case FONT_ID_SMALL:
    case FONT_ID_SMALL_BOLD: return FONT_SIZE_SMALL;
    case FONT_ID_HEADING:    return FONT_SIZE_HEADING;
    default:                 return FONT_SIZE_BODY;
    }
}

static void pp_text(StrSlice text, uint16_t font, Clay_Color color, bool is_wrapped) {
    Clay_TextElementConfigWrapMode wrap = CLAY_TEXT_WRAP_NONE;
    if (is_wrapped) {
        wrap = CLAY_TEXT_WRAP_WORDS;
    }
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = font,
        .fontSize = pp_font_size(font),
        .textColor = color,
        .wrapMode = wrap,
    }));
}

static void pp_divider(void) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}}, .backgroundColor = THEME_DIVIDER}) {}
}

static Clay_Color pp_outline_color(void) {
    Clay_Color color = THEME_TEXT_DIM;
    color.a = 110.0f;
    return color;
}

static void pp_header(Arena *frame) {
    CLAY({
        .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(THEME_HEADER_HEIGHT)},
                   .padding = {THEME_PAD_L, THEME_PAD_M, 0, 0},
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
            pp_text(str_from_cstr("Profile"), FONT_ID_BOLD, THEME_TEXT, false);
        }
        IconTool close_tool = {.icon = UI_ICON_CLOSE, .tooltip = str_from_cstr("Close")};
        icon_tool(pp_action_id(ACCT_ACT_PROFILE_CLOSE, 0), &close_tool, frame);
    }
}

static void pp_identity(const AppState *state, const DirUser *user, Arena *frame) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childAlignment = {.x = CLAY_ALIGN_X_CENTER},
                     .padding = {0, 0, 0, 8}}}) {
        avatar_hero_view(state, user, PROFILE_HERO_SIDE, frame);
    }
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 3}}) {
        rich_view_inline(state, str_from_cstr(dir_user_label(user)), FONT_ID_HEADING, THEME_TEXT, frame);
        if (user->has_extras && user->extras.title[0] != '\0') {
            pp_text(str_from_cstr(user->extras.title), FONT_ID_BODY, THEME_TEXT, true);
        }
        const char *pronouns = user->has_extras ? user->extras.pronouns : "";
        const char *joiner = (pronouns[0] != '\0') ? "  ·  " : "";
        pp_text(ui_frame_format(frame, "@%s%s%s", user->name, joiner, pronouns), FONT_ID_SMALL, THEME_TEXT_DIM, true);
    }
}

static void pp_fact_icon(UiIconKind icon, StrSlice text, Arena *frame) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 10,
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        icon_view(icon, PROFILE_FACT_ICON, THEME_TEXT_DIM, frame);
        pp_text(text, FONT_ID_BODY, THEME_TEXT, true);
    }
}

static void pp_presence_dot(ProtoPresence presence) {
    bool is_filled = presence == PROTO_PRESENCE_ONLINE || presence == PROTO_PRESENCE_DND;
    Clay_Color color = account_presence_color(presence);
    Clay_Color fill = {0};
    uint16_t ring = 2;
    if (is_filled) {
        fill = color;
        ring = 0;
    }
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(PROFILE_FACT_ICON), CLAY_SIZING_FIXED(PROFILE_FACT_ICON)},
                     .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(10), CLAY_SIZING_FIXED(10)}},
              .backgroundColor = fill,
              .cornerRadius = CLAY_CORNER_RADIUS(5),
              .border = {.color = color, .width = CLAY_BORDER_OUTSIDE(ring)}}) {}
    }
}

static void pp_fact_presence(const DirUser *user) {
    const char *label = user->is_deactivated ? "Account deleted" : account_presence_label(user->presence);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 10,
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        pp_presence_dot(user->presence);
        pp_text(str_from_cstr(label), FONT_ID_BODY, THEME_TEXT, false);
    }
}

static StrSlice pp_status_until(const DirUser *user, Arena *frame) {
    if (!user->has_extras || user->extras.status_expires_at_ms <= 0) {
        return str_from_cstr("");
    }
    time_t at = (time_t)(user->extras.status_expires_at_ms / 1000);
    time_t now = time(NULL);
    struct tm when = {0};
    struct tm today = {0};
    char *buf = arena_alloc(frame, 48, 1);
    if (buf == NULL || localtime_r(&at, &when) == NULL || localtime_r(&now, &today) == NULL) {
        return str_from_cstr("");
    }
    bool is_today = when.tm_yday == today.tm_yday && when.tm_year == today.tm_year;
    return str_make(buf, strftime(buf, 48, is_today ? "Until %H:%M" : "Until %b %d, %H:%M", &when));
}

static void pp_fact_status(const AppState *state, const DirUser *user, Arena *frame) {
    const char *emoji = user->has_extras ? user->extras.status_emoji : "";
    if (user->status[0] == '\0' && emoji[0] == '\0') {
        return;
    }
    StrSlice until = pp_status_until(user, frame);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 10,
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        if (emoji[0] != '\0') {
            rich_view_glyph(state, str_from_cstr(emoji), PROFILE_FACT_ICON, frame);
        } else {
            icon_view(UI_ICON_SMILE, PROFILE_FACT_ICON, THEME_TEXT_DIM, frame);
        }
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 1}}) {
            if (user->status[0] != '\0') {
                rich_view_inline(state, str_from_cstr(user->status), FONT_ID_BODY, THEME_TEXT, frame);
            }
            if (until.len > 0) {
                pp_text(until, FONT_ID_SMALL, THEME_TEXT_DIM, false);
            }
        }
    }
}

static void pp_fact_local_time(const DirUser *user, Arena *frame) {
    if (!user->has_extras || (user->extras.timezone[0] == '\0' && user->extras.utc_offset_min == 0)) {
        return;
    }
    time_t shifted = time(NULL) + (time_t)user->extras.utc_offset_min * 60;
    struct tm clock = {0};
    if (gmtime_r(&shifted, &clock) == NULL) {
        return;
    }
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 10,
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        icon_view(UI_ICON_CLOCK, PROFILE_FACT_ICON, THEME_TEXT_DIM, frame);
        pp_text(ui_frame_format(frame, "%02d:%02d local time", clock.tm_hour, clock.tm_min), FONT_ID_BODY,
                THEME_TEXT, false);
        if (user->extras.timezone[0] != '\0') {
            pp_text(ui_frame_format(frame, "· %s", user->extras.timezone), FONT_ID_SMALL, THEME_TEXT_DIM, false);
        }
    }
}

static StrSlice pp_role_label(const AppState *state, const DirUser *user, Arena *frame) {
    if (user->is_remote) {
        return str_from_cstr("From a connected workspace");
    }
    switch (user->role) {
    case PROTO_ROLE_OWNER:        return str_from_cstr("Workspace owner");
    case PROTO_ROLE_ADMIN:        return str_from_cstr("Workspace admin");
    case PROTO_ROLE_MULTI_GUEST:  return str_from_cstr("Guest");
    case PROTO_ROLE_SINGLE_GUEST: return str_from_cstr("Single-channel guest");
    case PROTO_ROLE_MEMBER:       break;
    }
    if (state->workspace.has_info && state->workspace.name[0] != '\0') {
        return ui_frame_format(frame, "Member of %s", state->workspace.name);
    }
    return str_from_cstr("Member");
}

static void pp_facts(const AppState *state, const DirUser *user, Arena *frame) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 9, .padding = {0, 0, 6, 4}}}) {
        pp_fact_presence(user);
        pp_fact_status(state, user, frame);
        pp_fact_local_time(user, frame);
        pp_fact_icon(UI_ICON_PERSON, pp_role_label(state, user, frame), frame);
    }
}

static void pp_outline_button(Clay_ElementId id, UiIconKind icon, const char *label, bool is_grow, Arena *frame) {
    bool is_hover = Clay_PointerOver(id);
    Clay_SizingAxis width = CLAY_SIZING_FIT(0);
    uint16_t pad = 9;
    if (is_grow) {
        width = CLAY_SIZING_GROW(0);
    }
    if (label != NULL) {
        pad = 14;
    }
    CLAY({
        .id = id,
        .layout = {.sizing = {width, CLAY_SIZING_FIXED(PROFILE_BUTTON_H)}, .padding = {pad, pad, 0, 0},
                   .childGap = 7, .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = is_hover ? THEME_ROW_HOVER : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(8),
        .border = {.color = pp_outline_color(), .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        icon_view(icon, 15.0f, THEME_TEXT, frame);
        if (label != NULL) {
            pp_text(str_from_cstr(label), FONT_ID_BOLD, THEME_TEXT, false);
        }
    }
}

static void pp_menu_item(AccountAction action, uint32_t param, StrSlice label) {
    Clay_ElementId id = pp_action_id(action, param);
    bool is_hover = Clay_PointerOver(id);
    CLAY({.id = id,
          .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {12, 12, 8, 8}},
          .backgroundColor = is_hover ? THEME_ROW_ACTIVE : THEME_MODAL,
          .cornerRadius = CLAY_CORNER_RADIUS(5)}) {
        pp_text(label, FONT_ID_BODY, is_hover ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT, true);
    }
}

static void pp_menu_divider(void) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {0, 0, 3, 3}}}) {
        pp_divider();
    }
}

static bool pp_has_field(const AppState *state, const DirUser *user, uint32_t index) {
    return user->has_extras && index < state->workspace.profile_field_count && index < PROFILE_MAX_CUSTOM_FIELDS &&
           user->extras.field_values[index][0] != '\0';
}

static void pp_menu(const AppState *state, const DirUser *user, Arena *frame) {
    CLAY({
        .id = CLAY_ID("ProfileMenu"),
        .layout = {.sizing = {.width = CLAY_SIZING_FIXED(PROFILE_MENU_WIDTH)}, .padding = CLAY_PADDING_ALL(4),
                   .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 2},
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(8),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .offset = {0, 6}, .zIndex = 8,
                     .attachPoints = {.element = CLAY_ATTACH_POINT_RIGHT_TOP,
                                      .parent = CLAY_ATTACH_POINT_RIGHT_BOTTOM}},
    }) {
        pp_menu_item(ACCT_ACT_PROFILE_COPY_NAME, 0, ui_frame_format(frame, "Copy display name: @%s", user->name));
        pp_menu_item(ACCT_ACT_PROFILE_COPY_ID, 0, str_from_cstr("Copy member ID"));
        bool has_divider = false;
        for (uint32_t i = 0; i < PROFILE_MAX_CUSTOM_FIELDS; i++) {
            if (!pp_has_field(state, user, i)) {
                continue;
            }
            if (!has_divider) {
                pp_menu_divider();
                has_divider = true;
            }
            pp_menu_item(ACCT_ACT_PROFILE_MENU_FIELD, i,
                         ui_frame_format(frame, "Copy %s", state->workspace.profile_fields[i]));
        }
    }
}

static void pp_actions(const AppState *state, const DirUser *user, Arena *frame) {
    bool is_self = user->id == state->self_user_id;
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 8}}) {
        if (is_self) {
            pp_outline_button(pp_action_id(ACCT_ACT_PROFILE_EDIT, 0), UI_ICON_PERSON, "Edit profile", true, frame);
            pp_outline_button(pp_action_id(ACCT_ACT_STATUS_OPEN, 0), UI_ICON_SMILE, "Set status", false, frame);
        } else if (!user->is_deactivated) {
            pp_outline_button(pp_action_id(ACCT_ACT_CARD_MESSAGE, 0), UI_ICON_THREAD, "Message", true, frame);
        }
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIT(0)}}}) {
            pp_outline_button(pp_action_id(ACCT_ACT_PROFILE_MENU, 0), UI_ICON_MORE_VERTICAL, NULL, false, frame);
            if (state->notify.is_profile_menu_open) {
                pp_menu(state, user, frame);
            }
        }
    }
}

static void pp_top(const AppState *state, const DirUser *user, Arena *frame) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_L, THEME_PAD_L}, .childGap = 10}}) {
        pp_identity(state, user, frame);
        pp_facts(state, user, frame);
        pp_actions(state, user, frame);
    }
}

static void pp_section_title(const char *title) {
    CLAY({.layout = {.padding = {PROFILE_ROW_PAD, PROFILE_ROW_PAD, 0, 2}}}) {
        pp_text(str_from_cstr(title), FONT_ID_BOLD, THEME_TEXT, false);
    }
}

static Clay_ElementDeclaration pp_section_box(void) {
    Clay_ElementDeclaration box = {
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                   .padding = {THEME_PAD_L - PROFILE_ROW_PAD, THEME_PAD_L - PROFILE_ROW_PAD, 14, 14},
                   .childGap = 6},
    };
    return box;
}

static bool pp_label_has(const char *label, const char *needle) {
    size_t hay_len = strlen(label);
    size_t needle_len = strlen(needle);
    for (size_t start = 0; start + needle_len <= hay_len; start++) {
        size_t i = 0;
        while (i < needle_len) {
            char c = label[start + i];
            if (c >= 'A' && c <= 'Z') {
                c = (char)(c - 'A' + 'a');
            }
            if (c != needle[i]) {
                break;
            }
            i++;
        }
        if (i == needle_len) {
            return true;
        }
    }
    return false;
}

static UiIconKind pp_field_icon(const char *label) {
    if (pp_label_has(label, "mail")) {
        return UI_ICON_MAIL;
    }
    if (pp_label_has(label, "phone") || pp_label_has(label, "mobile")) {
        return UI_ICON_PHONE;
    }
    if (pp_label_has(label, "team") || pp_label_has(label, "department") || pp_label_has(label, "manager")) {
        return UI_ICON_PEOPLE;
    }
    if (pp_label_has(label, "location") || pp_label_has(label, "office") || pp_label_has(label, "city")) {
        return UI_ICON_PLANE;
    }
    return UI_ICON_INFO;
}

static bool pp_field_is_contact(const char *label) {
    UiIconKind icon = pp_field_icon(label);
    return icon == UI_ICON_MAIL || icon == UI_ICON_PHONE || pp_label_has(label, "site") ||
           pp_label_has(label, "url") || pp_label_has(label, "link");
}

static void pp_icon_tile(UiIconKind icon, Arena *frame) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(36), CLAY_SIZING_FIXED(36)},
                     .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
          .backgroundColor = THEME_INPUT_BG,
          .cornerRadius = CLAY_CORNER_RADIUS(8)}) {
        icon_view(icon, PROFILE_FACT_ICON, THEME_TEXT, frame);
    }
}

static void pp_field_row(const AppState *state, const DirUser *user, uint32_t index, Arena *frame) {
    const char *label = state->workspace.profile_fields[index];
    Clay_ElementId id = pp_action_id(ACCT_ACT_PROFILE_COPY_FIELD, index);
    Clay_Color value_color = pp_field_is_contact(label) ? THEME_LINK : THEME_TEXT;
    CLAY({.id = id,
          .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {PROFILE_ROW_PAD, PROFILE_ROW_PAD, 5, 5},
                     .childGap = 12, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
          .backgroundColor = Clay_PointerOver(id) ? THEME_ROW_HOVER : (Clay_Color){0},
          .cornerRadius = CLAY_CORNER_RADIUS(6)}) {
        pp_icon_tile(pp_field_icon(label), frame);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2}}) {
            pp_text(str_from_cstr(label), FONT_ID_SMALL_BOLD, THEME_TEXT, true);
            pp_text(str_from_cstr(user->extras.field_values[index]), FONT_ID_BODY, value_color, true);
        }
    }
}

static void pp_fields_section(const AppState *state, const DirUser *user, Arena *frame) {
    uint32_t shown = 0;
    bool has_contact = false;
    for (uint32_t i = 0; i < PROFILE_MAX_CUSTOM_FIELDS; i++) {
        if (pp_has_field(state, user, i)) {
            shown++;
            has_contact = has_contact || pp_field_is_contact(state->workspace.profile_fields[i]);
        }
    }
    if (shown == 0) {
        return;
    }
    pp_divider();
    CLAY(pp_section_box()) {
        pp_section_title(has_contact ? "Contact information" : "Details");
        for (uint32_t i = 0; i < PROFILE_MAX_CUSTOM_FIELDS; i++) {
            if (pp_has_field(state, user, i)) {
                pp_field_row(state, user, i, frame);
            }
        }
    }
}

static void pp_insert_recent(const AppState *state, uint32_t *out, uint32_t *count, uint32_t index) {
    uint64_t key = state->dir.channels[index].last_message_id;
    uint32_t pos = *count;
    while (pos > 0 && state->dir.channels[out[pos - 1]].last_message_id < key) {
        pos--;
    }
    if (pos >= PROFILE_RECENT_MAX) {
        return;
    }
    uint32_t end = (*count < PROFILE_RECENT_MAX) ? *count : PROFILE_RECENT_MAX - 1u;
    for (uint32_t j = end; j > pos; j--) {
        out[j] = out[j - 1];
    }
    out[pos] = index;
    if (*count < PROFILE_RECENT_MAX) {
        (*count)++;
    }
}

static uint32_t pp_recent_dms(const AppState *state, const DirUser *user, uint32_t out[PROFILE_RECENT_MAX]) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < state->dir.channel_count; i++) {
        const DirChannel *channel = &state->dir.channels[i];
        bool is_with_user = channel->dm_peer_id == user->id ||
                            (channel->is_group_dm && dir_is_member(&state->dir, channel->id, user->id));
        if (is_with_user && !channel->is_archived) {
            pp_insert_recent(state, out, &count, i);
        }
    }
    return count;
}

static void pp_recent_row(const AppState *state, const DirUser *user, uint32_t index, Arena *frame) {
    const DirChannel *channel = &state->dir.channels[index];
    Clay_ElementId id = pp_action_id(ACCT_ACT_PROFILE_CHANNEL, index);
    uint16_t font = (channel->unread_count > 0) ? FONT_ID_BOLD : FONT_ID_BODY;
    CLAY({.id = id,
          .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {PROFILE_ROW_PAD, PROFILE_ROW_PAD, 5, 5},
                     .childGap = 10, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
          .backgroundColor = Clay_PointerOver(id) ? THEME_ROW_HOVER : (Clay_Color){0},
          .cornerRadius = CLAY_CORNER_RADIUS(6)}) {
        if (channel->is_group_dm) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(24), CLAY_SIZING_FIXED(24)},
                             .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
                  .backgroundColor = THEME_INPUT_BG,
                  .cornerRadius = CLAY_CORNER_RADIUS(6)}) {
                icon_view(UI_ICON_PEOPLE, 15.0f, THEME_TEXT, frame);
            }
        } else {
            avatar_view(state, user, 24.0f, false, frame);
        }
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}, .clip = {.horizontal = true}}) {
            pp_text(ui_channel_title(state, channel, frame), font, THEME_TEXT, false);
        }
    }
}

static void pp_recent_section(const AppState *state, const DirUser *user, Arena *frame) {
    uint32_t recent[PROFILE_RECENT_MAX] = {0};
    if (user->id == state->self_user_id) {
        return;
    }
    uint32_t count = pp_recent_dms(state, user, recent);
    if (count == 0) {
        return;
    }
    pp_divider();
    CLAY(pp_section_box()) {
        pp_section_title("Recent DMs");
        for (uint32_t i = 0; i < count; i++) {
            pp_recent_row(state, user, recent[i], frame);
        }
    }
}

static void pp_about_section(const DirUser *user) {
    if (user->bio[0] == '\0') {
        return;
    }
    pp_divider();
    CLAY(pp_section_box()) {
        pp_section_title("About me");
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {PROFILE_ROW_PAD, PROFILE_ROW_PAD, 0, 0}}}) {
            pp_text(str_from_cstr(user->bio), FONT_ID_BODY, THEME_TEXT, true);
        }
    }
}

static void pp_key_status(const DirUser *user, const char **out_text, Clay_Color *out_color) {
    if (!user->has_e2ee_key) {
        *out_text = "No key published yet.";
        *out_color = THEME_TEXT_DIM;
    } else if (user->e2ee_key_changed) {
        *out_text = "Changed since you first saw it. Check with them before accepting the new key.";
        *out_color = THEME_STATUS_ERROR;
    } else if (user->has_pinned_e2ee_key) {
        *out_text = "Pinned on this device the first time you saw it.";
        *out_color = THEME_TEXT_DIM;
    } else {
        *out_text = "Published.";
        *out_color = THEME_TEXT_DIM;
    }
}

static void pp_security_section(const AppState *state, const DirUser *user, Arena *frame) {
    if (user->id == state->self_user_id) {
        return;
    }
    const char *text = "";
    Clay_Color color = THEME_TEXT_DIM;
    pp_key_status(user, &text, &color);
    pp_divider();
    CLAY(pp_section_box()) {
        pp_section_title("Encryption");
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {PROFILE_ROW_PAD, PROFILE_ROW_PAD, 5, 5},
                         .childGap = 12, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            pp_icon_tile(UI_ICON_SHIELD, frame);
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                             .childGap = 2}}) {
                pp_text(str_from_cstr("End-to-end encryption key"), FONT_ID_SMALL_BOLD, THEME_TEXT, true);
                pp_text(str_from_cstr(text), FONT_ID_SMALL, color, true);
            }
        }
        if (user->e2ee_key_changed) {
            Clay_ElementId trust_id = pp_action_id(ACCT_ACT_PROFILE_TRUST_KEY, 0);
            CLAY({
                .id = trust_id,
                .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                           .padding = {PROFILE_ROW_PAD, PROFILE_ROW_PAD, 6, 6},
                           .childGap = 8, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                .backgroundColor = Clay_PointerOver(trust_id) ? THEME_ROW_HOVER : (Clay_Color){0},
                .cornerRadius = CLAY_CORNER_RADIUS(6),
            }) {
                icon_view(UI_ICON_SHIELD, 15.0f, THEME_TEXT, frame);
                pp_text(str_from_cstr("Accept New Key"), FONT_ID_SMALL_BOLD, THEME_TEXT, false);
            }
        }
    }
}

static void pp_body(const AppState *state, const DirUser *user, Arena *frame) {
    pp_top(state, user, frame);
    pp_fields_section(state, user, frame);
    pp_recent_section(state, user, frame);
    pp_about_section(user);
    pp_security_section(state, user, frame);
}

void profile_panel_layout(const AppState *state, Arena *frame) {
    if (!state->notify.is_profile_open) {
        return;
    }
    const DirUser *user = dir_find_user(&state->dir, state->notify.card_user_id);
    CLAY({
        .id = CLAY_ID(PROFILE_PANEL_ID),
        .layout = {.sizing = {CLAY_SIZING_FIXED(PROFILE_PANEL_WIDTH), CLAY_SIZING_GROW(0)},
                   .layoutDirection = CLAY_TOP_TO_BOTTOM},
        .backgroundColor = THEME_BG,
        .border = {.color = THEME_DIVIDER,
                   .width = i18n_active_is_rtl() ? (Clay_BorderWidth){.right = 1} : (Clay_BorderWidth){.left = 1}},
    }) {
        pp_header(frame);
        CLAY({
            .id = CLAY_ID(PROFILE_PANEL_BODY_ID),
            .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM},
            .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
        }) {
            if (user == NULL) {
                CLAY({.layout = {.padding = CLAY_PADDING_ALL(THEME_PAD_L)}}) {
                    pp_text(str_from_cstr("This person is not known here any more."), FONT_ID_SMALL, THEME_TEXT_DIM,
                            true);
                }
            } else {
                pp_body(state, user, frame);
            }
        }
    }
}
