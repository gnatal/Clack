#include "net/updater.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "crypto/crypto.h"
#include "net/http_client.h"
#include "platform/plat_fs.h"
#include "platform/plat_paths.h"

// Set by CMake (-DCLACK_RELEASE_PUBKEYS=hex[,hex]). The matching secret keys
// live offline with the release manager, never in this repository.
#ifndef CLACK_RELEASE_PUBKEYS
#define CLACK_RELEASE_PUBKEYS ""
#endif

#define UPDATER_STATE_MAX_BYTES 64u

// ---------------------------------------------------------------------------
// Platform and configuration
// ---------------------------------------------------------------------------

const char *updater_platform(void) {
#if defined(__APPLE__) && defined(__aarch64__)
    return "macos-arm64";
#elif defined(__APPLE__)
    return "macos-x86_64";
#elif defined(_WIN32) && defined(_M_ARM64)
    return "windows-arm64";
#elif defined(_WIN32)
    return "windows-x86_64";
#elif defined(__aarch64__)
    return "linux-arm64";
#else
    return "linux-x86_64";
#endif
}

size_t updater_kinds(const char *const **out_kinds) {
#if defined(__APPLE__)
    static const char *const KINDS[] = {"dmg"};
    *out_kinds = KINDS;
    return 1;
#elif defined(_WIN32)
    static const char *const KINDS[] = {"exe", "msi"};
    *out_kinds = KINDS;
    return 2;
#else
    // Only an AppImage can be replaced by the user; Flatpak and distro
    // packages update through their own manager.
    static const char *const KINDS[] = {"appimage"};
    const char *appimage = getenv("APPIMAGE");
    *out_kinds = KINDS;
    return (appimage != NULL && appimage[0] != '\0') ? 1u : 0u;
#endif
}

bool updater_parse_keys(const char *hex_list, UpdateKey *out_keys, size_t cap, size_t *out_count) {
    *out_count = 0;
    if (hex_list == NULL) {
        return false;
    }
    size_t len = strlen(hex_list);
    size_t start = 0;
    while (start < len) {
        const char *comma = memchr(&hex_list[start], ',', len - start);
        size_t end = (comma != NULL) ? (size_t)(comma - hex_list) : len;
        if (*out_count >= cap ||
            !update_hex_decode(str_make(&hex_list[start], end - start), out_keys[*out_count].public_key,
                               UPDATE_PUBLIC_KEY_BYTES)) {
            *out_count = 0;
            return false;
        }
        (*out_count)++;
        start = end + 1u;
    }
    return true;
}

static UpdateVersion updater_build_version(void) {
    UpdateVersion v = {0};
#ifdef CLACK_VERSION_STRING
    (void)update_version_parse(str_from_cstr(CLACK_VERSION_STRING), &v);
#endif
    return v;
}

void updater_config_defaults(UpdaterConfig *cfg, const char *data_dir, StrSlice mirror_url) {
    memset(cfg, 0, sizeof(*cfg));
    if (!updater_parse_keys(CLACK_RELEASE_PUBKEYS, cfg->keys, UPDATER_MAX_KEYS, &cfg->key_count)) {
        cfg->key_count = 0;  // Fail closed on a malformed build setting.
    }
    cfg->current = updater_build_version();
    bool has_mirror = mirror_url.len > 0 && mirror_url.len < sizeof(cfg->manifest_url);
    if (has_mirror) {
        memcpy(cfg->manifest_url, mirror_url.ptr, mirror_url.len);
        cfg->manifest_url[mirror_url.len] = '\0';
    } else {
        snprintf(cfg->manifest_url, sizeof(cfg->manifest_url), "%s", UPDATER_DEFAULT_URL);
    }
    cfg->is_mirror = has_mirror;
    if (data_dir != NULL) {
        snprintf(cfg->state_path, sizeof(cfg->state_path), "%s/update_state", data_dir);
        snprintf(cfg->download_dir, sizeof(cfg->download_dir), "%s/updates", data_dir);
    }
}

// ---------------------------------------------------------------------------
// Rollback state: "sequence N\n"
// ---------------------------------------------------------------------------

ErrCode updater_state_load(const char *path, uint64_t *out_sequence) {
    *out_sequence = 0;
    FILE *f = plat_fopen(path, "rb");
    if (f == NULL) {
        return ERR_NOT_FOUND;
    }
    char buf[UPDATER_STATE_MAX_BYTES + 1u] = {0};
    size_t n = fread(buf, 1, UPDATER_STATE_MAX_BYTES, f);
    fclose(f);
    if (n < 10u || memcmp(buf, "sequence ", 9) != 0) {
        return ERR_MALFORMED_PACKET;
    }
    char *end = NULL;
    errno = 0;
    unsigned long long value = strtoull(&buf[9], &end, 10);
    if (errno != 0 || end == &buf[9] || buf[9] == '-' || (*end != '\n' && *end != '\0')) {
        return ERR_MALFORMED_PACKET;
    }
    *out_sequence = (uint64_t)value;
    return ERR_OK;
}

