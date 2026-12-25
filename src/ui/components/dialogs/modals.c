#include "ui/components/chat/key_change_notice.h"
#include "ui/components/dialogs/modals.h"

#include <string.h>

#include "core/i18n.h"
#include "ui/render/clay_util.h"
#include "ui/components/settings/account_views.h"
#include "ui/components/dialogs/admin_console.h"
#include "ui/components/dialogs/channel_views.h"
#include "ui/components/widgets/icon.h"
#include "ui/components/chat/input_bar.h"
#include "ui/components/settings/settings_modal.h"
#include "ui/theme/theme.h"
#include "ui/render/view.h"

typedef struct {
    StrSlice title;
    StrSlice description;
    StrSlice placeholder;
    StrSlice submit_label;
} ModalText;

static ModalText modals_text(const AppState *state, Arena *frame) {
    ModalText text = {0};
    switch (state->modal) {
    case MODAL_CREATE_CHANNEL:
        text.title = str_from_cstr("Create a channel");
        text.description = str_from_cstr("Lowercase letters, digits, '-' and '_'. You join it "
                                         "automatically and can invite others.");
        text.placeholder = str_from_cstr("e.g. project-ideas");
        text.submit_label = str_from_cstr("Create");
        break;
    case MODAL_INVITE: {
        const DirChannel *channel = app_active_channel(state);
        const char *name = (channel != NULL) ? channel->name : "";
        text.title = ui_frame_format(frame, "Invite to #%s", name);
        text.description = str_from_cstr("Enter the user name of someone registered on this "
                                         "server.");
        text.placeholder = str_from_cstr("user name");
        text.submit_label = str_from_cstr("Invite");
        break;
    }
    case MODAL_NEW_DM:
        text.title = str_from_cstr("New message");
        text.description = str_from_cstr("Start a private conversation. Only the two of you can read it. "
                                         "Your own name opens a space for notes.");
        text.placeholder = str_from_cstr("user name, e.g. alice");
        text.submit_label = str_from_cstr("Open");
        break;
    case MODAL_ADD_EMOTE:
        text.title = str_from_cstr("Add a custom emote");
        text.description = ui_frame_format(
            frame, "Name it (lowercase letters, digits, '_', '+', '-'), then pick a PNG, JPEG, GIF or WebP "
                   "of up to %u MB, still or animated. It is resized to fit %ux%u. Use it as :name: in "
                   "messages.",
            EMOTE_MAX_SOURCE_BYTES / (1024u * 1024u), EMOTE_MAX_SIDE, EMOTE_MAX_SIDE);
        text.placeholder = str_from_cstr("e.g. party_parrot");
        text.submit_label = str_from_cstr("Choose image...");
        break;
    case MODAL_SIGN_IN:
    case MODAL_PROFILE:
        break;
    case MODAL_SEARCH:
        text.title = str_from_cstr("Power Search");
        text.description = str_from_cstr(
            "Local encrypted FTS5 search. Modifiers: from:@user in:#chan after:YYYY-MM-DD "
            "before:YYYY-MM-DD has:file has:link has:reaction is:pinned \"exact phrase\". Tab cycles tabs.");
        text.placeholder = str_from_cstr("from:@alice in:#dev \"exact phrase\"");
        break;
    case MODAL_MEMBERS: {
        const DirChannel *channel = app_active_channel(state);
        text.title = ui_frame_format(frame, "Members of #%s", (channel != NULL) ? channel->name : "");
        text.description = str_from_cstr("Messages here are end-to-end encrypted. When someone leaves or is "
                                         "removed, everyone switches to new keys, so they cannot read what "
                                         "follows. Only the channel's creator can remove people.");
        break;
    }
    case MODAL_CALL_DEVICES:
        text.title = str_from_cstr("Call Devices & Privacy");
        text.description = str_from_cstr("Choose microphone, speaker, and camera, or enable "
                                         "Relay-Only mode to hide your IP address from peers.");
        text.submit_label = str_from_cstr("Done");
        break;
    case MODAL_REMIND:
        text.title = str_from_cstr("Remind me about this");
        text.description = str_from_cstr("Pick a preset or enter a custom time (e.g. 'in 45m', "
                                         "'tomorrow at 9am', '2026-12-10 14:30').");
        text.placeholder = str_from_cstr("custom time, e.g. in 45m");
        text.submit_label = str_from_cstr("Set Reminder");
        break;
    case MODAL_SCHEDULE_CUSTOM:
        text.title = str_from_cstr("Schedule message");
        text.description = str_from_cstr("Enter when to deliver this pre-encrypted message "
                                         "(e.g. 'in 2h', 'tomorrow at 9am', 'YYYY-MM-DD HH:MM').");
        text.placeholder = str_from_cstr("YYYY-MM-DD HH:MM or in 2h");
        text.submit_label = str_from_cstr("Schedule");
        break;
    case MODAL_FORWARD:
        text.title = str_from_cstr("Forward message");
        text.description = str_from_cstr("Choose a channel or DM. The message will be "
                                         "re-encrypted with attribution for the target conversation.");
        break;
    case MODAL_CREATE_SNIPPET:
        text.title = str_from_cstr("Create Snippet");
        text.description = str_from_cstr("Share a syntax-highlighted code or text snippet as an "
                                         "end-to-end encrypted attachment.");
        text.placeholder = str_from_cstr("Snippet title (optional)");
        text.submit_label = str_from_cstr("Post Snippet");
        break;
    case MODAL_TRANSLATE_NOTICE:
        text.title = str_from_cstr("Opt-In Message Translation");
        text.description = str_from_cstr(
            "Privacy notice: Translation is disabled by default. Continuing sends only the "
            "messages you explicitly translate in plaintext from this device to the configured "
            "LibreTranslate-compatible endpoint (never through the Clack hub).");
        text.placeholder = str_from_cstr("http://127.0.0.1:5000/translate");
        text.submit_label = str_from_cstr("Enable & Translate");
        break;
    case MODAL_STATUS:
    case MODAL_DEVICE_LINK:
    case MODAL_CHANNEL_NOTIFY: {
        text.title = str_from_cstr(account_modal_title(state));
        const char *label = account_modal_submit_label(state);
        if (label != NULL) {
            text.submit_label = str_from_cstr(label);
        }
        break;
    }
    case MODAL_CHANNELS:
        text.title = str_from_cstr(channel_modal_title(state));
        break;
    case MODAL_QUICK_SWITCHER:
        text.title = str_from_cstr("Quick Switcher");
        text.description = str_from_cstr("Jump to a channel, DM, or person, or type '>' for commands.");
        text.placeholder = str_from_cstr("Jump to... or >Theme, >Files, >Pop Out, >Shortcuts");
        break;
    case MODAL_SHORTCUTS:
        text.title = str_from_cstr("Keyboard Shortcuts");
        text.description = str_from_cstr("Navigation, search, formatting, and window shortcuts.");
        break;
    case MODAL_FILES_BROWSER:
        text.title = str_from_cstr("Files Browser");
        text.description = str_from_cstr("All shared files indexed locally on this device.");
        text.placeholder = str_from_cstr("Filter files (e.g. in:#dev from:@alice)");
        break;
    case MODAL_ADMIN:
        text.title = str_from_cstr(admin_modal_title(state));
        break;
    case MODAL_REPORT:
        text.title = str_from_cstr(admin_modal_title(state));
        text.submit_label = str_from_cstr("Report");
        break;
    case MODAL_NONE:
        break;
    }
    return text;
}

