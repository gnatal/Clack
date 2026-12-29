#include "ui/model/settings/prefs.h"

#include <SDL3/SDL.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ui_prefs_defaults(UiPrefs *prefs) {
    if (prefs == NULL) {
        return;
    }
    memset(prefs, 0, sizeof(*prefs));
    snprintf(prefs->theme_id, sizeof(prefs->theme_id), "%s", "dark-plus");
    prefs->zoom_pct = UI_ZOOM_DEFAULT_PCT;
    prefs->density = UI_DENSITY_COMFORTABLE;
    prefs->reduced_motion = false;
    prefs->link_unfurling = false;
    prefs->read_receipts = false;
    prefs->translate_enabled = false;
    prefs->translate_consented = false;
    snprintf(prefs->translate_url, sizeof(prefs->translate_url), "%s",
             "http://127.0.0.1:5000/translate");
    snprintf(prefs->translate_lang, sizeof(prefs->translate_lang), "%s", "en");
    prefs->notify_desktop = true;
    prefs->notify_sounds = true;
    prefs->notify_badge = true;
    prefs->notify_previews = true;
    prefs->quiet_hours = false;
    prefs->quiet_start_min = 22u * 60u;
    prefs->quiet_end_min = 8u * 60u;
    prefs->idle_minutes = UI_IDLE_MINUTES_DEFAULT;
}

uint32_t ui_prefs_clamp_zoom(uint32_t pct) {
    if (pct < UI_ZOOM_MIN_PCT) {
        return UI_ZOOM_MIN_PCT;
    }
    if (pct > UI_ZOOM_MAX_PCT) {
        return UI_ZOOM_MAX_PCT;
    }
    return pct;
}

static bool prefs_is_safe_id_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '_' || c == ':';
}

static void prefs_skip_ws(const char *s, size_t len, size_t *pos) {
    while (*pos < len && (s[*pos] == ' ' || s[*pos] == '\t' || s[*pos] == '\r' || s[*pos] == '\n')) {
        (*pos)++;
    }
}

static bool prefs_read_string(const char *s, size_t len, size_t *pos, char *out, size_t cap) {
    prefs_skip_ws(s, len, pos);
    if (*pos >= len || s[*pos] != '"') {
        return false;
    }
    (*pos)++;
    size_t n = 0;
    while (*pos < len) {
        char c = s[(*pos)++];
        if (c == '"') {
            if (out != NULL && cap > 0) {
                out[n] = '\0';
            }
            return true;
        }
        if ((unsigned char)c < 0x20u) {
            return false;
        }
        if (c == '\\') {
            if (*pos >= len) {
                return false;
            }
            c = s[(*pos)++];
        }
        if (out != NULL && n + 1 < cap) {
            out[n++] = c;
        }
    }
    return false;
}

static bool prefs_read_u32(const char *s, size_t len, size_t *pos, uint32_t *out) {
    prefs_skip_ws(s, len, pos);
    size_t start = *pos;
    uint32_t v = 0;
    while (*pos < len && s[*pos] >= '0' && s[*pos] <= '9') {
        uint32_t digit = (uint32_t)(s[*pos] - '0');
        if (v > (UINT32_MAX - digit) / 10u) {
            return false;
        }
        v = v * 10u + digit;
        (*pos)++;
    }
    if (*pos == start) {
        return false;
    }
    *out = v;
    return true;
}

static bool prefs_read_bool(const char *s, size_t len, size_t *pos, bool *out) {
    prefs_skip_ws(s, len, pos);
    if (*pos + 4 <= len && memcmp(s + *pos, "true", 4) == 0) {
        *pos += 4;
        *out = true;
        return true;
    }
    if (*pos + 5 <= len && memcmp(s + *pos, "false", 5) == 0) {
        *pos += 5;
        *out = false;
        return true;
    }
    return false;
}

static bool prefs_skip_token(const char *s, size_t len, size_t *pos) {
    prefs_skip_ws(s, len, pos);
    if (*pos >= len) {
        return false;
    }
    if (s[*pos] == '"') {
        return prefs_read_string(s, len, pos, NULL, 0);
    }
    size_t start = *pos;
    while (*pos < len && s[*pos] != ',' && s[*pos] != '}' && s[*pos] != ' ' && s[*pos] != '\n' &&
           s[*pos] != '\r' && s[*pos] != '\t') {
        (*pos)++;
    }
    return *pos > start;
}

static bool prefs_read_minute(const char *s, size_t len, size_t *pos, uint16_t *out) {
    uint32_t minute = 0;
    if (!prefs_read_u32(s, len, pos, &minute)) {
        return false;
    }
    if (minute < 1440u) {
        *out = (uint16_t)minute;
    }
    return true;
}

