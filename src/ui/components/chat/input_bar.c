#include "ui/components/chat/input_bar.h"

#include "ui/components/chat/chat_feed.h"
#include "ui/components/chat/chat_feed_internal.h"
#include "ui/components/chat/key_change_notice.h"

#include <math.h>
#include <stdalign.h>
#include <string.h>

#include "core/i18n.h"
#include "core/emoji_data.h"
#include "ui/render/clay_util.h"
#include "ui/components/settings/account_views.h"
#include "ui/components/widgets/icon.h"
#include "ui/render/render.h"
#include "ui/render/rich_view.h"
#include "ui/theme/theme.h"
#include "ui/render/view.h"

#define INPUT_BAR_MAX_HEIGHT     150.0f
#define INPUT_BAR_VPAD           8.0f
#define INPUT_BAR_CARD_RADIUS    10.0f
#define INPUT_BAR_EMBEDDED_MIN_H 38.0f

#define INPUT_BAR_BULLET       "\xE2\x80\xA2"
#define INPUT_BAR_BULLET_BYTES 3u

static bool input_bar_is_lead_byte(char c) {
    return ((unsigned char)c & 0xC0u) != 0x80u;
}

static size_t input_bar_code_points(StrSlice text, size_t offset) {
    size_t count = 0;
    for (size_t i = 0; i < offset && i < text.len; i++) {
        count += input_bar_is_lead_byte(text.ptr[i]) ? 1u : 0u;
    }
    return count;
}

static size_t input_bar_byte_offset(StrSlice text, size_t index) {
    size_t seen = 0;
    for (size_t i = 0; i < text.len; i++) {
        if (input_bar_is_lead_byte(text.ptr[i])) {
            if (seen == index) {
                return i;
            }
            seen++;
        }
    }
    return text.len;
}

static StrSlice input_bar_mask(StrSlice text, Arena *frame) {
    size_t count = input_bar_code_points(text, text.len);
    char *buf = arena_alloc(frame, count * INPUT_BAR_BULLET_BYTES + 1u, 1);
    if (buf == NULL) {
        return (StrSlice){0};
    }
    for (size_t i = 0; i < count; i++) {
        memcpy(&buf[i * INPUT_BAR_BULLET_BYTES], INPUT_BAR_BULLET, INPUT_BAR_BULLET_BYTES);
    }
    buf[count * INPUT_BAR_BULLET_BYTES] = '\0';
    return str_make(buf, count * INPUT_BAR_BULLET_BYTES);
}

typedef struct {
    StrSlice text;
    size_t cursor;
    size_t sel_start;
    size_t sel_end;
} InputBarShown;

static InputBarShown input_bar_shown(const InputEdit *edit, bool is_secret, Arena *frame) {
    InputBarShown shown = {.text = input_edit_text(edit), .cursor = edit->cursor};
    input_edit_selection(edit, &shown.sel_start, &shown.sel_end);
    if (!is_secret) {
        return shown;
    }
    StrSlice real = shown.text;
    shown.text = input_bar_mask(real, frame);
    shown.cursor = input_bar_code_points(real, edit->cursor) * INPUT_BAR_BULLET_BYTES;
    shown.sel_start = input_bar_code_points(real, shown.sel_start) * INPUT_BAR_BULLET_BYTES;
    shown.sel_end = input_bar_code_points(real, shown.sel_end) * INPUT_BAR_BULLET_BYTES;
    return shown;
}

static Clay_Color input_bar_with_alpha(Clay_Color c, float alpha) {
    c.a = alpha;
    return c;
}

static Clay_Color input_bar_hairline(void) {
    return input_bar_with_alpha(THEME_TEXT_DIM, 55.0f);
}

Clay_Color input_bar_card_border(bool has_focus) {
    if (ui_theme_active()->is_high_contrast) {
        return has_focus ? THEME_FOCUS_BORDER : THEME_DIVIDER;
    }
    return input_bar_with_alpha(THEME_TEXT_DIM, has_focus ? 125.0f : 70.0f);
}