static void modals_button(const char *id, StrSlice label, bool is_primary) {
    Clay_ElementId eid = Clay_GetElementId(clay_str(str_from_cstr(id)));
    Clay_Color idle = is_primary ? THEME_BUTTON : THEME_BUTTON_QUIET;
    Clay_Color hover = is_primary ? THEME_BUTTON_HOVER : THEME_ROW_HOVER;
    CLAY({
        .id = eid,
        .layout = {.padding = {THEME_PAD_L, THEME_PAD_L, 7, 7}},
        .backgroundColor = Clay_PointerOver(eid) ? hover : idle,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = is_primary ? THEME_TEXT_ON_ACCENT : THEME_TEXT,
        }));
    }
}

static void modals_small(StrSlice text, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_WORDS,
    }));
}

static StrSlice modals_status(const AppState *state, Arena *frame) {
    if (state->modal != MODAL_ADD_EMOTE) {
        return (StrSlice){0};
    }
    switch (state->add_emote_stage) {
    case ADD_EMOTE_CHOOSING:  return str_from_cstr("Choose an image file...");
    case ADD_EMOTE_CHECKING:  return str_from_cstr("Resizing the image...");
    case ADD_EMOTE_UPLOADING: return ui_frame_format(frame, "Uploading :%s:...", state->add_emote_name);
    case ADD_EMOTE_NAMING:    break;
    }
    return (StrSlice){0};
}

