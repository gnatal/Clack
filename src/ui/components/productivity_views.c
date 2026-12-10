// Part 14B UI components: Due Reminder Banner, Later (Bookmarks & Reminders)
// view, and Scheduled Messages view. Pure presentation layer (no DB/net includes).

#include "ui/components/productivity_views.h"

#include <stdio.h>
#include <time.h>

#include "ui/clay_util.h"
#include "ui/theme.h"
#include "ui/view.h"

static StrSlice prod_fmt_wall_time(int64_t ms, Arena *frame) {
    if (ms <= 0) {
        return str_from_cstr("");
    }
    time_t sec = (time_t)(ms / 1000ll);
    struct tm tm_val = {0};
    if (localtime_r(&sec, &tm_val) == NULL) {
        return str_from_cstr("");
    }
    char buf[48];
    if (strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm_val) == 0) {
        return str_from_cstr("");
    }
    return ui_frame_format(frame, "%s", buf);
}

static void prod_pill_btn(Clay_ElementId id, const char *label, bool is_primary) {
    Clay_Color idle = is_primary ? THEME_BUTTON : THEME_BUTTON_QUIET;
    Clay_Color hover = is_primary ? THEME_BUTTON_HOVER : THEME_ROW_HOVER;
    CLAY({
        .id = id,
        .layout = {.padding = {10, 10, 5, 5}},
        .backgroundColor = Clay_Hovered() ? hover : idle,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = is_primary ? THEME_TEXT_ON_ACCENT : THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

void ui_reminder_banner(const AppState *state, Arena *frame) {
    if (state == NULL || state->prod.b == NULL || state->prod.b->active_due_reminder_id == 0) {
        return;
    }
    const ReminderItem *r = reminders_find_const(&state->prod.b->reminders,
                                                 state->prod.b->active_due_reminder_id);
    if (r == NULL || r->status != REMINDER_DUE) {
        return;
    }
    CLAY({
        .id = CLAY_ID("DueReminderBanner"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_M, THEME_PAD_M, 8, 8},
            .childGap = 8,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = THEME_INPUT_BG,
        .border = {.color = THEME_BUTTON, .width = {.bottom = 1}},
    }) {
        CLAY_TEXT(CLAY_STRING("Reminder:"), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_BUTTON,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}, .clip = {.horizontal = true}}) {
            CLAY_TEXT(clay_str(str_from_cstr(r->text)), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_BODY,
                .fontSize = FONT_SIZE_BODY,
                .textColor = THEME_TEXT,
                .wrapMode = CLAY_TEXT_WRAP_NONE,
            }));
        }
        if (r->channel_id != 0) {
            prod_pill_btn(CLAY_ID(PROD_REMINDER_JUMP_ID), "Jump", false);
        }
        prod_pill_btn(CLAY_IDI(PROD_REMINDER_SNOOZE_ID, 20u), "Snooze 20m", false);
        prod_pill_btn(CLAY_IDI(PROD_REMINDER_SNOOZE_ID, 60u), "Snooze 1h", false);
        prod_pill_btn(CLAY_IDI(PROD_REMINDER_COMPLETE_ID, UINT32_MAX), "Complete", true);
        (void)frame;
    }
}

static void prod_view_header(const char *title, StrSlice subtitle) {
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_L, THEME_PAD_L, 12, 12},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 4,
        },
        .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
    }) {
        CLAY_TEXT(clay_str(str_from_cstr(title)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_HEADING,
            .fontSize = FONT_SIZE_HEADING,
            .textColor = THEME_TEXT,
        }));
        CLAY_TEXT(clay_str(subtitle), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT_DIM,
        }));
    }
}