static void input_bar_field_inner(const AppState *state, const InputEdit *edit, StrSlice placeholder,
                                  bool has_focus, InputFieldIndex field, bool is_secret,
                                  bool is_embedded, Arena *frame) {
    UiCustom *custom = arena_alloc(frame, sizeof(UiCustom), alignof(UiCustom));
    if (custom == NULL) {
        return;
    }
    bool multiline = edit->multiline && !is_secret;
    *custom = (UiCustom){.kind = UI_CUSTOM_INPUT_LINE, .emotes = &state->emotes};
    custom->data.input_line.has_focus = has_focus;
    custom->data.input_line.multiline = multiline;
    InputBarShown shown = input_bar_shown(edit, is_secret, frame);

    float box_height = is_embedded ? INPUT_BAR_EMBEDDED_MIN_H : (float)THEME_INPUT_HEIGHT;
    if (shown.text.len == 0) {
        custom->data.input_line.text = placeholder;
        custom->data.input_line.is_placeholder = true;
    } else {
        const RichLayout *layout = rich_view_layout(state, shown.text, RICH_NO_WRAP, false, frame);
        custom->data.input_line.text = shown.text;
        custom->data.input_line.layout = layout;
        if (layout != NULL) {
            RichStyle style = rich_view_style(state, false);
            float cx = 0.0f;
            float cy = 0.0f;
            rich_text_caret_pos(layout, shown.text, shown.cursor, &style, &cx, &cy);
            custom->data.input_line.caret_x = cx;
            custom->data.input_line.caret_y = cy;
            if (multiline) {
                float wanted = layout->height + 2.0f * INPUT_BAR_VPAD;
                if (wanted > box_height) {
                    box_height = (wanted < INPUT_BAR_MAX_HEIGHT) ? wanted : INPUT_BAR_MAX_HEIGHT;
                }
            }
        }
        custom->data.input_line.sel_start = shown.sel_start;
        custom->data.input_line.sel_end = shown.sel_end;
    }
    Clay_ElementDeclaration decl = {
        .id = CLAY_IDI(INPUT_BAR_FIELD_ID, (uint32_t)field),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(box_height)},
            .padding = {is_embedded ? 14u : (uint16_t)THEME_PAD_M,
                        is_embedded ? 14u : (uint16_t)THEME_PAD_M, 0, 0},
        },
    };
    if (!is_embedded) {
        decl.backgroundColor = THEME_INPUT_BG;
        decl.cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS);
        decl.border = (Clay_BorderElementConfig){
            .color = has_focus ? THEME_FOCUS_BORDER : THEME_DIVIDER,
            .width = CLAY_BORDER_OUTSIDE(1),
        };
    }
    CLAY(decl) {
        CLAY({
            .id = CLAY_IDI(INPUT_BAR_TEXT_ID, (uint32_t)field),
            .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}},
            .custom = {.customData = custom},
        }) {}
    }
}

void input_bar_embedded_field(const AppState *state, const InputEdit *edit, StrSlice placeholder,
                              bool has_focus, InputFieldIndex field, Arena *frame) {
    input_bar_field_inner(state, edit, placeholder, has_focus, field, false, true, frame);
}

void input_bar_field(const AppState *state, const InputEdit *edit, StrSlice placeholder, bool has_focus,
                     InputFieldIndex field, bool is_secret, Arena *frame) {
    input_bar_field_inner(state, edit, placeholder, has_focus, field, is_secret, false, frame);
}

static StrSlice input_bar_placeholder(const AppState *state, Arena *frame) {
    if (state->editing_message_id != 0) {
        return str_from_cstr(TR("Edit message... (Enter to save, Esc to cancel)"));
    }
    if (state->attachments.count > 0) {
        return str_from_cstr(TR("Add a caption or press Enter to send..."));
    }
    const DirChannel *channel = app_active_channel(state);
    if (channel == NULL) {
        return str_from_cstr(TR("No channel selected"));
    }
    if (!app_may_post(state, channel, false)) {
        return str_from_cstr(TR("Only this channel's managers can post here (reply in threads if allowed)"));
    }
    StrSlice title = ui_channel_title(state, channel, frame);
    if (state->conn_status != CONN_STATUS_ONLINE) {
        return ui_frame_format(frame, TR("Message %.*s (offline: queued until reconnect)"), (int)title.len,
                               title.ptr);
    }
    return ui_frame_format(frame, TR("Message %.*s"), (int)title.len, title.ptr);
}

static Clay_TextElementConfig *input_bar_small_text(Clay_Color color) {
    return CLAY_TEXT_CONFIG({.fontId = FONT_ID_SMALL, .fontSize = FONT_SIZE_SMALL, .textColor = color});
}

static StrSlice input_bar_format_size(Arena *frame, uint64_t bytes) {
    if (bytes >= 1024u * 1024u) {
        return ui_frame_format(frame, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    }
    if (bytes >= 1024u) {
        return ui_frame_format(frame, "%.0f KB", (double)bytes / 1024.0);
    }
    return ui_frame_format(frame, "%u B", (unsigned)bytes);
}

static void input_bar_upload_line(const AppUpload *up, Arena *frame) {
    uint64_t total = (up->total > 0) ? up->total : 1u;
    float fraction = (float)up->done / (float)total;
    fraction = (fraction > 1.0f) ? 1.0f : fraction;
    StrSlice text = ui_frame_format(frame, "Sending %s  %u%%", up->name, (unsigned)(fraction * 100.0f));
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 10,
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        CLAY_TEXT(clay_str(text), input_bar_small_text(THEME_TEXT_DIM));
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(160), CLAY_SIZING_FIXED(4)}},
              .backgroundColor = THEME_DIVIDER, .cornerRadius = CLAY_CORNER_RADIUS(2)}) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_PERCENT(fraction), CLAY_SIZING_GROW(0)}},
                  .backgroundColor = THEME_ACCENT_SELF, .cornerRadius = CLAY_CORNER_RADIUS(2)}) {}
        }
    }
}