ErrCode updater_state_save(const char *path, uint64_t sequence) {
    char tmp[UPDATER_PATH_MAX + 8u];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    char line[UPDATER_STATE_MAX_BYTES];
    int len = snprintf(line, sizeof(line), "sequence %llu\n", (unsigned long long)sequence);
    int fd = plat_open(tmp, O_WRONLY | O_CREAT | O_TRUNC | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC,
                       PLAT_MODE_PRIVATE_FILE);
    if (fd < 0 || len <= 0) {
        return ERR_IO;
    }
    bool is_ok = plat_write(fd, line, (size_t)len) == (ssize_t)len && plat_fsync(fd) == 0;
    plat_close(fd);
    if (!is_ok || plat_rename(tmp, path) != 0) {
        (void)plat_unlink(tmp);
        return ERR_IO;
    }
    return ERR_OK;
}

// ---------------------------------------------------------------------------
// Check
// ---------------------------------------------------------------------------

ErrCode updater_check_bytes(const UpdaterConfig *cfg, ByteSlice raw, int64_t now_unix, UpdaterCheck *out) {
    if (cfg == NULL || out == NULL) {
        return ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    ErrCode err = update_manifest_verify(raw, cfg->keys, cfg->key_count, &out->manifest);
    if (err != ERR_OK) {
        return err;
    }
    uint64_t min_sequence = 0;
    (void)updater_state_load(cfg->state_path, &min_sequence);
    const char *const *kinds = NULL;
    size_t kind_count = updater_kinds(&kinds);
    UpdatePolicy policy = {
        .channel = UPDATER_CHANNEL,
        .current = cfg->current,
        .min_sequence = min_sequence,
        .now_unix = now_unix,
        .platform = updater_platform(),
        .kinds = kinds,
        .kind_count = kind_count,
    };
    const UpdateArtifact *artifact = NULL;
    out->verdict = update_manifest_evaluate(&out->manifest, &policy, &artifact);
    if (artifact != NULL) {
        out->artifact = *artifact;
        out->has_artifact = true;
    }
    bool is_current = out->verdict == UPDATE_VERDICT_AVAILABLE || out->verdict == UPDATE_VERDICT_UP_TO_DATE ||
                      out->verdict == UPDATE_VERDICT_NO_ARTIFACT;
    if (is_current && out->manifest.sequence > min_sequence && cfg->state_path[0] != '\0') {
        (void)updater_state_save(cfg->state_path, out->manifest.sequence);
    }
    return ERR_OK;
}

typedef struct {
    uint8_t buf[UPDATE_MAX_MANIFEST_BYTES];
    size_t len;
} UpdaterMemSink;

static ErrCode updater_mem_write(void *ctx, const uint8_t *data, size_t len) {
    UpdaterMemSink *sink = ctx;
    if (len > sizeof(sink->buf) - sink->len) {
        return ERR_TOO_LARGE;
    }
    memcpy(&sink->buf[sink->len], data, len);
    sink->len += len;
    return ERR_OK;
}

ErrCode updater_check(const UpdaterConfig *cfg, int64_t now_unix, UpdaterCheck *out) {
    if (cfg == NULL || out == NULL) {
        return ERR_INVALID_ARG;
    }
    if (cfg->key_count == 0) {
        return ERR_UNAVAILABLE;  // No pinned release key: never trust anything.
    }
    UpdaterMemSink *sink = calloc(1, sizeof(*sink));
    if (sink == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    HttpGetOptions opts = {
        .max_body_bytes = UPDATE_MAX_MANIFEST_BYTES,
        .timeout_ms = UPDATER_TIMEOUT_MS,
        .max_redirects = 5,
        .require_https = true,
        .allow_private = cfg->is_mirror,
        .accept = "text/plain",
    };
    ErrCode err = http_get(str_from_cstr(cfg->manifest_url), &opts, updater_mem_write, sink);
    if (err == ERR_OK) {
        err = updater_check_bytes(cfg, bytes_make(sink->buf, sink->len), now_unix, out);
    }
    free(sink);
    return err;
}

// ---------------------------------------------------------------------------
// Download
// ---------------------------------------------------------------------------

struct UpdaterSink {
    int fd;
    char dir[UPDATER_PATH_MAX];
    char tmp_path[UPDATER_PATH_MAX + 64u];
    UpdateArtifact artifact;
    uint64_t written;
    CryptoSha256 *hash;
};

ErrCode updater_sink_open(const char *dir, const UpdateArtifact *artifact, UpdaterSink **out_sink) {
    if (dir == NULL || artifact == NULL || out_sink == NULL || artifact->size == 0) {
        return ERR_INVALID_ARG;
    }
    // plat_make_dirs creates the parents; the folder itself is private.
    if (plat_make_dirs(dir) != ERR_OK || (plat_mkdir_private(dir) != 0 && !plat_path_exists(dir))) {
        return ERR_IO;
    }
    UpdaterSink *sink = calloc(1, sizeof(*sink));
    if (sink == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    sink->fd = -1;
    sink->artifact = *artifact;
    snprintf(sink->dir, sizeof(sink->dir), "%s", dir);
    uint8_t nonce[8] = {0};
    crypto_random_bytes(nonce, sizeof(nonce));
    char nonce_hex[sizeof(nonce) * 2u + 1u];
    update_hex_encode(nonce, sizeof(nonce), nonce_hex);
    snprintf(sink->tmp_path, sizeof(sink->tmp_path), "%s/partial-%s.tmp", dir, nonce_hex);
    ErrCode err = crypto_sha256_create(&sink->hash);
    if (err == ERR_OK) {
        sink->fd = plat_open(sink->tmp_path, O_WRONLY | O_CREAT | O_EXCL | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC,
                             PLAT_MODE_PRIVATE_FILE);
        err = (sink->fd >= 0) ? ERR_OK : ERR_IO;
    }
    if (err != ERR_OK) {
        updater_sink_abort(&sink);
        return err;
    }
    *out_sink = sink;
    return ERR_OK;
}

ErrCode updater_sink_write(void *ctx, const uint8_t *data, size_t len) {
    UpdaterSink *sink = ctx;
    // The signed size is a hard cap: a hostile server cannot fill the disk.
    if (len > sink->artifact.size - sink->written) {
        return ERR_TOO_LARGE;
    }
    crypto_sha256_update(sink->hash, bytes_make(data, len));
    size_t done = 0;
    while (done < len) {
        ssize_t n = plat_write(sink->fd, &data[done], len - done);
        if (n <= 0) {
            return ERR_IO;
        }
        done += (size_t)n;
    }
    sink->written += len;
    return ERR_OK;
}

void updater_sink_abort(UpdaterSink **sink) {
    if (sink == NULL || *sink == NULL) {
        return;
    }
    UpdaterSink *s = *sink;
    if (s->fd >= 0) {
        plat_close(s->fd);
        s->fd = -1;
        (void)plat_unlink(s->tmp_path);
    }
    crypto_sha256_destroy(&s->hash);
    free(s);
    *sink = NULL;
}

ErrCode updater_sink_finish(UpdaterSink **sink, char *out_path, size_t cap) {
    UpdaterSink *s = *sink;
    uint8_t digest[UPDATE_SHA256_BYTES] = {0};
    crypto_sha256_final(s->hash, digest);
    bool is_match = s->written == s->artifact.size && crypto_bytes_equal(digest, s->artifact.sha256, sizeof(digest));
    bool is_synced = plat_fsync(s->fd) == 0;
    plat_close(s->fd);
    s->fd = -1;
    char hex[UPDATE_SHA256_BYTES * 2u + 1u];
    update_hex_encode(digest, sizeof(digest), hex);
    int written = snprintf(out_path, cap, "%s/%s.%s", s->dir, hex, s->artifact.kind);
    ErrCode err = ERR_OK;
    if (!is_match) {
        err = ERR_INTEGRITY;
    } else if (!is_synced || written <= 0 || (size_t)written >= cap || plat_rename(s->tmp_path, out_path) != 0) {
        err = ERR_IO;
    }
    if (err != ERR_OK) {
        (void)plat_unlink(s->tmp_path);
        out_path[0] = '\0';
    }
    crypto_sha256_destroy(&s->hash);
    free(s);
    *sink = NULL;
    return err;
}

ErrCode updater_download(const UpdaterConfig *cfg, const UpdateArtifact *artifact, char *out_path, size_t cap) {
    if (cfg == NULL || artifact == NULL || out_path == NULL || cap == 0) {
        return ERR_INVALID_ARG;
    }
    UpdaterSink *sink = NULL;
    ErrCode err = updater_sink_open(cfg->download_dir, artifact, &sink);
    if (err != ERR_OK) {
        return err;
    }
    HttpGetOptions opts = {
        .max_body_bytes = artifact->size,
        .timeout_ms = UPDATER_DOWNLOAD_MS,
        .max_redirects = 5,
        .require_https = true,
        .allow_private = cfg->is_mirror,
        .accept = "application/octet-stream",
    };
    err = http_get(str_from_cstr(artifact->url), &opts, updater_sink_write, sink);
    if (err != ERR_OK) {
        updater_sink_abort(&sink);
        return err;
    }
    return updater_sink_finish(&sink, out_path, cap);
}

// ---------------------------------------------------------------------------
// Worker: one job at a time
// ---------------------------------------------------------------------------

struct UpdaterWorker {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    UpdaterConfig cfg;
    UpdaterWakeFn wake_fn;
    void *wake_ctx;
    bool should_stop;
    bool has_job;
    bool is_busy;
    bool has_result;
    UpdaterJobType job;
    UpdateArtifact job_artifact;
    UpdaterResult result;
};

static void updater_run_job(UpdaterWorker *w, UpdaterJobType job, const UpdateArtifact *artifact,
                            UpdaterResult *out) {
    memset(out, 0, sizeof(*out));
    out->type = job;
    switch (job) {
        case UPDATER_JOB_CHECK:
            out->status = updater_check(&w->cfg, (int64_t)time(NULL), &out->check);
            break;
        case UPDATER_JOB_DOWNLOAD:
            out->status = updater_download(&w->cfg, artifact, out->path, sizeof(out->path));
            break;
    }
}

static void *updater_thread_main(void *arg) {
    UpdaterWorker *w = arg;
    UpdaterResult *result = calloc(1, sizeof(*result));
    for (;;) {
        pthread_mutex_lock(&w->lock);
        while (!w->has_job && !w->should_stop) {
            pthread_cond_wait(&w->cond, &w->lock);
        }
        if (w->should_stop || result == NULL) {
            pthread_mutex_unlock(&w->lock);
            break;
        }
        UpdaterJobType job = w->job;
        UpdateArtifact artifact = w->job_artifact;
        w->has_job = false;
        pthread_mutex_unlock(&w->lock);

        updater_run_job(w, job, &artifact, result);

        pthread_mutex_lock(&w->lock);
        w->result = *result;
        w->has_result = true;
        w->is_busy = false;
        pthread_mutex_unlock(&w->lock);
        if (w->wake_fn != NULL) {
            w->wake_fn(w->wake_ctx);
        }
    }
    free(result);
    return NULL;
}

ErrCode updater_worker_start(const UpdaterConfig *cfg, UpdaterWakeFn wake_fn, void *wake_ctx,
                             UpdaterWorker **out_worker) {
    if (cfg == NULL || out_worker == NULL) {
        return ERR_INVALID_ARG;
    }
    UpdaterWorker *w = calloc(1, sizeof(*w));
    if (w == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    w->cfg = *cfg;
    w->wake_fn = wake_fn;
    w->wake_ctx = wake_ctx;
    pthread_mutex_init(&w->lock, NULL);
    pthread_cond_init(&w->cond, NULL);
    if (pthread_create(&w->thread, NULL, updater_thread_main, w) != 0) {
        pthread_cond_destroy(&w->cond);
        pthread_mutex_destroy(&w->lock);
        free(w);
        return ERR_THREAD;
    }
    *out_worker = w;
    return ERR_OK;
}

void updater_worker_stop(UpdaterWorker **worker) {
    if (worker == NULL || *worker == NULL) {
        return;
    }
    UpdaterWorker *w = *worker;
    pthread_mutex_lock(&w->lock);
    w->should_stop = true;
    pthread_cond_signal(&w->cond);
    pthread_mutex_unlock(&w->lock);
    // A running download finishes its current read before the deadline.
    pthread_join(w->thread, NULL);
    pthread_cond_destroy(&w->cond);
    pthread_mutex_destroy(&w->lock);
    free(w);
    *worker = NULL;
}

static bool updater_worker_submit(UpdaterWorker *w, UpdaterJobType job, const UpdateArtifact *artifact) {
    if (w == NULL) {
        return false;
    }
    pthread_mutex_lock(&w->lock);
    bool is_free = !w->is_busy && !w->has_job;
    if (is_free) {
        w->job = job;
        if (artifact != NULL) {
            w->job_artifact = *artifact;
        }
        w->has_job = true;
        w->is_busy = true;
        pthread_cond_signal(&w->cond);
    }
    pthread_mutex_unlock(&w->lock);
    return is_free;
}

bool updater_worker_check(UpdaterWorker *worker) {
    return updater_worker_submit(worker, UPDATER_JOB_CHECK, NULL);
}

bool updater_worker_download(UpdaterWorker *worker, const UpdateArtifact *artifact) {
    return artifact != NULL && updater_worker_submit(worker, UPDATER_JOB_DOWNLOAD, artifact);
}

bool updater_worker_poll(UpdaterWorker *worker, UpdaterResult *out) {
    if (worker == NULL || out == NULL) {
        return false;
    }
    pthread_mutex_lock(&worker->lock);
    bool has = worker->has_result;
    if (has) {
        *out = worker->result;
        worker->has_result = false;
    }
    pthread_mutex_unlock(&worker->lock);
    return has;
}
