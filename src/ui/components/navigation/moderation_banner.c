#include "ui/components/navigation/moderation_banner.h"

#include "core/i18n.h"
#include "ui/components/dialogs/admin_console.h"
#include "ui/components/widgets/icon.h"
#include "ui/render/clay_util.h"
#include "ui/render/view.h"
#include "ui/theme/theme.h"

static void moderation_banner_action(AdminAction action, UiIconKind icon, const char *label, Arena *frame) {
    Clay_ElementId id = CLAY_IDI(ADMIN_ACTION_ID, admin_action_index(action, 0));
    Clay_Color fg = {255, 255, 255, 255};
    Clay_Color bg = Clay_PointerOver(id) ? (Clay_Color){140, 92, 24, 255} : (Clay_Color){0};
    CLAY({
        .id = id,
        .layout = {.padding = {8, 8, 4, 4}, .childGap = 6,
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        icon_view(icon, 14.0f, fg, frame);
        CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = fg,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static StrSlice moderation_banner_message(const AppState *state, const AppModWarning *w,
                                          const DirChannel *channel, Arena *frame) {
    const DirUser *admin = (w->by_user_id != 0) ? dir_find_user(&state->dir, w->by_user_id) : NULL;
    const char *who = (admin != NULL) ? dir_user_label(admin) : TR("an admin");
    StrSlice where = (channel != NULL) ? ui_channel_title(state, channel, frame) : str_make("", 0);
    StrSlice msg = {0};
    if (where.len > 0 && w->note[0] != '\0') {
        msg = ui_frame_format(frame, TR("Warning from %s in %.*s: %s"), who, (int)where.len, where.ptr, w->note);
    } else if (where.len > 0 && w->message_id != 0) {
        msg = ui_frame_format(frame, TR("Warning from %s about your message in %.*s."), who, (int)where.len,
                              where.ptr);
    } else if (w->note[0] != '\0') {
        msg = ui_frame_format(frame, TR("Warning from %s: %s"), who, w->note);
    } else {
        msg = ui_frame_format(frame, TR("You received a warning from %s."), who);
    }
    uint32_t total = app_admin_warning_count(state);
    if (total > 1u) {
        msg = ui_frame_format(frame, TR("%.*s (%u more)"), (int)msg.len, msg.ptr, (unsigned)(total - 1u));
    }
    return msg;
}

void moderation_banner_layout(const AppState *state, Arena *frame) {
    const AppModWarning *w = app_admin_active_warning(state);
    if (w == NULL) {
        return;
    }
    const DirChannel *channel = dir_find_channel(&state->dir, w->channel_id);
    StrSlice msg = moderation_banner_message(state, w, channel, frame);
    Clay_Color fg = {255, 255, 255, 255};
    CLAY({
        .id = CLAY_ID(MODERATION_BANNER_ID),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_S, THEME_PAD_S},
            .childGap = THEME_PAD_M,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = {112, 72, 16, 255},
        .border = {.color = THEME_STATUS_WAIT, .width = {.bottom = 1}},
    }) {
        icon_view(UI_ICON_SHIELD, 16.0f, fg, frame);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
            CLAY_TEXT(clay_str(msg), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL_BOLD,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = fg,
            }));
        }
        if (channel != NULL && w->message_id != 0) {
            moderation_banner_action(ADM_ACT_WARNING_VIEW, UI_ICON_CHEVRON_RIGHT, TR("View message"), frame);
        }
        moderation_banner_action(ADM_ACT_WARNING_DISMISS, UI_ICON_CLOSE, TR("Dismiss"), frame);
    }
}
