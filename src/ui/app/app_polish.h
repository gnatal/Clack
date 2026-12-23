#ifndef CLACK_UI_APP_POLISH_H
#define CLACK_UI_APP_POLISH_H

#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"
#include "core/i18n.h"
#include "net/updater.h"

typedef struct AppState AppState;

#define POLISH_MAX_LOCALES     24u
#define POLISH_CHECK_DELAY_MS  (30u * 1000u)
#define POLISH_CHECK_EVERY_MS  (24u * 60u * 60u * 1000u)

typedef enum {
    POLISH_ACT_UPDATE_TOGGLE,
    POLISH_ACT_UPDATE_CHECK,
    POLISH_ACT_UPDATE_DOWNLOAD,
    POLISH_ACT_UPDATE_OPEN,
    POLISH_ACT_LANGUAGE_SET,
} PolishAction;

static inline uint32_t polish_action_index(PolishAction action, uint32_t param) {
    return ((uint32_t)action << 16) | (param & 0xFFFFu);
}

typedef enum {
    POLISH_UPDATE_IDLE,
    POLISH_UPDATE_NO_KEY,
    POLISH_UPDATE_CHECKING,
    POLISH_UPDATE_CURRENT,
    POLISH_UPDATE_AVAILABLE,
    POLISH_UPDATE_EXTERNAL,
    POLISH_UPDATE_DOWNLOADING,
    POLISH_UPDATE_READY,
    POLISH_UPDATE_REFUSED,
    POLISH_UPDATE_FAILED,
} PolishUpdateStage;

typedef struct {
    char tag[I18N_LANG_MAX];
    char name[I18N_NAME_MAX];
} PolishLocale;

typedef struct {
    UpdaterConfig update_cfg;
    UpdaterWorker *updater;
    PolishUpdateStage update_stage;
    ErrCode update_err;
    UpdateArtifact update_artifact;
    char update_version[24];
    char update_notes[UPDATE_MAX_NOTES_BYTES];
    char installer_path[UPDATER_PATH_MAX];
    uint64_t next_check_ms;
    char locales_dir[UPDATER_PATH_MAX];
    PolishLocale locales[POLISH_MAX_LOCALES];
    uint32_t locale_count;
} AppPolish;

bool app_polish_has_installed_locales(void);
ErrCode app_polish_init(AppState *state);
void app_polish_shutdown(AppState *state);
void app_polish_tick(AppState *state);
void app_polish_on_action(AppState *state, PolishAction action, uint32_t param);

#endif