static void input_bar_stage_error(const AppAttachmentTray *tray, bool in_thread, Arena *frame) {
    if (tray == NULL || tray->error[0] == '\0') {
        return;
    }
    StrSlice msg = str_from_cstr(tray->error);
    if (tray->error_count > 1u) {
        msg = ui_frame_format(frame, TR("%.*s (%u more)"), (int)msg.len, msg.ptr,
                              (unsigned)(tray->error_count - 1u));
    }
    CLAY({
        .id = CLAY_IDI(INPUT_BAR_STAGE_ERROR_ID, in_thread ? 1u : 0u),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_S, THEME_PAD_S, 4, 4},
            .childGap = THEME_PAD_S,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = THEME_STATUS_ERROR, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {
            CLAY_TEXT(clay_str(msg), input_bar_small_text(THEME_TEXT));
        }
        IconTool dismiss = {.icon = UI_ICON_CLOSE, .tooltip = str_from_cstr(TR("Dismiss")),
                            .is_tip_above = true};
        icon_tool(CLAY_IDI(INPUT_BAR_STAGE_ERROR_DISMISS_ID, in_thread ? 1u : 0u), &dismiss, frame);
    }
}

void input_bar_transfers_for(const AppState *state, uint64_t parent_id, Arena *frame) {
    bool in_thread = parent_id != 0;
    const AppAttachmentTray *tray = in_thread ? &state->thread.attachments : &state->attachments;
    input_bar_stage_error(tray, in_thread, frame);
    uint32_t preparing = 0;
    for (size_t i = 0; i < tray->count; i++) {
        if (!tray->items[i].is_ready) {
            preparing++;
        }
    }
    if (preparing > 0) {
        StrSlice text = ui_frame_format(frame, "Preparing %u file%s...", (unsigned)preparing,
                                        preparing == 1 ? "" : "s");
        CLAY_TEXT(clay_str(text), input_bar_small_text(THEME_TEXT_DIM));
    }
    for (size_t i = 0; i < APP_MAX_UPLOADS; i++) {
        if (state->uploads[i].is_active && state->uploads[i].parent_id == parent_id) {
            input_bar_upload_line(&state->uploads[i], frame);
        }
    }
}

static void input_bar_staged_card(const AppStagedAttachment *slot, Clay_ElementId remove_id,
                                  Arena *frame) {
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(96), CLAY_SIZING_FIT(0)},
            .padding = {6, 6, 5, 5},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 4,
        },
        .backgroundColor = THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(16)},
                .childGap = 4,
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
        }) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}},
                  .clip = {.horizontal = true}}) {
                CLAY_TEXT(clay_str(str_from_cstr(slot->display_name)), CLAY_TEXT_CONFIG({
                    .fontId = FONT_ID_SMALL,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = THEME_TEXT,
                    .wrapMode = CLAY_TEXT_WRAP_NONE,
                }));
            }
            bool rm_hover = Clay_PointerOver(remove_id);
            CLAY({
                .id = remove_id,
                .layout = {
                    .sizing = {CLAY_SIZING_FIXED(16), CLAY_SIZING_FIXED(16)},
                    .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
                },
                .backgroundColor = rm_hover ? THEME_STATUS_ERROR : THEME_BUTTON_QUIET,
                .cornerRadius = CLAY_CORNER_RADIUS(4),
            }) {
                CLAY_TEXT(CLAY_STRING("x"), CLAY_TEXT_CONFIG({
                    .fontId = FONT_ID_SMALL_BOLD,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = rm_hover ? THEME_TEXT_ON_ACCENT : THEME_TEXT,
                    .wrapMode = CLAY_TEXT_WRAP_NONE,
                }));
            }
        }
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_FIXED(84), CLAY_SIZING_FIXED(48)},
                .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
                .layoutDirection = CLAY_TOP_TO_BOTTOM,
                .childGap = 2,
            },
            .backgroundColor = THEME_BG,
            .cornerRadius = CLAY_CORNER_RADIUS(4),
        }) {
            if (slot->preview != NULL && slot->preview_w > 0 && slot->preview_h > 0) {
                float pw = (float)slot->preview_w;
                float ph = (float)slot->preview_h;
                float scale = fminf(84.0f / pw, 48.0f / ph);
                float dw = fmaxf(12.0f, floorf(pw * scale));
                float dh = fmaxf(12.0f, floorf(ph * scale));
                CLAY({
                    .layout = {.sizing = {CLAY_SIZING_FIXED(dw), CLAY_SIZING_FIXED(dh)}},
                    .cornerRadius = CLAY_CORNER_RADIUS(3),
                    .image = {.imageData = slot->preview},
                }) {}
            } else if (!slot->is_ready) {
                CLAY_TEXT(CLAY_STRING("..."), input_bar_small_text(THEME_TEXT_DIM));
            } else {
                const char *kind_label = "FILE";
                if (slot->attachment.kind == ATTACH_KIND_AUDIO) {
                    kind_label = "AUDIO";
                } else if (slot->attachment.kind == ATTACH_KIND_VIDEO) {
                    kind_label = "VIDEO";
                } else if (slot->attachment.kind == ATTACH_KIND_IMAGE) {
                    kind_label = "IMAGE";
                }
                CLAY_TEXT(clay_str(str_from_cstr(kind_label)), CLAY_TEXT_CONFIG({
                    .fontId = FONT_ID_SMALL_BOLD,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = THEME_ACCENT_SELF,
                    .wrapMode = CLAY_TEXT_WRAP_NONE,
                }));
                CLAY_TEXT(clay_str(input_bar_format_size(frame, slot->attachment.size)),
                          input_bar_small_text(THEME_TEXT_DIM));
            }
        }
    }
}

