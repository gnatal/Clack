// Part 22: the app side of the signed auto-updater and of UI languages.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "ui/app.h"
#include "ui/app_internal.h"

// One automatic check a day for the whole process, however many
// workspaces have update checks on (main thread only).
static uint64_t g_last_auto_check_ms;

// ===========================================================================
// Languages
// ===========================================================================

static bool polish_try_locales_dir(AppPolish *p, const char *dir) {
    char probe[UPDATER_PATH_MAX];
    int n = snprintf(probe, sizeof(probe), "%sen.json", dir);
    if (n <= 0 || (size_t)n >= sizeof(probe) || !SDL_GetPathInfo(probe, NULL)) {
        return false;
    }
    snprintf(p->locales_dir, sizeof(p->locales_dir), "%s", dir);
    return true;
}

// Installed layouts first; the source tree last, for development builds.
static void polish_find_locales_dir(AppPolish *p) {
    const char *base = SDL_GetBasePath();  // Ends with a separator.
    if (base != NULL) {
        static const char *const SUFFIXES[] = {"locales/", "../Resources/locales/", "../share/clack/locales/"};
        for (size_t i = 0; i < sizeof(SUFFIXES) / sizeof(SUFFIXES[0]); i++) {
            char dir[UPDATER_PATH_MAX];
            int n = snprintf(dir, sizeof(dir), "%s%s", base, SUFFIXES[i]);
            if (n > 0 && (size_t)n < sizeof(dir) && polish_try_locales_dir(p, dir)) {
                return;
            }
        }
    }
#ifdef CLACK_SOURCE_LOCALES_DIR
    (void)polish_try_locales_dir(p, CLACK_SOURCE_LOCALES_DIR "/");
#endif
}

static ErrCode polish_load_catalog(const AppPolish *p, const char *tag, I18nCatalog **out) {
    char path[UPDATER_PATH_MAX];
    int n = snprintf(path, sizeof(path), "%s%s.json", p->locales_dir, tag);
    SDL_PathInfo info;
    if (p->locales_dir[0] == '\0' || !i18n_lang_is_valid(str_from_cstr(tag)) || n <= 0 ||
        (size_t)n >= sizeof(path) || !SDL_GetPathInfo(path, &info) || info.type != SDL_PATHTYPE_FILE) {
        return ERR_NOT_FOUND;
    }
    if (info.size == 0 || info.size > I18N_MAX_FILE_BYTES) {
        return ERR_TOO_LARGE;  // Checked before reading it into memory.
    }
    size_t len = 0;
    void *data = SDL_LoadFile(path, &len);
    if (data == NULL) {
        return ERR_IO;
    }
    ErrCode err = i18n_catalog_parse(str_make(data, len), out);
    SDL_free(data);
    return err;
}

// Fills p->locales from the folder's *.json (en.json is the msgid list).
static void polish_scan_locales(AppPolish *p) {
    int count = 0;
    char **names = (p->locales_dir[0] != '\0') ? SDL_GlobDirectory(p->locales_dir, "*.json", 0, &count) : NULL;
    for (int i = 0; names != NULL && i < count && p->locale_count < POLISH_MAX_LOCALES; i++) {
        size_t len = strlen(names[i]);
        if (len <= 5u || len - 5u >= I18N_LANG_MAX || strcmp(names[i], "en.json") == 0) {
            continue;
        }
        char tag[I18N_LANG_MAX];
        memcpy(tag, names[i], len - 5u);
        tag[len - 5u] = '\0';
        I18nCatalog *cat = NULL;
        if (polish_load_catalog(p, tag, &cat) != ERR_OK) {
            LOG_WARN("ignoring locale %s: it does not parse", tag);
            continue;
        }
        PolishLocale *loc = &p->locales[p->locale_count++];
        snprintf(loc->tag, sizeof(loc->tag), "%s", tag);
        snprintf(loc->name, sizeof(loc->name), "%s", i18n_catalog_name(cat));
        i18n_catalog_destroy(&cat);
    }
    SDL_free(names);
}