static void modals_text_fields(const AppState *state, const ModalText *text, Arena *frame) {
    uint32_t count = app_modal_field_count(state);
    for (uint32_t i = 0; i < count && i < APP_MODAL_MAX_FIELDS; i++) {
        InputFieldIndex index = (InputFieldIndex)(INPUT_FIELD_MODAL + i);
        StrSlice ph = text->placeholder;
        if (state->modal == MODAL_CREATE_SNIPPET && i == 1u) {
            SyntaxLang lang = (state->prod.b != NULL) ? state->prod.b->snippet_lang : SYNTAX_LANG_PLAIN;
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                             .childGap = 8,
                             .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                CLAY_TEXT(CLAY_STRING("Language:"), CLAY_TEXT_CONFIG({
                    .fontId = FONT_ID_SMALL_BOLD,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = THEME_TEXT_DIM,
                }));
                modals_button(MODAL_SNIPPET_LANG_PREV_ID, str_from_cstr("<"), false);
                CLAY_TEXT(clay_str(str_from_cstr(snippet_lang_tag(lang))), CLAY_TEXT_CONFIG({
                    .fontId = FONT_ID_SMALL_BOLD,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = THEME_TEXT,
                }));
                modals_button(MODAL_SNIPPET_LANG_NEXT_ID, str_from_cstr(">"), false);
            }
            ph = str_from_cstr("Paste or type snippet code/text here...");
        } else if (state->modal == MODAL_TRANSLATE_NOTICE && i == 1u) {
            ph = str_from_cstr("Target language code (e.g. en, es, fr, de)");
        }
        input_bar_field(state, &state->modal_inputs[i], ph, i == state->modal_focus, index,
                        app_modal_field_is_secret(state, i), frame);
    }
}

static void modals_remind_presets(void) {
    static const char *const PRESETS[4] = {
        "In 20m",
        "In 1h",
        "In 3h",
        "Tomorrow 9am",
    };
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 6}}) {
        for (uint32_t i = 0; i < 4u; i++) {
            Clay_ElementId eid = CLAY_IDI(MODAL_REMIND_PRESET_ID, i);
            CLAY({
                .id = eid,
                .layout = {.padding = {10, 10, 6, 6}},
                .backgroundColor = Clay_PointerOver(eid) ? THEME_ROW_HOVER : (Clay_Color){0},
                .cornerRadius = CLAY_CORNER_RADIUS(6),
                .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
            }) {
                CLAY_TEXT(clay_str(str_from_cstr(PRESETS[i])), CLAY_TEXT_CONFIG({
                    .fontId = FONT_ID_SMALL_BOLD,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = THEME_TEXT,
                    .wrapMode = CLAY_TEXT_WRAP_NONE,
                }));
            }
        }
    }
}