void input_bar_staged_tray(const AppAttachmentTray *tray, const char *remove_btn_id, float max_width,
                           Arena *frame) {
    if (tray == NULL || tray->count == 0) {
        return;
    }
    size_t per_row = (max_width >= 102.0f) ? (size_t)(max_width / 102.0f) : 1u;
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 6,
        },
    }) {
        for (size_t row = 0; row < tray->count; row += per_row) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 6}}) {
                for (size_t i = row; i < tray->count && i < row + per_row; i++) {
                    Clay_ElementId rm_id =
                        Clay_GetElementIdWithIndex(clay_str(str_from_cstr(remove_btn_id)), (uint32_t)i);
                    input_bar_staged_card(&tray->items[i], rm_id, frame);
                }
            }
        }
    }
}

static void input_bar_vdivider(void) {
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(28)},
            .padding = {4, 4, 0, 0},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
    }) {
        CLAY({
            .layout = {.sizing = {CLAY_SIZING_FIXED(1), CLAY_SIZING_FIXED(16)}},
            .backgroundColor = input_bar_hairline(),
        }) {}
    }
}

void input_bar_attach_button(const char *id, bool is_active, Arena *frame) {
    Clay_ElementId eid = Clay_GetElementId(clay_str(str_from_cstr(id)));
    bool hovered = Clay_PointerOver(eid);
    Clay_Color bg = is_active ? THEME_ROW_ACTIVE
                              : (hovered ? THEME_ICON_BUTTON_HOVER : THEME_ICON_BUTTON);
    Clay_Color fg = is_active ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT;
    CLAY({
        .id = eid,
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(28), CLAY_SIZING_FIXED(28)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(14),
    }) {
        icon_view(UI_ICON_PLUS, 14.0f, fg, frame);
    }
}

