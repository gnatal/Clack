#ifndef CLACK_UI_APP_POLISH_H
#define CLACK_UI_APP_POLISH_H

// Part 22 app-layer state: the opt-in signed auto-updater, UI languages and
// keyboard focus navigation. Owned by AppState (state->polish), main thread.

#include <stdbool.h>
#include <stdint.h>

#include "core/i18n.h"
#include "net/updater.h"

#define POLISH_MAX_LOCALES     24u
#define POLISH_CHECK_DELAY_MS  (30u * 1000u)           // First check after start.
#define POLISH_CHECK_EVERY_MS  (24u * 60u * 60u * 1000u)

// Settings > About & Language controls: CLAY_IDI(POLISH_ACTION_ID, polish_action_index(...)).
typedef enum {
    POLISH_ACT_UPDATE_TOGGLE,
    POLISH_ACT_UPDATE_CHECK,
    POLISH_ACT_UPDATE_DOWNLOAD,
    POLISH_ACT_UPDATE_OPEN,
    POLISH_ACT_LANGUAGE_SET,  // param: 0 system language, 1 English, else locales[param - 2].
} PolishAction;

static inline uint32_t polish_action_index(PolishAction action, uint32_t param) {
    return ((uint32_t)action << 16) | (param & 0xFFFFu);
}

typedef enum {
    POLISH_UPDATE_IDLE,
    POLISH_UPDATE_NO_KEY,       // This build pins no release key: updates are off.
    POLISH_UPDATE_CHECKING,
    POLISH_UPDATE_CURRENT,
    POLISH_UPDATE_AVAILABLE,    // Installer we can fetch.
    POLISH_UPDATE_EXTERNAL,     // Newer, but the package manager updates this install.
    POLISH_UPDATE_DOWNLOADING,
    POLISH_UPDATE_READY,        // Verified installer on disk.
    POLISH_UPDATE_REFUSED,      // Rollback / expired / bad signature: an attack or a broken mirror.
    POLISH_UPDATE_FAILED,       // Network or disk error.
} PolishUpdateStage;

typedef struct {
    char tag[I18N_LANG_MAX];
    char name[I18N_NAME_MAX];
} PolishLocale;

typedef struct {
    // Updates.
    UpdaterConfig update_cfg;
    UpdaterWorker *updater;
    PolishUpdateStage update_stage;
    ErrCode update_err;
    UpdateArtifact update_artifact;
    char update_version[24];
    char update_notes[UPDATE_MAX_NOTES_BYTES];
    char installer_path[UPDATER_PATH_MAX];
    uint64_t next_check_ms;
    // Languages found in the locales folder.
    char locales_dir[UPDATER_PATH_MAX];
    PolishLocale locales[POLISH_MAX_LOCALES];
    uint32_t locale_count;
} AppPolish;

#endif
