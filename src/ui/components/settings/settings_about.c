#include "ui/components/settings/settings_internal.h"

#include <string.h>

#include "core/i18n.h"
#include "ui/render/view.h"

static void settings_polish_action(PolishAction action, uint32_t param, UiIconKind icon,
                                   const char *label, Arena *frame) {
    Clay_ElementId eid = Clay_GetElementIdWithIndex(CLAY_STRING(POLISH_ACTION_ID),
                                                    polish_action_index(action, param));
    settings_action_id(eid, icon, str_from_cstr(label), frame);
}

static void settings_language_section(const AppState *state) {
    const AppPolish *p = state->polish;
    settings_heading(TR("Language"));
    settings_small(str_from_cstr(TR("Untranslated text stays in English. Right-to-left languages mirror the "
                                    "layout.")),
                   THEME_TEXT_DIM);
    const char *current = state->prefs.language;
    CLAY({.layout = {.childGap = 8, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
        CLAY({.layout = {.childGap = 8}}) {
            settings_choice_button(POLISH_ACTION_ID, polish_action_index(POLISH_ACT_LANGUAGE_SET, 0),
                                   TR("System default"), current[0] == '\0');
            settings_choice_button(POLISH_ACTION_ID, polish_action_index(POLISH_ACT_LANGUAGE_SET, 1), "English",
                                   strcmp(current, "en") == 0);
        }
        uint32_t count = (p != NULL) ? p->locale_count : 0u;
        for (uint32_t row = 0; row < count; row += 4u) {
            CLAY({.layout = {.childGap = 8}}) {
                for (uint32_t i = row; i < count && i < row + 4u; i++) {
                    settings_choice_button(POLISH_ACTION_ID, polish_action_index(POLISH_ACT_LANGUAGE_SET, i + 2u),
                                           p->locales[i].name, strcmp(current, p->locales[i].tag) == 0);
                }
            }
        }
    }
}

static StrSlice settings_update_status(const AppPolish *p, Arena *frame) {
    switch (p->update_stage) {
    case POLISH_UPDATE_IDLE:        return str_from_cstr(TR("Not checked yet."));
    case POLISH_UPDATE_NO_KEY:
        return str_from_cstr(TR("This build has no pinned release key, so it cannot verify updates. "
                                "Install official releases from the project page."));
    case POLISH_UPDATE_CHECKING:    return str_from_cstr(TR("Checking..."));
    case POLISH_UPDATE_CURRENT:     return str_from_cstr(TR("Clack is up to date."));
    case POLISH_UPDATE_AVAILABLE:   return ui_frame_format(frame, TR("Version %s is available."), p->update_version);
    case POLISH_UPDATE_EXTERNAL:
        return ui_frame_format(frame, TR("Version %s is available from your package manager."), p->update_version);
    case POLISH_UPDATE_DOWNLOADING: return str_from_cstr(TR("Downloading and verifying..."));
    case POLISH_UPDATE_READY:
        return ui_frame_format(frame, TR("Version %s is downloaded and verified."), p->update_version);
    case POLISH_UPDATE_REFUSED:
        return str_from_cstr(TR("The update was refused: its signature, version or checksum did not verify."));
    case POLISH_UPDATE_FAILED:
        return ui_frame_format(frame, TR("Could not check for updates (%s)."), err_str(p->update_err));
    }
    return str_from_cstr("");
}

static void settings_updates_section(const AppState *state, Arena *frame) {
    const AppPolish *p = state->polish;
    if (p == NULL) {
        return;
    }
    settings_heading(TR("Updates"));
    bool is_on = state->prefs.update_checks;
    settings_choice_button(POLISH_ACTION_ID, polish_action_index(POLISH_ACT_UPDATE_TOGGLE, 0),
                           is_on ? TR("[ON] Check for updates once a day") : TR("[OFF] Check for updates once a day"),
                           is_on);
    settings_small(str_from_cstr(TR("Checks contact the release page (or your organization's mirror), which sees "
                                    "your IP address. Every update is Ed25519-signed and checked before it is "
                                    "saved.")),
                   THEME_TEXT_DIM);
    settings_small(settings_update_status(p, frame), THEME_TEXT);
    if (p->update_notes[0] != '\0' &&
        (p->update_stage == POLISH_UPDATE_AVAILABLE || p->update_stage == POLISH_UPDATE_READY)) {
        settings_small(str_from_cstr(p->update_notes), THEME_TEXT_DIM);
    }
    CLAY({.layout = {.childGap = 8}}) {
        if (p->update_stage != POLISH_UPDATE_NO_KEY && p->update_stage != POLISH_UPDATE_CHECKING &&
            p->update_stage != POLISH_UPDATE_DOWNLOADING) {
            settings_polish_action(POLISH_ACT_UPDATE_CHECK, 0, UI_ICON_SEARCH, TR("Check now"), frame);
        }
        if (p->update_stage == POLISH_UPDATE_AVAILABLE) {
            settings_polish_action(POLISH_ACT_UPDATE_DOWNLOAD, 0, UI_ICON_FORWARD, TR("Download"), frame);
        }
        if (p->update_stage == POLISH_UPDATE_READY) {
            settings_polish_action(POLISH_ACT_UPDATE_OPEN, 0, UI_ICON_EXPAND, TR("Open installer"), frame);
        }
    }
    if (p->update_cfg.is_mirror) {
        settings_small(ui_frame_format(frame, TR("Mirror: %s"), p->update_cfg.manifest_url), THEME_TEXT_DIM);
    }
}

void settings_tab_about(const AppState *state, Arena *frame) {
    settings_heading("Clack");
    settings_small(ui_frame_format(frame, TR("Version %s (%s)"), CLACK_VERSION_STRING, updater_platform()),
                   THEME_TEXT_DIM);
    settings_language_section(state);
    settings_updates_section(state, frame);
}