void input_bar_icon_tool(const char *id, UiIconKind kind, float icon_size, bool is_active,
                         bool is_alert, Arena *frame) {
    Clay_ElementId eid = Clay_GetElementId(clay_str(str_from_cstr(id)));
    bool hovered = Clay_PointerOver(eid);
    Clay_Color bg = hovered ? THEME_ICON_BUTTON_HOVER
                            : (is_active ? THEME_ICON_BUTTON : (Clay_Color){0});
    Clay_Color fg = is_alert ? THEME_STATUS_ERROR
                             : ((hovered || is_active) ? THEME_TEXT : THEME_TEXT_DIM);
    CLAY({
        .id = eid,
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(28), CLAY_SIZING_FIXED(28)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        icon_view(kind, icon_size, fg, frame);
    }
}

void input_bar_text_tool(const char *id, Clay_String label, bool is_active) {
    Clay_ElementId eid = Clay_GetElementId(clay_str(str_from_cstr(id)));
    bool hovered = Clay_PointerOver(eid);
    Clay_Color bg = hovered ? THEME_ICON_BUTTON_HOVER
                            : (is_active ? THEME_ICON_BUTTON : (Clay_Color){0});
    Clay_Color fg = (hovered || is_active) ? THEME_TEXT : THEME_TEXT_DIM;
    CLAY({
        .id = eid,
        .layout = {
            .sizing = {CLAY_SIZING_FIT(28, 120), CLAY_SIZING_FIXED(28)},
            .padding = {6, 6, 0, 0},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(label, CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BODY,
            .fontSize = FONT_SIZE_BODY,
            .textColor = fg,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

void input_bar_send_button(const char *id, bool has_content, Arena *frame) {
    Clay_ElementId eid = Clay_GetElementId(clay_str(str_from_cstr(id)));
    bool hovered = Clay_PointerOver(eid);
    Clay_Color bg = has_content ? (hovered ? THEME_BUTTON_HOVER : THEME_BUTTON)
                                : (Clay_Color){0};
    Clay_Color fg = has_content ? THEME_TEXT_ON_ACCENT
                                : input_bar_with_alpha(THEME_TEXT_DIM, hovered ? 200.0f : 115.0f);
    CLAY({
        .id = eid,
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(34), CLAY_SIZING_FIXED(28)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        icon_view(UI_ICON_SEND, 16.0f, fg, frame);
    }
}

void input_bar_format_bar(const char *btn_id, bool show_hint) {
    static const struct {
        const char *label;
        uint16_t font_id;
    } BUTTONS[INPUT_FMT_COUNT] = {
        {"B", FONT_ID_SMALL_BOLD},
        {"I", FONT_ID_ITALIC},
        {"S", FONT_ID_SMALL},
        {"<>", FONT_ID_MONO},
        {"{}", FONT_ID_MONO},
        {">", FONT_ID_SMALL_BOLD},
        {"* ", FONT_ID_SMALL_BOLD},
        {"1.", FONT_ID_SMALL_BOLD},
        {"Link", FONT_ID_SMALL},
    };
    uint16_t hpad = show_hint ? 8u : 5u;
    uint16_t vpad = show_hint ? 4u : 3u;
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .childGap = 2u,
            .padding = {8, 8, 5, 5},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .border = {.color = input_bar_hairline(), .width = {.bottom = 1}},
    }) {
        for (uint32_t i = 0; i < (uint32_t)INPUT_FMT_COUNT; i++) {
            Clay_ElementId eid =
                Clay_GetElementIdWithIndex(clay_str(str_from_cstr(btn_id)), i);
            bool hovered = Clay_PointerOver(eid);
            CLAY({
                .id = eid,
                .layout = {
                    .padding = {hpad, hpad, vpad, vpad},
                    .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
                },
                .backgroundColor = hovered ? THEME_ICON_BUTTON_HOVER : (Clay_Color){0},
                .cornerRadius = CLAY_CORNER_RADIUS(5),
            }) {
                CLAY_TEXT(clay_str(str_from_cstr(BUTTONS[i].label)), CLAY_TEXT_CONFIG({
                    .fontId = BUTTONS[i].font_id,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = hovered ? THEME_TEXT : THEME_TEXT_DIM,
                    .wrapMode = CLAY_TEXT_WRAP_NONE,
                }));
            }
            if (i == 2u || i == 5u) {
                CLAY({
                    .layout = {
                        .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(18)},
                        .padding = {3, 3, 0, 0},
                        .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
                    },
                }) {
                    CLAY({
                        .layout = {.sizing = {CLAY_SIZING_FIXED(1), CLAY_SIZING_FIXED(14)}},
                        .backgroundColor = input_bar_hairline(),
                    }) {}
                }
            }
        }
        if (show_hint) {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
            CLAY_TEXT(CLAY_STRING("Cmd/Ctrl+B/I"), input_bar_small_text(THEME_TEXT_DIM));
        }
    }
}

static void input_bar_edit_banner(const AppState *state) {
    if (state->editing_message_id == 0) {
        return;
    }
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_S, THEME_PAD_S, 4, 4},
            .childGap = THEME_PAD_S,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = THEME_ROW_HOVER,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = THEME_FOCUS_BORDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        CLAY_TEXT(CLAY_STRING("Editing message (Enter to save, Esc to cancel)"),
                  input_bar_small_text(THEME_TEXT));
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
        Clay_ElementId cancel_id = CLAY_ID(INPUT_BAR_EDIT_CANCEL_ID);
        CLAY({
            .id = cancel_id,
            .layout = {.padding = {8, 8, 2, 2}},
            .backgroundColor = Clay_PointerOver(cancel_id) ? THEME_ROW_HOVER : (Clay_Color){0},
            .cornerRadius = CLAY_CORNER_RADIUS(4),
        }) {
            CLAY_TEXT(CLAY_STRING("Cancel"), input_bar_small_text(THEME_TEXT));
        }
    }
}

static void input_bar_suggestion(const AppState *state, const EmojiMatch *match, uint32_t index,
                                 bool is_selected, Arena *frame) {
    StrSlice name = match->is_custom ? str_from_cstr(state->emotes.items[match->index].name)
                                     : str_from_cstr(emoji_at(match->index)->name);
    Clay_ElementId sug_id = CLAY_IDI(INPUT_BAR_SUGGESTION_ID, index);
    bool highlighted = is_selected || Clay_PointerOver(sug_id);
    CLAY({
        .id = sug_id,
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)},
            .padding = {8, 8, 0, 0},
            .childGap = 10,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = highlighted ? THEME_ROW_ACTIVE : THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        rich_view_glyph_item(state, match->is_custom, match->index, 20.0f, frame);
        CLAY_TEXT(clay_str(ui_frame_format(frame, ":%.*s:", (int)name.len, name.ptr)),
                  CLAY_TEXT_CONFIG({.fontId = FONT_ID_BODY, .fontSize = FONT_SIZE_BODY,
                                    .textColor = highlighted ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT}));
        if (match->is_custom) {
            CLAY_TEXT(CLAY_STRING("custom"),
                      input_bar_small_text(highlighted ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT_DIM));
        }
    }
}

static void input_bar_command_row(const AppState *state, const AppCommand *c, uint32_t index, bool is_selected,
                                  Arena *frame) {
    Clay_ElementId id = CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_COMMAND_PICK, 0, 0, index));
    bool is_lit = is_selected || Clay_PointerOver(id);
    const char *bot = (c->bot_id != 0) ? dir_user_label(dir_find_user(&state->dir, c->bot_id)) : TR("built in");
    const char *description = (c->bot_id != 0) ? c->description : TR("Set a reminder only you can see");
    CLAY({.id = id,
          .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {8, 8, 4, 4},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 1},
          .backgroundColor = is_lit ? THEME_ROW_ACTIVE : THEME_MODAL,
          .cornerRadius = CLAY_CORNER_RADIUS(6),
          .clip = {.horizontal = true}}) {
        CLAY_TEXT(clay_str(ui_frame_format(frame, "/%s %s", c->name, c->usage)),
                  CLAY_TEXT_CONFIG({.fontId = FONT_ID_SMALL_BOLD, .fontSize = FONT_SIZE_SMALL,
                                    .textColor = is_lit ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
                                    .wrapMode = CLAY_TEXT_WRAP_NONE}));
        CLAY_TEXT(clay_str(ui_frame_format(frame, "%s%s%s", description, (description[0] != '\0') ? "  \u00b7  " : "",
                                           bot)),
                  input_bar_small_text(is_lit ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT_DIM));
    }
}

