// User preferences, VS Code theme presets, and custom JSONC theme import (Part 11).

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "ui/app.h"
#include "ui/theme_json.h"

static bool app_prefs_has_json_ext(const char *name) {
    size_t len = strlen(name);
    if (len <= 5u) {
        return false;
    }
    const char *ext = name + len - 5u;
    return (ext[0] == '.') && (ext[1] == 'j' || ext[1] == 'J') && (ext[2] == 's' || ext[2] == 'S') &&
           (ext[3] == 'o' || ext[3] == 'O') && (ext[4] == 'n' || ext[4] == 'N');
}

// Extracts the filename stem (without directory or .json suffix) as a fallback id.
static StrSlice app_prefs_file_stem(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *bslash = strrchr(path, '\\');
    const char *base = path;
    if (slash != NULL && slash + 1 > base) {
        base = slash + 1;
    }
    if (bslash != NULL && bslash + 1 > base) {
        base = bslash + 1;
    }
    size_t len = strlen(base);
    if (len > 5u && app_prefs_has_json_ext(base)) {
        len -= 5u;
    }
    return str_make(base, len);
}

static SDL_EnumerationResult SDLCALL app_prefs_enum_theme(void *userdata, const char *dirname,
                                                          const char *fname) {
    AppState *state = userdata;
    if (state->custom_theme_count >= UI_THEME_MAX_CUSTOM) {
        return SDL_ENUM_SUCCESS;
    }
    if (fname == NULL || fname[0] == '.' || !app_prefs_has_json_ext(fname)) {
        return SDL_ENUM_CONTINUE;
    }
    char full_path[APP_MAX_PATH_BYTES];
    int n = snprintf(full_path, sizeof(full_path), "%s%s", dirname, fname);
    if (n <= 0 || (size_t)n >= sizeof(full_path)) {
        return SDL_ENUM_CONTINUE;
    }
    UiTheme loaded = {0};
    if (theme_json_load_file(full_path, app_prefs_file_stem(fname), &loaded) == ERR_OK) {
        state->custom_themes[state->custom_theme_count++] = loaded;
    }
    return SDL_ENUM_CONTINUE;
}

static void app_prefs_scan_custom_themes(AppState *state) {
    state->custom_theme_count = 0;
    if (state->themes_dir[0] == '\0') {
        return;
    }
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(state->themes_dir, &info) || info.type != SDL_PATHTYPE_DIRECTORY) {
        return;
    }
    SDL_EnumerateDirectory(state->themes_dir, app_prefs_enum_theme, state);
}

static void app_prefs_apply_theme_by_id(AppState *state, StrSlice id) {
    if (ui_theme_select_preset(id)) {
        return;
    }
    // Check custom themes by "custom:<id>" or bare "<id>".
    StrSlice bare = id;
    if (bare.len > 7u && memcmp(bare.ptr, "custom:", 7u) == 0) {
        bare = str_make(bare.ptr + 7u, bare.len - 7u);
    }
    for (size_t i = 0; i < state->custom_theme_count; i++) {
        if (str_equals(bare, str_from_cstr(state->custom_themes[i].id))) {
            ui_theme_set_active(&state->custom_themes[i]);
            return;
        }
    }
    ui_theme_select_preset(str_from_cstr("dark-plus"));
}

static void app_prefs_save_disk(const AppState *state) {
    if (state->prefs_path[0] == '\0') {
        return;
    }
    ErrCode err = ui_prefs_save(state->prefs_path, &state->prefs);
    if (err != ERR_OK) {
        LOG_WARN("could not save preferences to %s: %s", state->prefs_path, err_str(err));
    }
}

void app_prefs_init(AppState *state) {
    ui_prefs_defaults(&state->prefs);
    state->theme_import_error[0] = '\0';
    state->custom_theme_count = 0;

    if (state->config.data_dir[0] != '\0') {
        int n = snprintf(state->prefs_path, sizeof(state->prefs_path), "%sprefs.json",
                         state->config.data_dir);
        if (n <= 0 || (size_t)n >= sizeof(state->prefs_path)) {
            state->prefs_path[0] = '\0';
        }
        n = snprintf(state->themes_dir, sizeof(state->themes_dir), "%sthemes/",
                     state->config.data_dir);
        if (n <= 0 || (size_t)n >= sizeof(state->themes_dir)) {
            state->themes_dir[0] = '\0';
        }
    }
    app_prefs_scan_custom_themes(state);
    if (state->prefs_path[0] != '\0') {
        UiPrefs loaded = {0};
        if (ui_prefs_load(state->prefs_path, &loaded) == ERR_OK) {
            state->prefs = loaded;
        }
    }
    app_prefs_apply_theme_by_id(state, str_from_cstr(state->prefs.theme_id));
}

void app_prefs_select_preset(AppState *state, size_t preset_index) {
    const UiTheme *preset = ui_theme_preset_at(preset_index);
    if (preset == NULL) {
        return;
    }
    ui_theme_set_active(preset);
    snprintf(state->prefs.theme_id, sizeof(state->prefs.theme_id), "%s", preset->id);
    state->theme_import_error[0] = '\0';
    app_prefs_save_disk(state);
    state->needs_redraw = true;
}

