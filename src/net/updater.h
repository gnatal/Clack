#ifndef CLACK_NET_UPDATER_H
#define CLACK_NET_UPDATER_H

// Part 22: opt-in auto-updater. Fetches a signed release manifest
// (crypto/update_manifest.h) from the project's release page or an
// admin-configured mirror, and downloads the installer it names.
//
// Order of checks, none skipped:
//   1. The manifest is fetched into memory (16 KiB cap) and verified against
//      the release keys pinned in this binary. Nothing is written before.
//   2. Policy: channel, newer version, sequence >= the highest seen
//      (persisted in update_state), not expired, an artifact for us.
//   3. The installer streams into a private O_EXCL temp file with the
//      declared size as a hard cap while SHA-256 is computed. Only an exact
//      size + digest match is renamed to "<sha256>.<kind>"; anything else is
//      deleted. Remote file names are never used.
//   4. Nothing is executed: the UI offers to open the verified installer,
//      which the OS checks again (Developer ID / Authenticode).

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
    bool is_mirror;  // A custom URL may sit on a private network.
    UpdateKey keys[UPDATER_MAX_KEYS];
    size_t key_count;
    UpdateVersion current;
    char state_path[UPDATER_PATH_MAX];    // Holds the highest accepted sequence.
    char download_dir[UPDATER_PATH_MAX];  // Private; created on demand.
} UpdaterConfig;

typedef struct {
    UpdateVerdict verdict;
    UpdateManifest manifest;
    bool has_artifact;
    UpdateArtifact artifact;
} UpdaterCheck;

// This build's platform id ("macos-arm64", "windows-x86_64", ...) and the
// artifact kinds it can install itself, most preferred first. Flatpak,
// .deb and .rpm installs get none: their package manager updates them.
const char *updater_platform(void);
size_t updater_kinds(const char *const **out_kinds);

// Parses comma-separated lowercase hex Ed25519 public keys (the
// CLACK_RELEASE_PUBKEYS build setting). False on any malformed key.
bool updater_parse_keys(const char *hex_list, UpdateKey *out_keys, size_t cap, size_t *out_count);

// Fills keys from the build's pinned list and the defaults above. A build
// without pinned keys has key_count 0 and every check fails closed.
void updater_config_defaults(UpdaterConfig *cfg, const char *data_dir, StrSlice mirror_url);

ErrCode updater_state_load(const char *path, uint64_t *out_sequence);
ErrCode updater_state_save(const char *path, uint64_t sequence);

// Verifies already-fetched manifest bytes and applies policy (steps 1-2).
// Raises the stored sequence only for an authentic, current manifest.
ErrCode updater_check_bytes(const UpdaterConfig *cfg, ByteSlice raw, int64_t now_unix, UpdaterCheck *out);

// Network + updater_check_bytes. Blocking: worker thread only.
ErrCode updater_check(const UpdaterConfig *cfg, int64_t now_unix, UpdaterCheck *out);

// Step 3. out_path receives the verified file's path.
ErrCode updater_download(const UpdaterConfig *cfg, const UpdateArtifact *artifact, char *out_path, size_t cap);

// Shared by updater_download and tests: streams `chunks` through the same
// size cap / SHA-256 / rename logic without the network.
typedef struct UpdaterSink UpdaterSink;
ErrCode updater_sink_open(const char *dir, const UpdateArtifact *artifact, UpdaterSink **out_sink);
ErrCode updater_sink_write(void *sink, const uint8_t *data, size_t len);  // HttpSinkFn shape.
ErrCode updater_sink_finish(UpdaterSink **sink, char *out_path, size_t cap);  // Always frees.
void updater_sink_abort(UpdaterSink **sink);  // Deletes the partial file.

// --- Background worker (UI thread submits and polls) -----------------------

typedef enum {
    UPDATER_JOB_CHECK,
    UPDATER_JOB_DOWNLOAD,
} UpdaterJobType;

typedef struct {
    UpdaterJobType type;
    ErrCode status;
    UpdaterCheck check;           // UPDATER_JOB_CHECK.
    char path[UPDATER_PATH_MAX];  // UPDATER_JOB_DOWNLOAD: the verified installer.
} UpdaterResult;

typedef void (*UpdaterWakeFn)(void *ctx);
typedef struct UpdaterWorker UpdaterWorker;

ErrCode updater_worker_start(const UpdaterConfig *cfg, UpdaterWakeFn wake_fn, void *wake_ctx,
                             UpdaterWorker **out_worker);
void updater_worker_stop(UpdaterWorker **worker);
// False while a job is running (one at a time).
bool updater_worker_check(UpdaterWorker *worker);
bool updater_worker_download(UpdaterWorker *worker, const UpdateArtifact *artifact);
bool updater_worker_poll(UpdaterWorker *worker, UpdaterResult *out);

#endif