static void input_bar_commands(const AppState *state, Arena *frame) {
    AppCommandSuggestions s = {0};
    if (state->modal != MODAL_NONE || !app_command_suggestions(state, &s)) {
        return;
    }
    bool is_own_command = s.is_hint_only && s.items[0]->bot_id == 0;
    uint32_t selected = state->apps->suggestion_index % s.count;
    CLAY({
        .id = CLAY_ID("CommandPopup"),
        .layout = {.sizing = {CLAY_SIZING_FIXED(420), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(4),
                   .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 2},
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        .floating = {.attachTo = CLAY_ATTACH_TO_PARENT,
                     .attachPoints = {.element = CLAY_ATTACH_POINT_LEFT_BOTTOM, .parent = CLAY_ATTACH_POINT_LEFT_TOP},
                     .offset = {THEME_PAD_L, 0},
                     .zIndex = 8},
    }) {
        for (uint32_t i = 0; i < s.count; i++) {
            input_bar_command_row(state, s.items[i], i, !s.is_hint_only && i == selected, frame);
        }
        if (!is_own_command) {
            CLAY({.layout = {.padding = {8, 8, 3, 3}}}) {
                const char *note = s.has_app_commands
                                       ? TR("The app and this server can read what you send with a command.")
                                       : TR("No apps in this channel yet. Admins add them in Apps & Integrations.");
                CLAY_TEXT(clay_str(str_from_cstr(note)), input_bar_small_text(THEME_TEXT_DIM));
            }
        }
    }
}

static void input_bar_ephemeral(const AppState *state, uint32_t index, Arena *frame) {
    const AppEphemeral *e = &state->apps->ephemerals[index];
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {10, 6, 5, 5}, .childGap = 8},
          .backgroundColor = THEME_INPUT_BG,
          .cornerRadius = CLAY_CORNER_RADIUS(6),
          .border = {.color = THEME_LINK, .width = {.left = 3}}}) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2}}) {
            const char *from = (e->bot_id != 0) ? dir_user_label(dir_find_user(&state->dir, e->bot_id)) : "Clack";
            CLAY_TEXT(clay_str(ui_frame_format(frame, "%s  \u00b7  %s", from, TR("Only visible to you"))),
                      input_bar_small_text(THEME_TEXT_DIM));
            rich_view_body(state, CLAY_IDI("EphemeralText", index), str_from_cstr(e->text),
                           fmaxf(chat_feed_width() - 80.0f, 160.0f), THEME_TEXT, 0, 0, frame);
        }
        IconTool dismiss = {.icon = UI_ICON_CLOSE, .tooltip = str_from_cstr(TR("Dismiss")), .is_tip_above = true};
        icon_tool(CLAY_IDI(APPS_ACTION_ID, apps_action_index(APPS_ACT_EPHEMERAL_DISMISS, 0, 0, index)), &dismiss, frame);
    }
}

static void input_bar_ephemerals(const AppState *state, Arena *frame) {
    uint32_t rows[APP_APPS_SHOWN_EPHEMERALS];
    uint32_t count = app_ephemerals_for(state, state->active_channel_id, rows);
    if (count == 0) {
        return;
    }
    CLAY({.id = CLAY_ID("EphemeralStrip"),
          .layout = {.sizing = {.width = CLAY_SIZING_GROW(0), .height = CLAY_SIZING_FIT(0, 220)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 4},
          .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()}}) {
        for (uint32_t i = count; i > 0; i--) {
            input_bar_ephemeral(state, rows[i - 1u], frame);
        }
    }
}

static void input_bar_autocomplete(const AppState *state, Arena *frame) {
    if (state->thread.is_open && state->thread.has_focus) {
        return;
    }
    EmojiMatch matches[APP_EMOJI_MAX_SUGGESTIONS];
    size_t count = app_emoji_suggestions(state, matches, APP_EMOJI_MAX_SUGGESTIONS, NULL);
    if (count == 0) {
        return;
    }
    uint32_t selected = (state->autocomplete_index < count) ? state->autocomplete_index : 0u;
    CLAY({
        .id = CLAY_ID("Autocomplete"),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(320), CLAY_SIZING_FIT(0)},
            .padding = CLAY_PADDING_ALL(4),
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 2,
        },
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        .floating = {
            .attachTo = CLAY_ATTACH_TO_PARENT,
            .attachPoints = {.element = CLAY_ATTACH_POINT_LEFT_BOTTOM, .parent = CLAY_ATTACH_POINT_LEFT_TOP},
            .offset = {THEME_PAD_L, 0},
            .zIndex = 5,
        },
    }) {
        for (size_t i = 0; i < count; i++) {
            input_bar_suggestion(state, &matches[i], (uint32_t)i, i == selected, frame);
        }
    }
}

#define INPUT_BAR_TYPING_H 16.0f