void ui_later_view_layout(const AppState *state, Arena *frame) {
    const AppProdB *b = state->prod.b;
    CLAY({
        .id = CLAY_ID("LaterView"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
        .backgroundColor = THEME_BG,
    }) {
        prod_view_header("Later & Reminders",
                         str_from_cstr("Saved messages and personal reminders are end-to-end encrypted."));
        // Status tabs
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                .padding = {THEME_PAD_L, THEME_PAD_L, 8, 8},
                .childGap = 8,
            },
            .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
        }) {
            static const char *const labels[3] = {"In Progress", "Completed", "Archived"};
            for (uint32_t t = 0; t < 3u; t++) {
                BookmarkStatus st = (BookmarkStatus)t;
                bool active = (b->later_tab == st);
                uint32_t cnt = bookmarks_count_by_status(&b->bookmarks, st);
                StrSlice lbl = ui_frame_format(frame, "%s (%u)", labels[t], (unsigned)cnt);
                CLAY({
                    .id = CLAY_IDI(PROD_LATER_TAB_ID, t),
                    .layout = {.padding = {12, 12, 6, 6}},
                    .backgroundColor = active ? THEME_ROW_ACTIVE
                                              : (Clay_Hovered() ? THEME_ROW_HOVER : THEME_INPUT_BG),
                    .cornerRadius = CLAY_CORNER_RADIUS(6),
                }) {
                    CLAY_TEXT(clay_str(lbl), CLAY_TEXT_CONFIG({
                        .fontId = active ? FONT_ID_SMALL_BOLD : FONT_ID_SMALL,
                        .fontSize = FONT_SIZE_SMALL,
                        .textColor = active ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
                    }));
                }
            }
        }
        // Scrollable list
        CLAY({
            .id = CLAY_ID("LaterScroll"),
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                .layoutDirection = CLAY_TOP_TO_BOTTOM,
                .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_M, THEME_PAD_L},
                .childGap = 10,
            },
            .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
        }) {
            uint32_t shown = 0;
            for (uint32_t i = 0; i < b->bookmarks.count; i++) {
                const BookmarkItem *item = &b->bookmarks.items[i];
                if (item->status != b->later_tab) {
                    continue;
                }
                shown++;
                const DirChannel *ch = dir_find_channel(&state->dir, item->channel_id);
                const DirUser *au = dir_find_user(&state->dir, item->author_id);
                StrSlice hdr = ui_frame_format(
                    frame, "%s  •  %s",
                    (ch != NULL) ? ch->name : "channel",
                    (au != NULL) ? dir_user_label(au) : "user");
                CLAY({
                    .layout = {
                        .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                        .layoutDirection = CLAY_TOP_TO_BOTTOM,
                        .padding = CLAY_PADDING_ALL(10),
                        .childGap = 6,
                    },
                    .backgroundColor = THEME_INPUT_BG,
                    .cornerRadius = CLAY_CORNER_RADIUS(8),
                    .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
                }) {
                    CLAY_TEXT(clay_str(hdr), CLAY_TEXT_CONFIG({
                        .fontId = FONT_ID_SMALL_BOLD,
                        .fontSize = FONT_SIZE_SMALL,
                        .textColor = THEME_TEXT_DIM,
                    }));
                    CLAY_TEXT(clay_str(str_from_cstr(item->preview)), CLAY_TEXT_CONFIG({
                        .fontId = FONT_ID_BODY,
                        .fontSize = FONT_SIZE_BODY,
                        .textColor = THEME_TEXT,
                        .wrapMode = CLAY_TEXT_WRAP_WORDS,
                    }));
                    CLAY({.layout = {.childGap = 8}}) {
                        prod_pill_btn(CLAY_IDI(PROD_BOOKMARK_JUMP_ID, i), "Jump", false);
                        if (item->status != BOOKMARK_COMPLETED) {
                            prod_pill_btn(CLAY_IDI(PROD_BOOKMARK_STATUS_ID, i * 4u + (uint32_t)BOOKMARK_COMPLETED),
                                          "Complete", true);
                        } else {
                            prod_pill_btn(CLAY_IDI(PROD_BOOKMARK_STATUS_ID, i * 4u + (uint32_t)BOOKMARK_IN_PROGRESS),
                                          "Reopen", false);
                        }
                        if (item->status != BOOKMARK_ARCHIVED) {
                            prod_pill_btn(CLAY_IDI(PROD_BOOKMARK_STATUS_ID, i * 4u + (uint32_t)BOOKMARK_ARCHIVED),
                                          "Archive", false);
                        }
                        prod_pill_btn(CLAY_IDI(PROD_BOOKMARK_REMOVE_ID, i), "Remove", false);
                    }
                }
            }
            if (shown == 0) {
                CLAY_TEXT(CLAY_STRING("No saved items in this tab yet. Hover a message and click Save."),
                          CLAY_TEXT_CONFIG({
                              .fontId = FONT_ID_BODY,
                              .fontSize = FONT_SIZE_BODY,
                              .textColor = THEME_TEXT_DIM,
                          }));
            }
            // Active Reminders section
            uint32_t rem_active = reminders_count_active(&b->reminders);
            if (rem_active > 0) {
                CLAY({.layout = {.padding = {0, 0, 10, 2}}}) {
                    CLAY_TEXT(CLAY_STRING("ACTIVE REMINDERS"), CLAY_TEXT_CONFIG({
                        .fontId = FONT_ID_SMALL_BOLD,
                        .fontSize = FONT_SIZE_SMALL,
                        .textColor = THEME_TEXT_DIM,
                    }));
                }
                for (uint32_t i = 0; i < b->reminders.count; i++) {
                    const ReminderItem *r = &b->reminders.items[i];
                    if (r->status == REMINDER_COMPLETED) {
                        continue;
                    }
                    StrSlice when = prod_fmt_wall_time(r->fire_at_ms, frame);
                    StrSlice meta = ui_frame_format(
                        frame, "%s  %s",
                        (r->status == REMINDER_DUE) ? "[DUE]" : "Scheduled for",
                        when.len > 0 ? when.ptr : "");
                    CLAY({
                        .layout = {
                            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                            .layoutDirection = CLAY_TOP_TO_BOTTOM,
                            .padding = CLAY_PADDING_ALL(10),
                            .childGap = 6,
                        },
                        .backgroundColor = THEME_INPUT_BG,
                        .cornerRadius = CLAY_CORNER_RADIUS(8),
                        .border = {.color = (r->status == REMINDER_DUE) ? THEME_BUTTON : THEME_DIVIDER,
                                   .width = CLAY_BORDER_OUTSIDE(1)},
                    }) {
                        CLAY_TEXT(clay_str(meta), CLAY_TEXT_CONFIG({
                            .fontId = FONT_ID_SMALL_BOLD,
                            .fontSize = FONT_SIZE_SMALL,
                            .textColor = (r->status == REMINDER_DUE) ? THEME_BUTTON : THEME_TEXT_DIM,
                        }));
                        CLAY_TEXT(clay_str(str_from_cstr(r->text)), CLAY_TEXT_CONFIG({
                            .fontId = FONT_ID_BODY,
                            .fontSize = FONT_SIZE_BODY,
                            .textColor = THEME_TEXT,
                            .wrapMode = CLAY_TEXT_WRAP_WORDS,
                        }));
                        CLAY({.layout = {.childGap = 8}}) {
                            prod_pill_btn(CLAY_IDI(PROD_REMINDER_COMPLETE_ID, i), "Complete", true);
                            prod_pill_btn(CLAY_IDI(PROD_REMINDER_REMOVE_ID, i), "Delete", false);
                        }
                    }
                }
            }
        }
    }
}