// "pt-BR" from SDL's preferred locales, falling back to "pt".
static const PolishLocale *polish_system_locale(const AppPolish *p) {
    int count = 0;
    SDL_Locale **prefs = SDL_GetPreferredLocales(&count);
    const PolishLocale *found = NULL;
    for (int i = 0; prefs != NULL && i < count && found == NULL; i++) {
        char full[I18N_LANG_MAX] = {0};
        const char *country = prefs[i]->country;
        snprintf(full, sizeof(full), "%s%s%s", prefs[i]->language, (country != NULL) ? "-" : "",
                 (country != NULL) ? country : "");
        for (uint32_t pass = 0; pass < 2u && found == NULL; pass++) {
            const char *want = (pass == 0) ? full : prefs[i]->language;
            for (uint32_t j = 0; j < p->locale_count; j++) {
                if (strcmp(p->locales[j].tag, want) == 0) {
                    found = &p->locales[j];
                    break;
                }
            }
        }
    }
    SDL_free(prefs);
    return found;
}

static void polish_apply_language(AppState *state) {
    AppPolish *p = state->polish;
    const char *tag = state->prefs.language;
    if (tag[0] == '\0') {
        const PolishLocale *sys = polish_system_locale(p);
        tag = (sys != NULL) ? sys->tag : "en";
    }
    I18nCatalog *cat = NULL;
    if (strcmp(tag, "en") != 0 && polish_load_catalog(p, tag, &cat) != ERR_OK) {
        LOG_WARN("language %s unavailable; using English", tag);
    }
    i18n_set_active(cat);  // NULL = English.
    mw_invalidate_heights(&state->window);
    mw_invalidate_heights(&state->thread.window);
    state->needs_redraw = true;
}

// ===========================================================================
// Updates
// ===========================================================================

static void polish_start_check(AppState *state) {
    AppPolish *p = state->polish;
    if (p->update_cfg.key_count == 0) {
        p->update_stage = POLISH_UPDATE_NO_KEY;
        return;
    }
    if (p->updater == NULL &&
        updater_worker_start(&p->update_cfg, state->wake_fn, state->wake_userdata, &p->updater) != ERR_OK) {
        p->update_stage = POLISH_UPDATE_FAILED;
        return;
    }
    if (updater_worker_check(p->updater)) {
        p->update_stage = POLISH_UPDATE_CHECKING;
        g_last_auto_check_ms = SDL_GetTicks();
    }
}

static void polish_on_check(AppPolish *p, const UpdaterResult *res) {
    p->update_err = res->status;
    if (res->status == ERR_CRYPTO || res->status == ERR_MALFORMED_PACKET || res->status == ERR_TOO_LARGE) {
        p->update_stage = POLISH_UPDATE_REFUSED;
        LOG_WARN("update manifest refused: %s", err_str(res->status));
        return;
    }
    if (res->status != ERR_OK) {
        p->update_stage = POLISH_UPDATE_FAILED;
        return;
    }
    const UpdateManifest *m = &res->check.manifest;
    snprintf(p->update_version, sizeof(p->update_version), "%u.%u.%u", m->version.major, m->version.minor,
             m->version.patch);
    snprintf(p->update_notes, sizeof(p->update_notes), "%s", m->notes);
    switch (res->check.verdict) {
    case UPDATE_VERDICT_AVAILABLE:
        p->update_artifact = res->check.artifact;
        p->update_stage = POLISH_UPDATE_AVAILABLE;
        break;
    case UPDATE_VERDICT_NO_ARTIFACT:   p->update_stage = POLISH_UPDATE_EXTERNAL; break;
    case UPDATE_VERDICT_UP_TO_DATE:    p->update_stage = POLISH_UPDATE_CURRENT; break;
    case UPDATE_VERDICT_WRONG_CHANNEL: p->update_stage = POLISH_UPDATE_CURRENT; break;
    case UPDATE_VERDICT_ROLLBACK:
    case UPDATE_VERDICT_EXPIRED:
        LOG_WARN("update manifest refused: replayed or expired (sequence %llu)",
                 (unsigned long long)m->sequence);
        p->update_stage = POLISH_UPDATE_REFUSED;
        break;
    }
}

static void polish_drain_updater(AppState *state) {
    AppPolish *p = state->polish;
    UpdaterResult *res = calloc(1, sizeof(*res));
    if (res == NULL) {
        return;
    }
    while (updater_worker_poll(p->updater, res)) {
        switch (res->type) {
        case UPDATER_JOB_CHECK: polish_on_check(p, res); break;
        case UPDATER_JOB_DOWNLOAD:
            p->update_err = res->status;
            p->update_stage = (res->status == ERR_OK) ? POLISH_UPDATE_READY
                              : (res->status == ERR_INTEGRITY) ? POLISH_UPDATE_REFUSED
                                                               : POLISH_UPDATE_FAILED;
            snprintf(p->installer_path, sizeof(p->installer_path), "%s", res->path);
            break;
        }
        state->needs_redraw = true;
    }
    free(res);
}