static void input_bar_typing_line(const AppState *state, Arena *frame) {
    uint64_t ids[4];
    const char *names[4];
    uint32_t n = typing_users_in(&state->prod.typing, state->active_channel_id, ids, 4u);
    for (uint32_t i = 0; i < n; i++) {
        names[i] = dir_user_label(dir_find_user(&state->dir, ids[i]));
    }
    char *line = arena_alloc(frame, TYPING_LINE_BYTES, 1);
    size_t len = (line != NULL) ? typing_format_line(names, n, line, TYPING_LINE_BYTES) : 0u;
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(INPUT_BAR_TYPING_H)},
                     .padding = {4, 4, 0, 0},
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
          .clip = {.horizontal = true}}) {
        if (len > 0) {
            CLAY_TEXT(clay_str(str_make(line, len)), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_ITALIC,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT_DIM,
                .wrapMode = CLAY_TEXT_WRAP_NONE,
            }));
        }
    }
}

static void input_bar_send_later_popover(const AppState *state, Arena *frame) {
    if (state->prod.b == NULL || !state->prod.b->is_send_later_menu_open) {
        return;
    }
    static const char *const OPTIONS[4] = {
        "In 30 minutes",
        "In 1 hour",
        "Tomorrow at 9:00 AM",
        "Custom date & time...",
    };
    CLAY({
        .id = CLAY_ID("SendLaterPopover"),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(210), CLAY_SIZING_FIT(0)},
            .padding = CLAY_PADDING_ALL(4),
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 2,
        },
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(8),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        .floating = {
            .attachTo = CLAY_ATTACH_TO_PARENT,
            .attachPoints = {.element = CLAY_ATTACH_POINT_RIGHT_BOTTOM,
                             .parent = CLAY_ATTACH_POINT_RIGHT_TOP},
            .offset = {-(float)THEME_PAD_L, 0},
            .zIndex = 6,
        },
    }) {
        CLAY({.layout = {.padding = {8, 8, 4, 4}}}) {
            CLAY_TEXT(CLAY_STRING("Schedule message"), input_bar_small_text(THEME_TEXT_DIM));
        }
        for (uint32_t i = 0; i < 4u; i++) {
            Clay_ElementId eid = CLAY_IDI(INPUT_BAR_SEND_LATER_PRESET_ID, i);
            bool hovered = Clay_PointerOver(eid);
            CLAY({
                .id = eid,
                .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {8, 8, 6, 6}},
                .backgroundColor = hovered ? THEME_ROW_ACTIVE : THEME_MODAL,
                .cornerRadius = CLAY_CORNER_RADIUS(5),
            }) {
                CLAY_TEXT(clay_str(str_from_cstr(OPTIONS[i])), CLAY_TEXT_CONFIG({
                    .fontId = FONT_ID_SMALL,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = hovered ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
                    .wrapMode = CLAY_TEXT_WRAP_NONE,
                }));
            }
        }
    }
    (void)frame;
}