void ui_scheduled_view_layout(const AppState *state, Arena *frame) {
    const AppProdB *b = state->prod.b;
    CLAY({
        .id = CLAY_ID("ScheduledView"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
        .backgroundColor = THEME_BG,
    }) {
        prod_view_header("Scheduled Messages",
                         str_from_cstr("Pre-encrypted messages queued on the hub for future delivery."));
        CLAY({
            .id = CLAY_ID("ScheduledScroll"),
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                .layoutDirection = CLAY_TOP_TO_BOTTOM,
                .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_M, THEME_PAD_L},
                .childGap = 10,
            },
            .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
        }) {
            if (b->scheduled_count == 0) {
                CLAY_TEXT(CLAY_STRING("No scheduled messages. Click the chevron beside Send to schedule one."),
                          CLAY_TEXT_CONFIG({
                              .fontId = FONT_ID_BODY,
                              .fontSize = FONT_SIZE_BODY,
                              .textColor = THEME_TEXT_DIM,
                              .wrapMode = CLAY_TEXT_WRAP_WORDS,
                          }));
            }
            for (uint32_t i = 0; i < (uint32_t)b->scheduled_count; i++) {
                const AppScheduledEntry *e = &b->scheduled[i];
                const DirChannel *ch = dir_find_channel(&state->dir, e->channel_id);
                StrSlice when = prod_fmt_wall_time(e->deliver_at_ms, frame);
                StrSlice hdr = ui_frame_format(
                    frame, "%s  •  Sends %s",
                    (ch != NULL) ? ch->name : "channel",
                    when.len > 0 ? when.ptr : "soon");
                const char *preview = (e->preview_len > 0)
                                          ? e->preview
                                          : "[Scheduled from another device — E2EE preview local only]";
                CLAY({
                    .layout = {
                        .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                        .layoutDirection = CLAY_TOP_TO_BOTTOM,
                        .padding = CLAY_PADDING_ALL(10),
                        .childGap = 6,
                    },
                    .backgroundColor = THEME_INPUT_BG,
                    .cornerRadius = CLAY_CORNER_RADIUS(8),
                    .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
                }) {
                    CLAY_TEXT(clay_str(hdr), CLAY_TEXT_CONFIG({
                        .fontId = FONT_ID_SMALL_BOLD,
                        .fontSize = FONT_SIZE_SMALL,
                        .textColor = THEME_TEXT_DIM,
                    }));
                    CLAY_TEXT(clay_str(str_from_cstr(preview)), CLAY_TEXT_CONFIG({
                        .fontId = FONT_ID_BODY,
                        .fontSize = FONT_SIZE_BODY,
                        .textColor = THEME_TEXT,
                        .wrapMode = CLAY_TEXT_WRAP_WORDS,
                    }));
                    CLAY({.layout = {.childGap = 8}}) {
                        if (e->preview_len > 0) {
                            prod_pill_btn(CLAY_IDI(PROD_SCHEDULED_EDIT_ID, i), "Edit", false);
                            prod_pill_btn(CLAY_IDI(PROD_SCHEDULED_SEND_NOW_ID, i), "Send Now", true);
                        }
                        prod_pill_btn(CLAY_IDI(PROD_SCHEDULED_CANCEL_ID, i), "Cancel", false);
                    }
                }
            }
        }
    }
}