static bool prefs_read_flag(const char *s, size_t len, size_t *pos, bool *out) {
    bool value = false;
    if (!prefs_read_bool(s, len, pos, &value)) {
        return false;
    }
    *out = value;
    return true;
}

static bool prefs_parse_notify_key(StrSlice k, StrSlice json, size_t *pos, UiPrefs *prefs, bool *out_handled) {
    *out_handled = true;
    if (str_equals(k, str_from_cstr("notify_desktop"))) {
        return prefs_read_flag(json.ptr, json.len, pos, &prefs->notify_desktop);
    }
    if (str_equals(k, str_from_cstr("notify_sounds"))) {
        return prefs_read_flag(json.ptr, json.len, pos, &prefs->notify_sounds);
    }
    if (str_equals(k, str_from_cstr("notify_badge"))) {
        return prefs_read_flag(json.ptr, json.len, pos, &prefs->notify_badge);
    }
    if (str_equals(k, str_from_cstr("notify_previews"))) {
        return prefs_read_flag(json.ptr, json.len, pos, &prefs->notify_previews);
    }
    if (str_equals(k, str_from_cstr("quiet_hours"))) {
        return prefs_read_flag(json.ptr, json.len, pos, &prefs->quiet_hours);
    }
    if (str_equals(k, str_from_cstr("quiet_start_min"))) {
        return prefs_read_minute(json.ptr, json.len, pos, &prefs->quiet_start_min);
    }
    if (str_equals(k, str_from_cstr("quiet_end_min"))) {
        return prefs_read_minute(json.ptr, json.len, pos, &prefs->quiet_end_min);
    }
    if (str_equals(k, str_from_cstr("dnd_until_s"))) {
        return prefs_read_u32(json.ptr, json.len, pos, &prefs->dnd_until_s);
    }
    if (str_equals(k, str_from_cstr("idle_minutes"))) {
        bool is_ok = prefs_read_u32(json.ptr, json.len, pos, &prefs->idle_minutes);
        if (prefs->idle_minutes > UI_IDLE_MINUTES_MAX) {
            prefs->idle_minutes = UI_IDLE_MINUTES_MAX;
        }
        return is_ok;
    }
    if (str_equals(k, str_from_cstr("notify_keywords"))) {
        return prefs_read_string(json.ptr, json.len, pos, prefs->notify_keywords, sizeof(prefs->notify_keywords));
    }
    if (str_equals(k, str_from_cstr("default_mic"))) {
        return prefs_read_string(json.ptr, json.len, pos, prefs->default_mic, sizeof(prefs->default_mic));
    }
    if (str_equals(k, str_from_cstr("default_speaker"))) {
        return prefs_read_string(json.ptr, json.len, pos, prefs->default_speaker, sizeof(prefs->default_speaker));
    }
    if (str_equals(k, str_from_cstr("default_camera"))) {
        return prefs_read_string(json.ptr, json.len, pos, prefs->default_camera, sizeof(prefs->default_camera));
    }
    if (str_equals(k, str_from_cstr("call_background_blur"))) {
        return prefs_read_flag(json.ptr, json.len, pos, &prefs->call_background_blur);
    }
    if (str_equals(k, str_from_cstr("call_live_captions"))) {
        return prefs_read_flag(json.ptr, json.len, pos, &prefs->call_live_captions);
    }
    if (str_equals(k, str_from_cstr("captions_model_path"))) {
        return prefs_read_string(json.ptr, json.len, pos, prefs->captions_model_path,
                                 sizeof(prefs->captions_model_path));
    }
    if (str_equals(k, str_from_cstr("calendar_auto_status"))) {
        return prefs_read_flag(json.ptr, json.len, pos, &prefs->calendar_auto_status);
    }
    if (str_equals(k, str_from_cstr("calendar_ics_path"))) {
        return prefs_read_string(json.ptr, json.len, pos, prefs->calendar_ics_path, sizeof(prefs->calendar_ics_path));
    }
    if (str_equals(k, str_from_cstr("update_checks"))) {
        return prefs_read_flag(json.ptr, json.len, pos, &prefs->update_checks);
    }
    if (str_equals(k, str_from_cstr("update_url"))) {
        return prefs_read_string(json.ptr, json.len, pos, prefs->update_url, sizeof(prefs->update_url));
    }
    if (str_equals(k, str_from_cstr("language"))) {
        return prefs_read_string(json.ptr, json.len, pos, prefs->language, sizeof(prefs->language));
    }
    *out_handled = false;
    return true;
}