static void modals_device_section(const char *heading, const char *id_prefix,
                                  const CallDeviceInfo *items, uint32_t count,
                                  uint32_t selected_id) {
    modals_small(str_from_cstr(heading), THEME_TEXT_DIM);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 4}}) {
        uint32_t shown = (count > 5u) ? 5u : count;
        for (uint32_t i = 0; i < shown; i++) {
            bool is_sel = items[i].id == selected_id;
            Clay_ElementId eid = Clay_GetElementIdWithIndex(clay_str(str_from_cstr(id_prefix)), i);
            Clay_Color bg = is_sel ? THEME_ROW_ACTIVE : THEME_INPUT_BG;
            CLAY({
                .id = eid,
                .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                           .padding = {THEME_PAD_M, THEME_PAD_M, 6, 6}},
                .backgroundColor = (Clay_PointerOver(eid) && !is_sel) ? THEME_ROW_HOVER : bg,
                .cornerRadius = CLAY_CORNER_RADIUS(6),
            }) {
                CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}},
                      .clip = {.horizontal = true}}) {
                    CLAY_TEXT(clay_str(str_from_cstr(items[i].name)), CLAY_TEXT_CONFIG({
                        .fontId = is_sel ? FONT_ID_SMALL_BOLD : FONT_ID_SMALL,
                        .fontSize = FONT_SIZE_SMALL,
                        .textColor = is_sel ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
                        .wrapMode = CLAY_TEXT_WRAP_NONE,
                    }));
                }
            }
        }
    }
}

static void modals_call_devices(const AppState *state) {
    uint32_t sel_mic = 0, sel_spk = 0, sel_cam = 0;
    call_engine_selected_devices(state->call.engine, &sel_mic, &sel_spk, &sel_cam);
    modals_device_section("Microphone", MODAL_CALL_MIC_ID, state->call.devices.mics,
                          state->call.devices.mic_count, sel_mic);
    modals_device_section("Speaker", MODAL_CALL_SPEAKER_ID, state->call.devices.speakers,
                          state->call.devices.speaker_count, sel_spk);
    modals_device_section("Camera", MODAL_CALL_CAMERA_ID, state->call.devices.cameras,
                          state->call.devices.camera_count, sel_cam);
    Clay_ElementId relay_id = CLAY_ID(MODAL_CALL_RELAY_ID);
    Clay_Color relay_bg = state->call.relay_only_pref ? THEME_ROW_ACTIVE : THEME_INPUT_BG;
    CLAY({
        .id = relay_id,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                   .padding = {THEME_PAD_M, THEME_PAD_M, 8, 8}},
        .backgroundColor = Clay_PointerOver(relay_id) ? THEME_ROW_HOVER : relay_bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        const char *label = state->call.relay_only_pref
                                ? "[ON] Relay-Only Privacy Mode (IP hidden from peers)"
                                : "[OFF] Relay-Only Privacy Mode (click to hide your IP)";
        CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = state->call.relay_only_pref ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
        }));
    }
}

static void modals_list_row_text(StrSlice text, uint16_t font, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = font,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_NONE,
    }));
}

static void modals_forward_targets(const AppState *state, Arena *frame) {
    CLAY({
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0), .height = CLAY_SIZING_FIT(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 4,
        },
    }) {
        size_t shown = 0;
        for (size_t i = 0; i < state->dir.channel_count && shown < 10u; i++) {
            const DirChannel *ch = &state->dir.channels[i];
            if (ch->id == state->active_channel_id) {
                continue;
            }
            shown++;
            Clay_ElementId eid = CLAY_IDI(MODAL_FORWARD_TARGET_ID, (uint32_t)i);
            bool hovered = Clay_PointerOver(eid);
            StrSlice label = ui_channel_title(state, ch, frame);
            CLAY({
                .id = eid,
                .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                           .padding = {THEME_PAD_M, THEME_PAD_M, 7, 7}},
                .backgroundColor = hovered ? THEME_ROW_ACTIVE : THEME_INPUT_BG,
                .cornerRadius = CLAY_CORNER_RADIUS(6),
            }) {
                modals_list_row_text(label, FONT_ID_SMALL_BOLD,
                                     hovered ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT);
            }
            if (state->prod.b != NULL && state->prod.b->forward_confirm_channel_id == ch->id) {
                key_change_notice_layout(state, ch, KEY_NOTICE_IN_LIST, frame);
                modals_small(str_from_cstr(TR("Choose this channel again to forward anyway.")), THEME_TEXT);
            }
        }
        if (shown == 0) {
            modals_small(str_from_cstr("No other channels or DMs available yet."), THEME_TEXT_DIM);
        }
    }
}