// Saves "custom:<id>"; a long id that would not fit with the prefix is saved
// bare, which the loader also accepts, instead of a truncated id that would
// match nothing.
static void app_prefs_set_custom_id(AppState *state, const char *id) {
    char *out = state->prefs.theme_id;
    size_t cap = sizeof(state->prefs.theme_id);
    int written = snprintf(out, cap, "custom:%s", id);
    if (written < 0 || (size_t)written >= cap) {
        int bare = snprintf(out, cap, "%s", id);
        if (bare < 0 || (size_t)bare >= cap) {
            out[0] = '\0';
        }
    }
}

void app_prefs_select_custom(AppState *state, size_t custom_index) {
    if (custom_index >= state->custom_theme_count) {
        return;
    }
    const UiTheme *theme = &state->custom_themes[custom_index];
    ui_theme_set_active(theme);
    app_prefs_set_custom_id(state, theme->id);
    state->theme_import_error[0] = '\0';
    app_prefs_save_disk(state);
    state->needs_redraw = true;
}

static ErrCode app_prefs_copy_theme_file(const char *src_path, const char *dst_path) {
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(src_path, &info) || info.type != SDL_PATHTYPE_FILE ||
        info.size <= 0 || (uint64_t)info.size > THEME_JSON_MAX_BYTES) {
        return ERR_FRAME_TOO_LARGE;
    }
    size_t size = (size_t)info.size;
    char *buf = malloc(size);
    if (buf == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = ERR_IO;
    SDL_IOStream *in = SDL_IOFromFile(src_path, "rb");
    if (in != NULL) {
        size_t got = SDL_ReadIO(in, buf, size);
        SDL_CloseIO(in);
        if (got == size) {
            SDL_IOStream *out = SDL_IOFromFile(dst_path, "wb");
            if (out != NULL) {
                size_t wrote = SDL_WriteIO(out, buf, size);
                bool closed = SDL_CloseIO(out);
                if (wrote == size && closed) {
                    err = ERR_OK;
                }
            }
        }
    }
    free(buf);
    buf = NULL;
    return err;
}

void app_prefs_import_theme_file(AppState *state, const char *path) {
    if (path == NULL || path[0] == '\0') {
        return;
    }
    UiTheme imported = {0};
    ErrCode err = theme_json_load_file(path, app_prefs_file_stem(path), &imported);
    if (err != ERR_OK) {
        snprintf(state->theme_import_error, sizeof(state->theme_import_error),
                 "Could not import theme JSON (%s). Needs a VS Code color theme <= 512 KB.",
                 err_str(err));
        state->needs_redraw = true;
        return;
    }
    // Persist the validated JSON into <data-dir>/themes/<safe_id>.json.
    if (state->themes_dir[0] != '\0') {
        SDL_CreateDirectory(state->themes_dir);
        char dst[APP_MAX_PATH_BYTES];
        int n = snprintf(dst, sizeof(dst), "%s%s.json", state->themes_dir, imported.id);
        if (n > 0 && (size_t)n < sizeof(dst)) {
            app_prefs_copy_theme_file(path, dst);
        }
    }
    // Replace existing custom slot with same id, or append if space remains.
    size_t slot = state->custom_theme_count;
    for (size_t i = 0; i < state->custom_theme_count; i++) {
        if (strcmp(state->custom_themes[i].id, imported.id) == 0) {
            slot = i;
            break;
        }
    }
    if (slot < UI_THEME_MAX_CUSTOM) {
        state->custom_themes[slot] = imported;
        if (slot == state->custom_theme_count) {
            state->custom_theme_count++;
        }
    }
    ui_theme_set_active(&imported);
    app_prefs_set_custom_id(state, imported.id);
    state->theme_import_error[0] = '\0';
    app_prefs_save_disk(state);
    app_notice(state, "Imported VS Code theme \"%s\".", imported.name);
    state->needs_redraw = true;
}

void app_prefs_set_zoom(AppState *state, uint32_t zoom_pct) {
    uint32_t clamped = ui_prefs_clamp_zoom(zoom_pct);
    if (clamped == state->prefs.zoom_pct) {
        return;
    }
    state->prefs.zoom_pct = clamped;
    mw_invalidate_heights(&state->window);
    app_prefs_save_disk(state);
    state->needs_redraw = true;
}

void app_prefs_step_zoom(AppState *state, int32_t delta_pct) {
    int32_t next = (int32_t)state->prefs.zoom_pct + delta_pct;
    if (next < (int32_t)UI_ZOOM_MIN_PCT) {
        next = (int32_t)UI_ZOOM_MIN_PCT;
    }
    if (next > (int32_t)UI_ZOOM_MAX_PCT) {
        next = (int32_t)UI_ZOOM_MAX_PCT;
    }
    app_prefs_set_zoom(state, (uint32_t)next);
}