static void polish_open_installer(AppPolish *p) {
    if (p->update_stage != POLISH_UPDATE_READY || p->installer_path[0] == '\0') {
        return;
    }
    // The OS opens it and checks the publisher signature again
    // (Gatekeeper / SmartScreen); Clack never executes it directly.
    char url[UPDATER_PATH_MAX + 16u];
    int n = snprintf(url, sizeof(url), "file://%s", p->installer_path);
    if (n > 0 && (size_t)n < sizeof(url) && !SDL_OpenURL(url)) {
        LOG_WARN("could not open the installer: %s", SDL_GetError());
    }
}

// ===========================================================================
// Lifecycle and actions
// ===========================================================================

ErrCode app_polish_init(AppState *state) {
    state->polish = calloc(1, sizeof(AppPolish));
    if (state->polish == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    AppPolish *p = state->polish;
    char data_dir[APP_MAX_PATH_BYTES];
    snprintf(data_dir, sizeof(data_dir), "%s", state->config.data_dir);
    size_t len = strlen(data_dir);
    if (len > 1u && (data_dir[len - 1u] == '/' || data_dir[len - 1u] == '\\')) {
        data_dir[len - 1u] = '\0';
    }
    updater_config_defaults(&p->update_cfg, (data_dir[0] != '\0') ? data_dir : NULL,
                            str_from_cstr(state->prefs.update_url));
    p->update_stage = (p->update_cfg.key_count == 0) ? POLISH_UPDATE_NO_KEY : POLISH_UPDATE_IDLE;
    p->next_check_ms = SDL_GetTicks() + POLISH_CHECK_DELAY_MS;
    polish_find_locales_dir(p);
    polish_scan_locales(p);
    polish_apply_language(state);
    return ERR_OK;
}

void app_polish_shutdown(AppState *state) {
    if (state->polish == NULL) {
        return;
    }
    updater_worker_stop(&state->polish->updater);
    free(state->polish);
    state->polish = NULL;
}

void app_polish_tick(AppState *state) {
    AppPolish *p = state->polish;
    if (p == NULL) {
        return;
    }
    if (p->updater != NULL) {
        polish_drain_updater(state);
    }
    uint64_t now = SDL_GetTicks();
    bool is_due = now >= p->next_check_ms &&
                  (g_last_auto_check_ms == 0 || now - g_last_auto_check_ms >= POLISH_CHECK_EVERY_MS);
    if (state->prefs.update_checks && is_due && p->update_stage != POLISH_UPDATE_NO_KEY) {
        p->next_check_ms = now + POLISH_CHECK_EVERY_MS;
        polish_start_check(state);
    }
}

void app_polish_on_action(AppState *state, PolishAction action, uint32_t param) {
    AppPolish *p = state->polish;
    if (p == NULL) {
        return;
    }
    switch (action) {
    case POLISH_ACT_UPDATE_TOGGLE:
        state->prefs.update_checks = !state->prefs.update_checks;
        app_prefs_save(state);
        break;
    case POLISH_ACT_UPDATE_CHECK: polish_start_check(state); break;
    case POLISH_ACT_UPDATE_DOWNLOAD:
        if (p->update_stage == POLISH_UPDATE_AVAILABLE && updater_worker_download(p->updater, &p->update_artifact)) {
            p->update_stage = POLISH_UPDATE_DOWNLOADING;
        }
        break;
    case POLISH_ACT_UPDATE_OPEN: polish_open_installer(p); break;
    case POLISH_ACT_LANGUAGE_SET:
        if (param > p->locale_count + 1u) {
            return;
        }
        if (param <= 1u) {
            snprintf(state->prefs.language, sizeof(state->prefs.language), "%s", (param == 0) ? "" : "en");
        } else {
            snprintf(state->prefs.language, sizeof(state->prefs.language), "%s", p->locales[param - 2u].tag);
        }
        app_prefs_save(state);
        polish_apply_language(state);
        break;
    }
    state->needs_redraw = true;
}
