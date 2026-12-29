#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "platform/plat_fs.h"
#include "platform/plat_proc.h"
#include "ui/app/app.h"

static bool captions_has_model(const AppState *state) {
    PlatStat info = {0};
    const char *path = state->prefs.captions_model_path;
    return path[0] != '\0' && plat_stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

void app_captions_start(AppState *state) {
    AppHuddle *h = &state->huddle;
    app_captions_stop(state);
    if (!h->captions.enabled || !h->is_media_running) {
        return;
    }
    state->needs_redraw = true;
    char program[CAPTIONS_PATH_BYTES];
    if (!plat_find_program(CAPTIONS_PROGRAM, program, sizeof(program))) {
        h->caption_status = APP_CAPTIONS_NO_PROGRAM;
        return;
    }
    if (!captions_has_model(state)) {
        h->caption_status = APP_CAPTIONS_NO_MODEL;
        return;
    }
    ErrCode err = caption_engine_create(program, state->prefs.captions_model_path, &h->caption_engine);
    if (err != ERR_OK) {
        LOG_WARN("live captions could not start: %s", err_str(err));
        h->caption_status = APP_CAPTIONS_FAILED;
        return;
    }
    h->caption_status = APP_CAPTIONS_LISTENING;
    huddle_media_set_captions(h->media, h->caption_engine);
}

void app_captions_stop(AppState *state) {
    AppHuddle *h = &state->huddle;
    huddle_media_set_captions(h->media, NULL);
    caption_engine_destroy(&h->caption_engine);
    h->caption_status = APP_CAPTIONS_IDLE;
}

void app_captions_drain(AppState *state) {
    AppHuddle *h = &state->huddle;
    if (h->caption_engine == NULL) {
        return;
    }
    int64_t now_ms = (int64_t)SDL_GetTicks();
    CaptionResult result;
    while (caption_engine_take(h->caption_engine, &result)) {
        const DirUser *speaker = dir_find_user(&state->dir, result.speaker_id);
        const char *name = (speaker != NULL) ? dir_user_label(speaker) : "Member";
        if (captions_push(&h->captions, str_from_cstr(name), str_from_cstr(result.text), now_ms) == ERR_OK) {
            state->needs_redraw = true;
        }
    }
    if (captions_prune(&h->captions, now_ms)) {
        state->needs_redraw = true;
    }
    AppCaptionStatus status =
        caption_engine_has_failed(h->caption_engine) ? APP_CAPTIONS_FAILED : APP_CAPTIONS_LISTENING;
    if (status != h->caption_status) {
        h->caption_status = status;
        state->needs_redraw = true;
    }
}

void app_captions_set_model(AppState *state, const char *path) {
    if (path == NULL || strlen(path) >= sizeof(state->prefs.captions_model_path)) {
        return;
    }
    snprintf(state->prefs.captions_model_path, sizeof(state->prefs.captions_model_path), "%s", path);
    (void)ui_prefs_save(state->prefs_path, &state->prefs);
    app_captions_start(state);
    state->needs_redraw = true;
}

void app_huddle_toggle_captions(AppState *state) {
    AppHuddle *h = &state->huddle;
    state->prefs.call_live_captions = !state->prefs.call_live_captions;
    h->captions.enabled = state->prefs.call_live_captions;
    captions_clear(&h->captions);
    (void)ui_prefs_save(state->prefs_path, &state->prefs);
    app_captions_start(state);
    state->needs_redraw = true;
}