bool ui_prefs_parse(StrSlice json, UiPrefs *out_prefs) {
    if (json.ptr == NULL || out_prefs == NULL || json.len == 0 || json.len > PREFS_MAX_BYTES ||
        !utf8_is_valid(json.ptr, json.len)) {
        return false;
    }
    UiPrefs prefs;
    ui_prefs_defaults(&prefs);
    size_t pos = 0;
    prefs_skip_ws(json.ptr, json.len, &pos);
    if (pos >= json.len || json.ptr[pos] != '{') {
        return false;
    }
    pos++;
    for (;;) {
        prefs_skip_ws(json.ptr, json.len, &pos);
        if (pos >= json.len) {
            return false;
        }
        if (json.ptr[pos] == '}') {
            pos++;
            break;
        }
        char key[48];
        if (!prefs_read_string(json.ptr, json.len, &pos, key, sizeof(key))) {
            return false;
        }
        prefs_skip_ws(json.ptr, json.len, &pos);
        if (pos >= json.len || json.ptr[pos] != ':') {
            return false;
        }
        pos++;
        StrSlice k = str_from_cstr(key);
        bool is_notify_key = false;
        if (!prefs_parse_notify_key(k, json, &pos, &prefs, &is_notify_key)) {
            return false;
        }
        if (is_notify_key) {
        } else if (str_equals(k, str_from_cstr("theme"))) {
            char id[UI_THEME_ID_MAX];
            if (!prefs_read_string(json.ptr, json.len, &pos, id, sizeof(id))) {
                return false;
            }
            size_t id_len = strlen(id);
            bool valid = id_len > 0;
            for (size_t i = 0; i < id_len; i++) {
                valid &= prefs_is_safe_id_char(id[i]);
            }
            if (valid) {
                snprintf(prefs.theme_id, sizeof(prefs.theme_id), "%s", id);
            }
        } else if (str_equals(k, str_from_cstr("zoom_pct"))) {
            uint32_t pct = UI_ZOOM_DEFAULT_PCT;
            if (!prefs_read_u32(json.ptr, json.len, &pos, &pct)) {
                return false;
            }
            prefs.zoom_pct = ui_prefs_clamp_zoom(pct);
        } else if (str_equals(k, str_from_cstr("density"))) {
            char val[24];
            if (!prefs_read_string(json.ptr, json.len, &pos, val, sizeof(val))) {
                return false;
            }
            prefs.density = str_equals(str_from_cstr(val), str_from_cstr("compact"))
                                ? UI_DENSITY_COMPACT
                                : UI_DENSITY_COMFORTABLE;
        } else if (str_equals(k, str_from_cstr("reduced_motion"))) {
            bool rm = false;
            if (!prefs_read_bool(json.ptr, json.len, &pos, &rm)) {
                return false;
            }
            prefs.reduced_motion = rm;
        } else if (str_equals(k, str_from_cstr("link_unfurling"))) {
            bool unfurl = false;
            if (!prefs_read_bool(json.ptr, json.len, &pos, &unfurl)) {
                return false;
            }
            prefs.link_unfurling = unfurl;
        } else if (str_equals(k, str_from_cstr("read_receipts"))) {
            bool receipts = false;
            if (!prefs_read_bool(json.ptr, json.len, &pos, &receipts)) {
                return false;
            }
            prefs.read_receipts = receipts;
        } else if (str_equals(k, str_from_cstr("translate_enabled"))) {
            bool tr_on = false;
            if (!prefs_read_bool(json.ptr, json.len, &pos, &tr_on)) {
                return false;
            }
            prefs.translate_enabled = tr_on;
        } else if (str_equals(k, str_from_cstr("translate_consented"))) {
            bool tr_ok = false;
            if (!prefs_read_bool(json.ptr, json.len, &pos, &tr_ok)) {
                return false;
            }
            prefs.translate_consented = tr_ok;
        } else if (str_equals(k, str_from_cstr("translate_url"))) {
            char url_buf[UI_TRANSLATE_URL_MAX];
            if (!prefs_read_string(json.ptr, json.len, &pos, url_buf, sizeof(url_buf))) {
                return false;
            }
            snprintf(prefs.translate_url, sizeof(prefs.translate_url), "%s", url_buf);
        } else if (str_equals(k, str_from_cstr("translate_lang"))) {
            char lang_buf[UI_TRANSLATE_LANG_MAX];
            if (!prefs_read_string(json.ptr, json.len, &pos, lang_buf, sizeof(lang_buf))) {
                return false;
            }
            snprintf(prefs.translate_lang, sizeof(prefs.translate_lang), "%s", lang_buf);
        } else if (!prefs_skip_token(json.ptr, json.len, &pos)) {
            return false;
        }
        prefs_skip_ws(json.ptr, json.len, &pos);
        if (pos < json.len && json.ptr[pos] == ',') {
            pos++;
            continue;
        }
        if (pos < json.len && json.ptr[pos] == '}') {
            pos++;
            break;
        }
        return false;
    }
    prefs_skip_ws(json.ptr, json.len, &pos);
    if (pos != json.len) {
        return false;
    }
    *out_prefs = prefs;
    return true;
}