static void modals_search_hit(const AppState *state, uint32_t index, Arena *frame) {
    const AppSearchHit *hit = &state->search.hits[index];
    const DirChannel *channel = dir_find_channel(&state->dir, hit->channel_id);
    bool is_selected = index == state->search.selected;
    Clay_ElementId hit_id = Clay_GetElementIdWithIndex(clay_str(str_from_cstr(MODAL_SEARCH_HIT_ID)), index);
    CLAY({
        .id = hit_id,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                   .padding = {THEME_PAD_M, THEME_PAD_M, 6, 6}},
        .backgroundColor = (is_selected || Clay_PointerOver(hit_id)) ? THEME_ROW_HOVER : THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2},
              .clip = {.horizontal = true}}) {
            StrSlice where = (channel != NULL) ? ui_channel_title(state, channel, frame) : str_from_cstr("(gone)");
            modals_list_row_text(ui_frame_format(frame, "%.*s  -  @%s", (int)where.len, where.ptr, hit->author),
                                 FONT_ID_SMALL_BOLD, THEME_TEXT_DIM);
            modals_list_row_text(str_from_cstr(hit->snippet), FONT_ID_SMALL, THEME_TEXT);
        }
    }
}

#define MODALS_SEARCH_SHOWN 8u

static void modals_quick_switcher_results(const AppState *state, Arena *frame) {
    const QsResults *qs = &state->quick_switcher;
    if (qs->count == 0) {
        modals_small(str_from_cstr("No matching channels, people, or commands."), THEME_TEXT_DIM);
        return;
    }
    uint32_t first = (qs->selected >= MODALS_SEARCH_SHOWN) ? qs->selected + 1u - MODALS_SEARCH_SHOWN : 0u;
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 4}}) {
        for (uint32_t i = first; i < qs->count && i < first + MODALS_SEARCH_SHOWN; i++) {
            const QsItem *it = &qs->items[i];
            bool is_selected = (i == qs->selected);
            Clay_ElementId hit_id = Clay_GetElementIdWithIndex(clay_str(str_from_cstr(MODAL_SEARCH_HIT_ID)), i);
            CLAY({
                .id = hit_id,
                .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                           .padding = {THEME_PAD_M, THEME_PAD_M, 6, 6}},
                .backgroundColor = (is_selected || Clay_PointerOver(hit_id)) ? THEME_ROW_HOVER : THEME_INPUT_BG,
                .cornerRadius = CLAY_CORNER_RADIUS(6),
            }) {
                modals_list_row_text(ui_frame_format(frame, "%s", it->label), FONT_ID_SMALL_BOLD, THEME_TEXT);
                modals_list_row_text(ui_frame_format(frame, "%s", it->detail), FONT_ID_SMALL, THEME_TEXT_DIM);
            }
        }
    }
}

static void modals_shortcuts_body(void) {
    static const char *const k_rows[] = {
        "Cmd/Ctrl + K        Quick Switcher & Command Palette (>commands)",
        "Cmd/Ctrl + F        Power Search (from:, in:, before:, after:, has:, is:pinned)",
        "Cmd/Ctrl + [ / ]    Navigate Back / Forward (also Mouse X1 / X2)",
        "Cmd/Ctrl + /        Show this Keyboard Shortcuts sheet",
        "Cmd/Ctrl + V        Paste text or clipboard image directly into composer",
        "Cmd/Ctrl + N / O    New Channel / Attach Files (up to 10 + caption)",
        "Cmd/Ctrl + E / ,    Emoji Picker / Settings & Themes",
        "Cmd/Ctrl + +/-/0    Zoom In / Out / Reset",
    };
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 4}}) {
        for (size_t i = 0; i < sizeof(k_rows) / sizeof(k_rows[0]); i++) {
            modals_small(str_from_cstr(k_rows[i]), THEME_TEXT);
        }
    }
}