static void input_bar_send_later_chevron(bool has_content, bool is_open, Arena *frame) {
    Clay_ElementId eid = CLAY_ID(INPUT_BAR_SEND_LATER_ID);
    bool hovered = Clay_PointerOver(eid);
    Clay_Color bg = has_content ? (hovered || is_open ? THEME_BUTTON_HOVER : THEME_BUTTON)
                                : (hovered || is_open ? THEME_ICON_BUTTON_HOVER : (Clay_Color){0});
    Clay_Color fg = has_content ? THEME_TEXT_ON_ACCENT
                                : input_bar_with_alpha(THEME_TEXT_DIM, hovered ? 210.0f : 130.0f);
    CLAY({
        .id = eid,
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(22), CLAY_SIZING_FIXED(28)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        icon_view(UI_ICON_CHEVRON_DOWN, 11.0f, fg, frame);
    }
}

void input_bar_layout(const AppState *state, Arena *frame) {
    Clay_ElementData bar_data = Clay_GetElementData(CLAY_ID(INPUT_BAR_ID));
    float bar_w = (bar_data.found && bar_data.boundingBox.width > 0.0f) ? bar_data.boundingBox.width : 600.0f;
    float tray_w = fmaxf(bar_w - 2.0f * (float)THEME_PAD_L - 24.0f, 120.0f);
    bool has_focus = state->modal == MODAL_NONE && !state->thread.has_focus;
    bool is_composer_picker = state->is_picker_open && state->picker_message_id == 0 &&
                              !state->picker_in_thread;
    bool has_content = state->input.len > 0 || state->attachments.count > 0;
    bool in_call = state->call.state != CALL_STATE_IDLE;
    CLAY({
        .id = CLAY_ID(INPUT_BAR_ID),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_S, 2},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = THEME_PAD_S,
        },
        .backgroundColor = THEME_BG,
    }) {
        input_bar_autocomplete(state, frame);
        account_mention_popup(state, frame);
        input_bar_commands(state, frame);
        input_bar_send_later_popover(state, frame);
        input_bar_transfers_for(state, 0u, frame);
        input_bar_edit_banner(state);
        input_bar_ephemerals(state, frame);
        key_change_notice_layout(state, app_active_channel(state), KEY_NOTICE_IN_COMPOSER, frame);
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                .layoutDirection = CLAY_TOP_TO_BOTTOM,
            },
            .backgroundColor = THEME_INPUT_BG,
            .cornerRadius = CLAY_CORNER_RADIUS(INPUT_BAR_CARD_RADIUS),
            .border = {.color = input_bar_card_border(has_focus), .width = CLAY_BORDER_OUTSIDE(1)},
        }) {
            if (state->show_format_toolbar) {
                input_bar_format_bar(INPUT_BAR_FORMAT_BTN_ID, true);
            }
            if (state->editing_message_id == 0 && state->attachments.count > 0) {
                CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                                 .padding = {12, 12, 8, 2}}}) {
                    input_bar_staged_tray(&state->attachments, INPUT_BAR_STAGE_REMOVE_ID, tray_w, frame);
                }
            }
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                             .padding = {0, 0, 2, 0}}}) {
                input_bar_embedded_field(state, &state->input, input_bar_placeholder(state, frame),
                                         has_focus, INPUT_FIELD_COMPOSER, frame);
            }
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                             .padding = {8, 8, 4, 8},
                             .childGap = 2,
                             .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                input_bar_attach_button(INPUT_BAR_ATTACH_ID, state->attachments.count > 0, frame);
                input_bar_text_tool(INPUT_BAR_FORMAT_TOGGLE_ID, CLAY_STRING("Aa"),
                                    state->show_format_toolbar);
                input_bar_icon_tool(INPUT_BAR_EMOJI_ID, UI_ICON_SMILE, 17.0f, is_composer_picker,
                                    false, frame);
                input_bar_text_tool(INPUT_BAR_MENTION_ID, CLAY_STRING("@"), false);
                input_bar_vdivider();
                input_bar_icon_tool(INPUT_BAR_VIDEO_ID, UI_ICON_VIDEO, 18.0f,
                                    in_call && state->call.snap.cam_enabled, false, frame);
                input_bar_icon_tool(INPUT_BAR_MIC_ID, UI_ICON_MIC, 17.0f,
                                    in_call && !state->call.snap.is_muted,
                                    in_call && state->call.snap.is_muted, frame);
                input_bar_vdivider();
                input_bar_icon_tool(INPUT_BAR_CODE_ID, UI_ICON_CODE, 17.0f, false, false, frame);
                input_bar_text_tool(INPUT_BAR_SNIPPET_ID, CLAY_STRING("Snippet"),
                                    state->modal == MODAL_CREATE_SNIPPET);
                CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
                CLAY({.layout = {.childGap = 2, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                    input_bar_send_button(INPUT_BAR_SEND_ID, has_content, frame);
                    input_bar_send_later_chevron(has_content,
                                                 state->prod.b != NULL && state->prod.b->is_send_later_menu_open,
                                                 frame);
                }
            }
        }
        input_bar_typing_line(state, frame);
    }
}

static bool input_bar_box_contains(Clay_BoundingBox box, float x, float y) {
    return x >= box.x && x < box.x + box.width && y >= box.y && y < box.y + box.height;
}

bool ui_input_text_hit(const AppState *state, float x, float y, bool should_clamp, Arena *frame,
                       size_t *out_offset) {
    uint32_t index = app_focus_field(state);
    Clay_ElementId field_id = CLAY_IDI(INPUT_BAR_FIELD_ID, index);
    Clay_ElementData field = Clay_GetElementData(field_id);
    Clay_ElementData line = Clay_GetElementData(CLAY_IDI(INPUT_BAR_TEXT_ID, index));
    if (!field.found || !line.found ||
        (!should_clamp && (!Clay_PointerOver(field_id) || !input_bar_box_contains(field.boundingBox, x, y)))) {
        return false;
    }
    const InputEdit *edit = app_focused_input_const(state);
    bool is_secret = state->modal != MODAL_NONE && app_modal_field_is_secret(state, state->modal_focus);
    InputBarShown shown = input_bar_shown(edit, is_secret, frame);
    const RichLayout *layout =
        (shown.text.len > 0) ? rich_view_layout(state, shown.text, RICH_NO_WRAP, false, frame) : NULL;
    if (layout == NULL) {
        *out_offset = (edit->len > 0) ? edit->cursor : 0u;
        return true;
    }
    RichStyle style = rich_view_style(state, false);
    float caret_x = 0.0f;
    float caret_y = 0.0f;
    rich_text_caret_pos(layout, shown.text, shown.cursor, &style, &caret_x, &caret_y);
    float scroll_x = render_input_scroll(caret_x, THEME_CURSOR_WIDTH, line.boundingBox.width);
    float local_x = x - line.boundingBox.x + scroll_x;
    float local_y = layout->height / 2.0f;
    if (edit->multiline && !is_secret) {
        float avail_h = line.boundingBox.height - 2.0f * INPUT_BAR_VPAD;
        if (avail_h < style.line_height) {
            avail_h = style.line_height;
        }
        float scroll_y = render_input_scroll_y(caret_y, style.line_height, avail_h);
        local_y = (y - (line.boundingBox.y + INPUT_BAR_VPAD)) + scroll_y;
        if (local_y < 0.0f) {
            local_y = 0.0f;
        }
    }
    size_t offset = rich_text_offset_at(layout, shown.text, local_x, local_y, &style);
    if (is_secret) {
        offset = input_bar_byte_offset(input_edit_text(edit), offset / INPUT_BAR_BULLET_BYTES);
    }
    *out_offset = offset;
    return true;
}