ErrCode ui_prefs_format(const UiPrefs *prefs, char *out, size_t cap, size_t *out_len) {
    if (prefs == NULL || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    char safe_id[UI_THEME_ID_MAX];
    size_t n = 0;
    for (size_t i = 0; prefs->theme_id[i] != '\0' && n + 1 < sizeof(safe_id); i++) {
        if (prefs_is_safe_id_char(prefs->theme_id[i])) {
            safe_id[n++] = prefs->theme_id[i];
        }
    }
    if (n == 0) {
        snprintf(safe_id, sizeof(safe_id), "dark-plus");
    } else {
        safe_id[n] = '\0';
    }
    char safe_url[UI_TRANSLATE_URL_MAX];
    size_t un = 0;
    for (size_t i = 0; prefs->translate_url[i] != '\0' && un + 1 < sizeof(safe_url); i++) {
        unsigned char uc = (unsigned char)prefs->translate_url[i];
        if (uc >= 0x20u && uc != '"' && uc != '\\') {
            safe_url[un++] = (char)uc;
        }
    }
    safe_url[un] = '\0';

    char safe_lang[UI_TRANSLATE_LANG_MAX];
    size_t ln = 0;
    for (size_t i = 0; prefs->translate_lang[i] != '\0' && ln + 1 < sizeof(safe_lang); i++) {
        char c = prefs->translate_lang[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') {
            safe_lang[ln++] = c;
        }
    }
    if (ln == 0) {
        snprintf(safe_lang, sizeof(safe_lang), "en");
    } else {
        safe_lang[ln] = '\0';
    }

    char safe_keywords[UI_NOTIFY_KEYWORDS_MAX];
    size_t kn = 0;
    for (size_t i = 0; prefs->notify_keywords[i] != '\0' && kn + 1 < sizeof(safe_keywords); i++) {
        unsigned char uc = (unsigned char)prefs->notify_keywords[i];
        if (uc >= 0x20u && uc != '"' && uc != '\\') {
            safe_keywords[kn++] = (char)uc;
        }
    }
    safe_keywords[kn] = '\0';

    char safe_mic[UI_DEVICE_NAME_MAX];
    char safe_spk[UI_DEVICE_NAME_MAX];
    char safe_cam[UI_DEVICE_NAME_MAX];
    char safe_ics[UI_CALENDAR_PATH_MAX];
    char safe_update_url[UI_UPDATE_URL_MAX];
    char safe_language[UI_LANGUAGE_MAX];
    char safe_model[UI_CAPTIONS_MODEL_MAX];
    const char *raw_strs[7] = {prefs->default_mic, prefs->default_speaker, prefs->default_camera,
                               prefs->calendar_ics_path, prefs->update_url, prefs->language,
                               prefs->captions_model_path};
    char *dst_strs[7] = {safe_mic, safe_spk, safe_cam, safe_ics, safe_update_url, safe_language, safe_model};
    size_t dst_caps[7] = {sizeof(safe_mic), sizeof(safe_spk), sizeof(safe_cam), sizeof(safe_ics),
                          sizeof(safe_update_url), sizeof(safe_language), sizeof(safe_model)};
    for (int s = 0; s < 7; s++) {
        size_t o = 0;
        for (size_t i = 0; raw_strs[s][i] != '\0' && o + 1 < dst_caps[s]; i++) {
            unsigned char uc = (unsigned char)raw_strs[s][i];
            if (uc >= 0x20u && uc != '"' && uc != '\\') {
                dst_strs[s][o++] = (char)uc;
            }
        }
        dst_strs[s][o] = '\0';
    }

    const char *density_str = (prefs->density == UI_DENSITY_COMPACT) ? "compact" : "comfortable";
    int written = snprintf(out, cap,
                           "{\n"
                           "  \"theme\": \"%s\",\n"
                           "  \"zoom_pct\": %u,\n"
                           "  \"density\": \"%s\",\n"
                           "  \"reduced_motion\": %s,\n"
                           "  \"link_unfurling\": %s,\n"
                           "  \"read_receipts\": %s,\n"
                           "  \"translate_enabled\": %s,\n"
                           "  \"translate_consented\": %s,\n"
                           "  \"translate_url\": \"%s\",\n"
                           "  \"translate_lang\": \"%s\",\n"
                           "  \"notify_desktop\": %s,\n"
                           "  \"notify_sounds\": %s,\n"
                           "  \"notify_badge\": %s,\n"
                           "  \"notify_previews\": %s,\n"
                           "  \"quiet_hours\": %s,\n"
                           "  \"quiet_start_min\": %u,\n"
                           "  \"quiet_end_min\": %u,\n"
                           "  \"dnd_until_s\": %u,\n"
                           "  \"idle_minutes\": %u,\n"
                           "  \"notify_keywords\": \"%s\",\n"
                           "  \"default_mic\": \"%s\",\n"
                           "  \"default_speaker\": \"%s\",\n"
                           "  \"default_camera\": \"%s\",\n"
                           "  \"call_background_blur\": %s,\n"
                           "  \"call_live_captions\": %s,\n"
                           "  \"captions_model_path\": \"%s\",\n"
                           "  \"calendar_auto_status\": %s,\n"
                           "  \"calendar_ics_path\": \"%s\",\n"
                           "  \"update_checks\": %s,\n"
                           "  \"update_url\": \"%s\",\n"
                           "  \"language\": \"%s\"\n"
                           "}\n",
                           safe_id, (unsigned)ui_prefs_clamp_zoom(prefs->zoom_pct), density_str,
                           prefs->reduced_motion ? "true" : "false",
                           prefs->link_unfurling ? "true" : "false",
                           prefs->read_receipts ? "true" : "false",
                           prefs->translate_enabled ? "true" : "false",
                           prefs->translate_consented ? "true" : "false",
                           safe_url, safe_lang, prefs->notify_desktop ? "true" : "false",
                           prefs->notify_sounds ? "true" : "false", prefs->notify_badge ? "true" : "false",
                           prefs->notify_previews ? "true" : "false", prefs->quiet_hours ? "true" : "false",
                           (unsigned)prefs->quiet_start_min, (unsigned)prefs->quiet_end_min,
                           (unsigned)prefs->dnd_until_s, (unsigned)prefs->idle_minutes, safe_keywords,
                           safe_mic, safe_spk, safe_cam,
                           prefs->call_background_blur ? "true" : "false",
                           prefs->call_live_captions ? "true" : "false", safe_model,
                           prefs->calendar_auto_status ? "true" : "false", safe_ics,
                           prefs->update_checks ? "true" : "false", safe_update_url, safe_language);
    if (written <= 0 || (size_t)written >= cap) {
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = (size_t)written;
    return ERR_OK;
}

ErrCode ui_prefs_load(const char *path, UiPrefs *out_prefs) {
    if (path == NULL || out_prefs == NULL) {
        return ERR_INVALID_ARG;
    }
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info)) {
        return ERR_NOT_FOUND;
    }
    if (info.type != SDL_PATHTYPE_FILE || info.size <= 0 || info.size > PREFS_MAX_BYTES) {
        return ERR_INVALID_ARG;
    }
    SDL_IOStream *io = SDL_IOFromFile(path, "rb");
    if (io == NULL) {
        return ERR_IO;
    }
    char buf[PREFS_MAX_BYTES];
    size_t got = SDL_ReadIO(io, buf, (size_t)info.size);
    SDL_CloseIO(io);
    return ui_prefs_parse(str_make(buf, got), out_prefs) ? ERR_OK : ERR_MALFORMED_PACKET;
}

ErrCode ui_prefs_save(const char *path, const UiPrefs *prefs) {
    if (path == NULL || prefs == NULL) {
        return ERR_INVALID_ARG;
    }
    char contents[PREFS_MAX_BYTES];
    size_t len = 0;
    ErrCode err = ui_prefs_format(prefs, contents, sizeof(contents), &len);
    if (err != ERR_OK) {
        return err;
    }
    char tmp_path[1040];
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    if (n <= 0 || (size_t)n >= sizeof(tmp_path)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    SDL_IOStream *io = SDL_IOFromFile(tmp_path, "wb");
    if (io == NULL) {
        return ERR_IO;
    }
    size_t wrote = SDL_WriteIO(io, contents, len);
    bool closed = SDL_CloseIO(io);
    if (wrote != len || !closed) {
        SDL_RemovePath(tmp_path);
        return ERR_IO;
    }
    if (!SDL_RenamePath(tmp_path, path)) {
        SDL_RemovePath(tmp_path);
        return ERR_IO;
    }
    return ERR_OK;
}