void app_prefs_set_density(AppState *state, UiDensity density) {
    if (state->prefs.density == density) {
        return;
    }
    state->prefs.density = density;
    mw_invalidate_heights(&state->window);
    app_prefs_save_disk(state);
    state->needs_redraw = true;
}

void app_prefs_toggle_reduced_motion(AppState *state) {
    state->prefs.reduced_motion = !state->prefs.reduced_motion;
    app_prefs_save_disk(state);
    state->needs_redraw = true;
}

// Part 14A: turning receipts on shares our cursor from the next read on;
// turning them off stops sharing at once (the hub keeps our cursor private
// from then on) and hides other people's.
// Part 22: app_polish.c changes the update and language fields itself.
void app_prefs_save(const AppState *state) {
    app_prefs_save_disk(state);
}

void app_prefs_toggle_read_receipts(AppState *state) {
    state->prefs.read_receipts = !state->prefs.read_receipts;
    mw_invalidate_heights(&state->window);
    app_prefs_save_disk(state);
    if (state->active_channel_id != 0) {
        app_prod_queue_cursor(state, state->active_channel_id);
    }
    state->needs_redraw = true;
}

void app_prefs_toggle_link_unfurling(AppState *state) {
    state->prefs.link_unfurling = !state->prefs.link_unfurling;
    mw_invalidate_heights(&state->window);
    app_prefs_save_disk(state);
    state->needs_redraw = true;
}

void app_prefs_toggle_translate(AppState *state) {
    state->prefs.translate_enabled = !state->prefs.translate_enabled;
    app_prefs_save_disk(state);
    state->needs_redraw = true;
}

void app_prefs_set_translate_config(AppState *state, StrSlice url, StrSlice lang, bool consented) {
    if (url.len > 0 && url.len < sizeof(state->prefs.translate_url)) {
        memcpy(state->prefs.translate_url, url.ptr, url.len);
        state->prefs.translate_url[url.len] = '\0';
    }
    if (lang.len > 0 && lang.len < sizeof(state->prefs.translate_lang)) {
        memcpy(state->prefs.translate_lang, lang.ptr, lang.len);
        state->prefs.translate_lang[lang.len] = '\0';
    }
    if (consented) {
        state->prefs.translate_consented = true;
        state->prefs.translate_enabled = true;
    }
    app_prefs_save_disk(state);
    state->needs_redraw = true;
}

// ===========================================================================
// Part 15: notification preferences
// ===========================================================================

void app_prefs_toggle_notify(AppState *state, AppNotifyToggle which) {
    switch (which) {
    case APP_NOTIFY_TOGGLE_DESKTOP:  state->prefs.notify_desktop = !state->prefs.notify_desktop; break;
    case APP_NOTIFY_TOGGLE_SOUNDS:   state->prefs.notify_sounds = !state->prefs.notify_sounds; break;
    case APP_NOTIFY_TOGGLE_BADGE:    state->prefs.notify_badge = !state->prefs.notify_badge; break;
    case APP_NOTIFY_TOGGLE_PREVIEWS: state->prefs.notify_previews = !state->prefs.notify_previews; break;
    case APP_NOTIFY_TOGGLE_QUIET:    state->prefs.quiet_hours = !state->prefs.quiet_hours; break;
    }
    app_prefs_save_disk(state);
    state->needs_redraw = true;
}

bool app_prefs_set_quiet_hours(AppState *state, StrSlice start, StrSlice end) {
    uint16_t start_min = 0;
    uint16_t end_min = 0;
    if (!dnd_parse_time(start, &start_min) || !dnd_parse_time(end, &end_min)) {
        return false;
    }
    state->prefs.quiet_start_min = start_min;
    state->prefs.quiet_end_min = end_min;
    app_prefs_save_disk(state);
    state->needs_redraw = true;
    return true;
}

bool app_prefs_set_keywords(AppState *state, StrSlice csv) {
    KeywordList parsed = {0};
    if (csv.len >= sizeof(state->prefs.notify_keywords) || !keyword_list_parse(csv, &parsed)) {
        return false;
    }
    memcpy(state->prefs.notify_keywords, csv.ptr, csv.len);
    state->prefs.notify_keywords[csv.len] = '\0';
    state->notify.keywords = parsed;
    app_prefs_save_disk(state);
    state->needs_redraw = true;
    return true;
}

void app_prefs_cycle_idle_minutes(AppState *state) {
    static const uint32_t CHOICES[] = {5u, 10u, 15u, 30u, 60u, 0u};
    size_t count = sizeof(CHOICES) / sizeof(CHOICES[0]);
    size_t next = 0;
    for (size_t i = 0; i < count; i++) {
        if (CHOICES[i] == state->prefs.idle_minutes) {
            next = (i + 1u) % count;
        }
    }
    state->prefs.idle_minutes = CHOICES[next];
    app_prefs_save_disk(state);
    state->needs_redraw = true;
}

void app_prefs_set_dnd_until(AppState *state, uint32_t until_s) {
    state->prefs.dnd_until_s = until_s;
    app_prefs_save_disk(state);
    state->needs_redraw = true;
}
