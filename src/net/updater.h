#ifndef CLACK_NET_UPDATER_H
#define CLACK_NET_UPDATER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "crypto/update_manifest.h"

#define UPDATER_MAX_KEYS      4u
#define UPDATER_PATH_MAX      1024u
#define UPDATER_TIMEOUT_MS    15000u
#define UPDATER_DOWNLOAD_MS   (15u * 60u * 1000u)
#define UPDATER_DEFAULT_URL   "https://github.com/gnatal/Clack/releases/latest/download/clack-update-stable.txt"
#define UPDATER_CHANNEL       "stable"

typedef struct {
    char manifest_url[UPDATE_MAX_URL_BYTES];
    bool is_mirror;
    UpdateKey keys[UPDATER_MAX_KEYS];
    size_t key_count;
    UpdateVersion current;
    char state_path[UPDATER_PATH_MAX];
    char download_dir[UPDATER_PATH_MAX];
} UpdaterConfig;

typedef struct {
    UpdateVerdict verdict;
    UpdateManifest manifest;
    bool has_artifact;
    UpdateArtifact artifact;
} UpdaterCheck;

const char *updater_platform(void);
size_t updater_kinds(const char *const **out_kinds);

bool updater_parse_keys(const char *hex_list, UpdateKey *out_keys, size_t cap, size_t *out_count);

void updater_config_defaults(UpdaterConfig *cfg, const char *data_dir, StrSlice mirror_url);

ErrCode updater_state_load(const char *path, uint64_t *out_sequence);
ErrCode updater_state_save(const char *path, uint64_t sequence);

ErrCode updater_check_bytes(const UpdaterConfig *cfg, ByteSlice raw, int64_t now_unix, UpdaterCheck *out);

ErrCode updater_check(const UpdaterConfig *cfg, int64_t now_unix, UpdaterCheck *out);

ErrCode updater_download(const UpdaterConfig *cfg, const UpdateArtifact *artifact, char *out_path, size_t cap);

typedef struct UpdaterSink UpdaterSink;
ErrCode updater_sink_open(const char *dir, const UpdateArtifact *artifact, UpdaterSink **out_sink);
ErrCode updater_sink_write(void *sink, const uint8_t *data, size_t len);
ErrCode updater_sink_finish(UpdaterSink **sink, char *out_path, size_t cap);
void updater_sink_abort(UpdaterSink **sink);

typedef enum {
    UPDATER_JOB_CHECK,
    UPDATER_JOB_DOWNLOAD,
} UpdaterJobType;

typedef struct {
    UpdaterJobType type;
    ErrCode status;
    UpdaterCheck check;
    char path[UPDATER_PATH_MAX];
} UpdaterResult;

typedef void (*UpdaterWakeFn)(void *ctx);
typedef struct UpdaterWorker UpdaterWorker;

ErrCode updater_worker_start(const UpdaterConfig *cfg, UpdaterWakeFn wake_fn, void *wake_ctx,
                             UpdaterWorker **out_worker);
void updater_worker_stop(UpdaterWorker **worker);
bool updater_worker_check(UpdaterWorker *worker);
bool updater_worker_download(UpdaterWorker *worker, const UpdateArtifact *artifact);
bool updater_worker_poll(UpdaterWorker *worker, UpdaterResult *out);

#endif