static void modals_search_results(const AppState *state, Arena *frame) {
    const AppSearch *search = &state->search;
    static const char *const k_tabs[4] = {"Messages", "Files", "Channels", "People"};
    const char *sort_lbl = (search->sort == APP_SEARCH_SORT_RELEVANCE) ? "Relevance" : "Recent";
    if (state->modal == MODAL_SEARCH) {
        modals_small(ui_frame_format(frame, "Tab: [%s]  |  Sort: %s%s",
                                     k_tabs[(int)search->tab % 4], sort_lbl,
                                     search->backfill_active ? "  |  Indexing history..." : ""),
                     THEME_TEXT_DIM);
    }
    if (search->is_pending && search->hit_count == 0) {
        modals_small(str_from_cstr("Searching..."), THEME_TEXT_DIM);
    } else if (search->has_failed) {
        modals_small(str_from_cstr("Search failed."), THEME_STATUS_ERROR);
    } else if (search->hit_count == 0 && search->last_query_len > 0) {
        modals_small(str_from_cstr("No messages found."), THEME_TEXT_DIM);
    }
    uint32_t first = (search->selected >= MODALS_SEARCH_SHOWN) ? search->selected + 1u - MODALS_SEARCH_SHOWN : 0u;
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 4}}) {
        for (uint32_t i = first; i < search->hit_count && i < first + MODALS_SEARCH_SHOWN; i++) {
            modals_search_hit(state, i, frame);
        }
    }
}

static void modals_member_row(const AppState *state, uint64_t user_id, uint32_t position, Arena *frame) {
    const DirUser *user = dir_find_user(&state->dir, user_id);
    bool is_self = user_id == state->self_user_id;
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = THEME_PAD_S,
                     .padding = {THEME_PAD_M, THEME_PAD_S, 4, 4},
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
          .backgroundColor = THEME_INPUT_BG,
          .cornerRadius = CLAY_CORNER_RADIUS(6)}) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}},
              .clip = {.horizontal = true}}) {
            const char *suffix = is_self ? "  (you)" : "";
            StrSlice label = str_from_cstr("unknown user");
            if (user != NULL && user->display_name[0] != '\0') {
                label = ui_frame_format(frame, "%s  @%s%s", user->display_name, user->name, suffix);
            } else if (user != NULL) {
                label = ui_frame_format(frame, "@%s%s", user->name, suffix);
            }
            modals_list_row_text(label, FONT_ID_SMALL, THEME_TEXT);
        }
        if (!is_self) {
            Clay_ElementId rm_id = Clay_GetElementIdWithIndex(clay_str(str_from_cstr(MODAL_MEMBER_REMOVE_ID)), position);
            CLAY({
                .id = rm_id,
                .layout = {.padding = {THEME_PAD_S, THEME_PAD_S, 3, 3}},
                .backgroundColor = Clay_PointerOver(rm_id) ? THEME_ROW_HOVER : (Clay_Color){0},
                .cornerRadius = CLAY_CORNER_RADIUS(5),
            }) {
                modals_list_row_text(str_from_cstr("Remove"), FONT_ID_SMALL_BOLD, THEME_TEXT);
            }
        }
    }
}

#define MODALS_MEMBERS_SHOWN 12u

static void modals_members(const AppState *state, Arena *frame) {
    const DirChannel *channel = app_active_channel(state);
    if (channel == NULL) {
        return;
    }
    size_t first = 0;
    size_t count = dir_channel_members(&state->dir, channel->id, &first);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 4}}) {
        for (size_t i = 0; i < count && i < MODALS_MEMBERS_SHOWN; i++) {
            modals_member_row(state, state->dir.members[first + i].user_id, (uint32_t)i, frame);
        }
    }
    if (count > MODALS_MEMBERS_SHOWN) {
        modals_small(ui_frame_format(frame, "and %zu more", count - MODALS_MEMBERS_SHOWN), THEME_TEXT_DIM);
    }
}

static void modals_buttons(const AppState *state, const ModalText *text, bool is_busy) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = THEME_PAD_S}}) {
        if (state->modal == MODAL_PROFILE) {
            modals_button(MODAL_SIGN_OUT_ID, str_from_cstr("Sign out"), false);
        }
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
        const DirChannel *channel = app_active_channel(state);
        bool can_leave = channel != NULL && channel->dm_peer_id == 0 && strcmp(channel->name, "general") != 0;
        if (state->modal == MODAL_MEMBERS && can_leave) {
            modals_button(MODAL_LEAVE_ID, str_from_cstr("Leave channel"), false);
        }
        bool has_submit = text->submit_label.len > 0;
        if (state->modal == MODAL_CALL_DEVICES || state->modal == MODAL_SEARCH ||
            state->modal == MODAL_MEMBERS || state->modal == MODAL_FORWARD || !has_submit) {
            modals_button(MODAL_CANCEL_ID, str_from_cstr(TR("Close")), true);
        } else {
            modals_button(MODAL_CANCEL_ID, str_from_cstr(TR("Cancel")), false);
            modals_button(MODAL_SUBMIT_ID, text->submit_label, !is_busy);
        }
    }
}

static void modals_header(StrSlice title, Arena *frame) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = THEME_PAD_S,
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
            CLAY_TEXT(clay_str(title), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_BOLD,
                .fontSize = FONT_SIZE_BODY,
                .textColor = THEME_TEXT,
                .wrapMode = CLAY_TEXT_WRAP_WORDS,
            }));
        }
        IconTool close_tool = {.icon = UI_ICON_CLOSE, .tooltip = str_from_cstr(TR("Close"))};
        icon_tool(CLAY_ID(MODAL_CLOSE_ID), &close_tool, frame);
    }
}

static bool modals_is_account(ModalKind kind) {
    return kind == MODAL_STATUS || kind == MODAL_DEVICE_LINK ||
           kind == MODAL_CHANNEL_NOTIFY;
}

static void modals_panel(const AppState *state, const ModalText *text, Arena *frame) {
    CLAY({
        .id = CLAY_ID(MODAL_PANEL_ID),
        .layout = {
            .sizing = {.width = CLAY_SIZING_FIXED((state->modal == MODAL_ADMIN) ? ADMIN_PANEL_WIDTH
                                                                                : THEME_MODAL_WIDTH)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_L, THEME_PAD_M, THEME_PAD_M, THEME_PAD_L},
            .childGap = THEME_PAD_M,
        },
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        modals_header(text->title, frame);
        if (text->description.len > 0) {
            if (text->description.len > 0) {
            modals_small(text->description, THEME_TEXT_DIM);
        }
        }
        if (state->modal == MODAL_CALL_DEVICES) {
            modals_call_devices(state);
        } else if (state->modal == MODAL_REMIND) {
            modals_remind_presets();
        }
        if (modals_is_account(state->modal)) {
            account_modal_body(state, frame);
        } else if (state->modal == MODAL_CHANNELS) {
            channel_modal_body(state, frame);
        } else if (state->modal == MODAL_ADMIN) {
            admin_modal_body(state, frame);
        } else if (state->modal == MODAL_REPORT) {
            report_modal_body(state, frame);
        } else {
            modals_text_fields(state, text, frame);
        }
        if (state->modal == MODAL_SEARCH || state->modal == MODAL_FILES_BROWSER) {
            modals_search_results(state, frame);
        } else if (state->modal == MODAL_QUICK_SWITCHER) {
            modals_quick_switcher_results(state, frame);
        } else if (state->modal == MODAL_SHORTCUTS) {
            modals_shortcuts_body();
        } else if (state->modal == MODAL_MEMBERS) {
            modals_members(state, frame);
        } else if (state->modal == MODAL_FORWARD) {
            modals_forward_targets(state, frame);
        }
        StrSlice status = modals_status(state, frame);
        if (status.len > 0) {
            modals_small(status, THEME_TEXT_DIM);
        } else if (state->modal_error[0] != '\0') {
            modals_small(str_from_cstr(state->modal_error), THEME_STATUS_ERROR);
        }
        modals_buttons(state, text, status.len > 0);
    }
}

void modals_layout(const AppState *state, Arena *frame) {
    if (state->modal == MODAL_NONE || state->modal == MODAL_SIGN_IN) {
        return;
    }
    ModalText text = modals_text(state, frame);
    CLAY({
        .id = CLAY_ID(MODAL_BACKDROP_ID),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
            .childGap = THEME_PAD_L,
        },
        .backgroundColor = THEME_BACKDROP,
        .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .zIndex = 10},
    }) {
        if (state->modal == MODAL_PROFILE) {
            settings_modal_panel(state, frame);
        } else {
            modals_panel(state, &text, frame);
        }
    }
}
