#include "media/worker.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/log.h"
#include "core/queue.h"
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "media/avatar.h"
#include "media/cache.h"
#include "core/profile.h"

#define WORKER_JOB_CAPACITY    256u
#define WORKER_RESULT_CAPACITY 256u
// Lets threads notice should_stop while idle or blocked on a full result queue.
#define WORKER_WAIT_MS         100u

struct MediaWorker {
    MediaCache *cache;  // Borrowed; outlives the worker.
    Queue *jobs;
    Queue *results;
    pthread_t threads[MEDIA_WORKER_THREADS];
    size_t thread_count;
    atomic_bool should_stop;
    MediaWakeFn wake_fn;
    void *wake_userdata;
};

void media_job_release(MediaJob *job) {
    if (job == NULL) {
        return;
    }
    bigbuf_free(job->bytes);
    job->bytes = NULL;
}

void media_result_release(MediaResult *result) {
    if (result == NULL || result->err != ERR_OK) {
        return;
    }
    switch (result->type) {
    case MEDIA_JOB_PREPARE_UPLOAD:
    case MEDIA_JOB_PREPARE_MEMORY:
    case MEDIA_JOB_PREPARE_EMOTE:
        bigbuf_free(result->data.prepared.bytes);
        result->data.prepared.bytes = NULL;
        if (result->data.prepared.has_preview) {
            media_image_free(&result->data.prepared.preview);
            result->data.prepared.has_preview = false;
        }
        break;
    case MEDIA_JOB_LOAD_EMOTE:
    case MEDIA_JOB_STORE_EMOTE:
        media_emote_free(&result->data.emote.frames);
        break;
    case MEDIA_JOB_LOAD:
    case MEDIA_JOB_STORE:
        media_image_free(&result->data.loaded.image);
        result->data.loaded.has_image = false;
        break;
    case MEDIA_JOB_READ:
        bigbuf_free(result->data.read.bytes);
        result->data.read.bytes = NULL;
        break;
    case MEDIA_JOB_EXPORT:
        break;
    case MEDIA_JOB_PREPARE_AVATAR:
        bigbuf_free(result->data.avatar_prepared.bytes);
        result->data.avatar_prepared.bytes = NULL;
        media_image_free(&result->data.avatar_prepared.preview);
        break;
    case MEDIA_JOB_LOAD_AVATAR:
    case MEDIA_JOB_STORE_AVATAR:
        media_image_free(&result->data.avatar.image);
        break;
    }
}

// ===========================================================================
// Jobs (run on worker threads)
// ===========================================================================

static ErrCode worker_prepare_bytes(MediaWorker *w, const MediaJob *job, uint8_t *bytes, size_t len,
                                    MediaResult *out) {
    out->data.prepared.channel_id = job->channel_id;
    out->data.prepared.stage_token = job->stage_token;
    Attachment att = {0};
    att.size = len;
    crypto_sha256((ByteSlice){bytes, len}, att.sha256);
    MediaInfo info = {0};
    att.kind = media_classify((ByteSlice){bytes, len}, &info);
    if (info.has_video && info.width <= ATTACH_MAX_DIMENSION && info.height <= ATTACH_MAX_DIMENSION) {
        att.width = (uint16_t)info.width;
        att.height = (uint16_t)info.height;
    }
    att.duration_ms = (att.kind == ATTACH_KIND_AUDIO || att.kind == ATTACH_KIND_VIDEO) ? info.duration_ms : 0;
    attachment_set_name_from_path(&att, str_from_cstr(job->path));
    // The sender sees its own attachment from the cache without downloading it.
    ErrCode err = media_cache_put_trusted(w->cache, att.sha256, (ByteSlice){bytes, len});
    if (err != ERR_OK) {
        LOG_WARN("could not cache an upload: %s", err_str(err));  // Not fatal.
    }
    if (att.kind == ATTACH_KIND_IMAGE || att.kind == ATTACH_KIND_VIDEO) {
        if (media_decode_thumbnail((ByteSlice){bytes, len}, 128u, &out->data.prepared.preview) == ERR_OK) {
            out->data.prepared.has_preview = true;
        }
    }
    if (job->encrypt_e2ee) {
        size_t cipher_cap = e2ee_file_encrypted_size(len);
        if (cipher_cap == 0 || cipher_cap > ATTACH_MAX_BYTES) {
            bigbuf_free(bytes);
            if (out->data.prepared.has_preview) {
                media_image_free(&out->data.prepared.preview);
                out->data.prepared.has_preview = false;
            }
            return ERR_TOO_LARGE;
        }
        uint8_t *cipher = bigbuf_alloc(cipher_cap);
        if (cipher == NULL) {
            bigbuf_free(bytes);
            if (out->data.prepared.has_preview) {
                media_image_free(&out->data.prepared.preview);
                out->data.prepared.has_preview = false;
            }
            return ERR_OUT_OF_MEMORY;
        }
        size_t cipher_len = 0;
        err = e2ee_file_encrypt(bytes_make(bytes, len), att.e2ee.file_key, att.e2ee.file_header,
                                cipher, cipher_cap, &cipher_len);
        bigbuf_free(bytes);
        if (err != ERR_OK) {
            bigbuf_free(cipher);
            if (out->data.prepared.has_preview) {
                media_image_free(&out->data.prepared.preview);
                out->data.prepared.has_preview = false;
            }
            return err;
        }
        att.e2ee.is_encrypted = true;
        att.e2ee.cipher_size = cipher_len;
        crypto_sha256(bytes_make(cipher, cipher_len), att.e2ee.cipher_sha256);
        bytes = cipher;
    }
    memcpy(out->sha256, att.sha256, sizeof(out->sha256));
    out->data.prepared.attachment = att;
    out->data.prepared.bytes = bytes;
    return ERR_OK;
}

static ErrCode worker_prepare_upload(MediaWorker *w, const MediaJob *job, MediaResult *out) {
    uint8_t *bytes = NULL;
    size_t len = 0;
    ErrCode err = media_read_file(job->path, ATTACH_MAX_BYTES, &bytes, &len);
    if (err != ERR_OK) {
        return err;
    }
    return worker_prepare_bytes(w, job, bytes, len, out);
}

static ErrCode worker_prepare_memory(MediaWorker *w, MediaJob *job, MediaResult *out) {
    if (job->bytes == NULL || job->size == 0 || job->size > ATTACH_MAX_BYTES) {
        return ERR_INVALID_ARG;
    }
    uint8_t *bytes = job->bytes;
    size_t len = (size_t)job->size;
    job->bytes = NULL;
    return worker_prepare_bytes(w, job, bytes, len, out);
}

// Thumbnails for pictures; audio and plain files only need to be present.
static ErrCode worker_present(ByteSlice data, AttachKind kind, uint32_t max_side, MediaResult *out) {
    out->data.loaded.kind = kind;
    if (kind != ATTACH_KIND_IMAGE && kind != ATTACH_KIND_VIDEO) {
        return ERR_OK;
    }
    ErrCode err = media_decode_thumbnail(data, max_side, &out->data.loaded.image);
    if (err != ERR_OK) {
        return err;
    }
    out->data.loaded.has_image = true;
    return ERR_OK;
}

static ErrCode worker_load(MediaWorker *w, const MediaJob *job, MediaResult *out) {
    if (job->kind != ATTACH_KIND_IMAGE && job->kind != ATTACH_KIND_VIDEO) {
        // No need to read the whole file just to know it is there.
        out->data.loaded.kind = job->kind;
        return media_cache_has(w->cache, job->sha256, job->size) ? ERR_OK : ERR_NOT_FOUND;
    }
    uint8_t *bytes = NULL;
    size_t len = 0;
    ErrCode err = media_cache_read(w->cache, job->sha256, ATTACH_MAX_BYTES, &bytes, &len);
    if (err == ERR_OK && len != job->size) {
        err = ERR_NOT_FOUND;  // A different size than announced: treat as absent.
    }
    if (err == ERR_OK) {
        err = worker_present((ByteSlice){bytes, len}, job->kind, job->max_side, out);
    }
    bigbuf_free(bytes);
    return err;
}

static ErrCode worker_store(MediaWorker *w, const MediaJob *job, MediaResult *out) {
    if (job->bytes == NULL || job->size == 0 || job->size > ATTACH_MAX_BYTES) {
        return ERR_INVALID_ARG;
    }
    if (job->e2ee.is_encrypted) {
        if (job->e2ee.cipher_size == 0 || job->e2ee.cipher_size > ATTACH_MAX_BYTES) {
            return ERR_INVALID_ARG;
        }
        uint8_t got_sha[ATTACH_SHA256_BYTES];
        crypto_sha256(bytes_make(job->bytes, (size_t)job->e2ee.cipher_size), got_sha);
        if (!attachment_sha_equal(got_sha, job->e2ee.cipher_sha256)) {
            return ERR_INTEGRITY;
        }
        uint8_t *plain = bigbuf_alloc((size_t)job->size);
        if (plain == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        size_t plain_len = 0;
        ErrCode err = e2ee_file_decrypt(bytes_make(job->bytes, (size_t)job->e2ee.cipher_size),
                                        job->e2ee.file_key, job->e2ee.file_header,
                                        plain, (size_t)job->size, &plain_len);
        if (err == ERR_OK && plain_len != (size_t)job->size) {
            err = ERR_INTEGRITY;
        }
        if (err == ERR_OK) {
            err = media_cache_put(w->cache, job->sha256, bytes_make(plain, plain_len));
        }
        if (err == ERR_OK) {
            err = worker_present(bytes_make(plain, plain_len), job->kind, job->max_side, out);
        }
        bigbuf_free(plain);
        return err;
    }
    ByteSlice data = {job->bytes, (size_t)job->size};
    // Downloads are untrusted until their digest matches (media_cache_put).
    ErrCode err = media_cache_put(w->cache, job->sha256, data);
    if (err != ERR_OK) {
        return err;
    }
    return worker_present(data, job->kind, job->max_side, out);
}

static ErrCode worker_read(MediaWorker *w, const MediaJob *job, MediaResult *out) {
    return media_cache_read(w->cache, job->sha256, ATTACH_MAX_BYTES, &out->data.read.bytes,
                            &out->data.read.len);
}

// --- Custom emotes ---------------------------------------------------------

static ErrCode worker_prepare_emote(MediaWorker *w, const MediaJob *job, MediaResult *out) {
    uint8_t *bytes = NULL;
    size_t len = 0;
    // Named even on failure, so the UI can say which emote was refused.
    memcpy(out->data.prepared.emote_name, job->emote_name, sizeof(out->data.prepared.emote_name));
    out->data.prepared.emote_name[EMOJI_MAX_NAME_BYTES] = '\0';
    uint8_t *source = NULL;
    size_t source_len = 0;
    ErrCode err = media_read_file(job->path, EMOTE_MAX_SOURCE_BYTES, &source, &source_len);
    if (err == ERR_TOO_LARGE) {
        out->data.prepared.reject.kind = EMOTE_REJECT_FILE_SIZE;  // Checked before reading.
    }
    if (err != ERR_OK) {
        return err;
    }
    // Scaled and re-encoded to what every client accepts (and checked with
    // their exact decoder), so the upload is the small version.
    err = media_prepare_emote((ByteSlice){source, source_len}, &bytes, &len, &out->data.prepared.reject);
    bigbuf_free(source);
    source = NULL;
    if (err != ERR_OK) {
        return err;
    }
    Attachment att = {0};
    att.size = len;
    att.kind = ATTACH_KIND_IMAGE;
    crypto_sha256((ByteSlice){bytes, len}, att.sha256);
    attachment_set_name_from_path(&att, str_from_cstr(job->path));
    if (media_cache_put_trusted(w->cache, att.sha256, (ByteSlice){bytes, len}) != ERR_OK) {
        LOG_WARN("could not cache an emote upload");  // Not fatal: refetched later.
    }
    memcpy(out->sha256, att.sha256, sizeof(out->sha256));
    out->data.prepared.attachment = att;
    out->data.prepared.bytes = bytes;
    return ERR_OK;
}

static ErrCode worker_load_emote(MediaWorker *w, const MediaJob *job, MediaResult *out) {
    uint8_t *bytes = NULL;
    size_t len = 0;
    ErrCode err = media_cache_read(w->cache, job->sha256, EMOTE_MAX_BYTES, &bytes, &len);
    if (err == ERR_OK && len != job->size) {
        err = ERR_NOT_FOUND;
    }
    if (err == ERR_OK) {
        err = media_decode_emote((ByteSlice){bytes, len}, job->max_side, &out->data.emote.frames);
    }
    bigbuf_free(bytes);
    return err;
}

static ErrCode worker_store_emote(MediaWorker *w, const MediaJob *job, MediaResult *out) {
    if (job->bytes == NULL || job->size == 0 || job->size > EMOTE_MAX_BYTES) {
        return ERR_TOO_LARGE;
    }
    ByteSlice data = {job->bytes, (size_t)job->size};
    ErrCode err = media_cache_put(w->cache, job->sha256, data);  // Digest check.
    if (err != ERR_OK) {
        return err;
    }
    return media_decode_emote(data, job->max_side, &out->data.emote.frames);
}

// --- Avatars (Part 5) ----------------------------------------------------------

// A copy of the square with the circle mask applied (the upload keeps its corners).
static ErrCode worker_avatar_preview(const MediaImage *square, MediaImage *out) {
    size_t bytes = (size_t)square->width * square->height * 4u;  // <= 512 * 512 * 4.
    uint8_t *pixels = bigbuf_alloc(bytes);
    if (pixels == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(pixels, square->pixels, bytes);
    *out = (MediaImage){.pixels = pixels, .width = square->width, .height = square->height};
    media_image_mask_circle(out);
    return ERR_OK;
}

static ErrCode worker_prepare_avatar(MediaWorker *w, const MediaJob *job, MediaResult *out) {
    uint8_t *source = NULL;
    size_t source_len = 0;
    ErrCode err = media_read_file(job->path, AVATAR_MAX_PICK_BYTES, &source, &source_len);
    MediaImage square = {0};
    if (err == ERR_OK) {
        err = media_avatar_crop((ByteSlice){source, source_len}, AVATAR_MAX_PICK_BYTES, AVATAR_MAX_PICK_SIDE,
                                AVATAR_UPLOAD_PX, &square);
    }
    bigbuf_free(source);
    uint8_t *png = NULL;
    size_t png_len = 0;
    if (err == ERR_OK) {
        err = media_encode_png(&square, &png, &png_len);
    }
    if (err == ERR_OK && png_len > AVATAR_MAX_SOURCE_BYTES) {
        err = ERR_TOO_LARGE;  // Cannot happen at 512 px; never upload it anyway.
    }
    if (err == ERR_OK) {
        err = worker_avatar_preview(&square, &out->data.avatar_prepared.preview);
    }
    media_image_free(&square);
    if (err != ERR_OK) {
        bigbuf_free(png);
        return err;
    }
    Attachment att = {0};
    att.size = png_len;
    att.kind = ATTACH_KIND_IMAGE;
    att.width = (uint16_t)AVATAR_UPLOAD_PX;
    att.height = (uint16_t)AVATAR_UPLOAD_PX;
    crypto_sha256((ByteSlice){png, png_len}, att.sha256);
    attachment_set_name(&att, str_from_cstr("avatar.png"));  // Never the picked file's name.
    (void)w;
    memcpy(out->sha256, att.sha256, sizeof(out->sha256));
    out->data.avatar_prepared.attachment = att;
    out->data.avatar_prepared.bytes = png;
    return ERR_OK;
}

// Hub renditions are still decoded as hostile input: cropped square (so the
// mask always fits) and bounded by the large rendition's size.
static ErrCode worker_decode_avatar(ByteSlice data, uint32_t max_side, MediaResult *out) {
    uint32_t px = (max_side > 0 && max_side < AVATAR_LARGE_PX) ? max_side : AVATAR_LARGE_PX;
    ErrCode err = media_avatar_crop(data, AVATAR_MAX_BYTES, AVATAR_LARGE_PX, px, &out->data.avatar.image);
    if (err == ERR_OK) {
        media_image_mask_circle(&out->data.avatar.image);
    }
    return err;
}

static ErrCode worker_load_avatar(MediaWorker *w, const MediaJob *job, MediaResult *out) {
    uint8_t *bytes = NULL;
    size_t len = 0;
    ErrCode err = media_cache_read(w->cache, job->sha256, AVATAR_MAX_BYTES, &bytes, &len);
    if (err == ERR_OK && len != job->size) {
        err = ERR_NOT_FOUND;
    }
    if (err == ERR_OK) {
        err = worker_decode_avatar((ByteSlice){bytes, len}, job->max_side, out);
    }
    bigbuf_free(bytes);
    return err;
}

static ErrCode worker_store_avatar(MediaWorker *w, const MediaJob *job, MediaResult *out) {
    if (job->bytes == NULL || job->size == 0 || job->size > AVATAR_MAX_BYTES) {
        return ERR_TOO_LARGE;
    }
    ByteSlice data = {job->bytes, (size_t)job->size};
    ErrCode err = media_cache_put(w->cache, job->sha256, data);  // Digest check.
    if (err != ERR_OK) {
        return err;
    }
    return worker_decode_avatar(data, job->max_side, out);
}

static void worker_run_job(MediaWorker *w, MediaJob *job, MediaResult *out) {
    out->type = job->type;
    out->is_full_size = job->is_full_size;
    memcpy(out->sha256, job->sha256, sizeof(out->sha256));
    switch (job->type) {
    case MEDIA_JOB_PREPARE_UPLOAD: out->err = worker_prepare_upload(w, job, out); break;
    case MEDIA_JOB_PREPARE_MEMORY: out->err = worker_prepare_memory(w, job, out); break;
    case MEDIA_JOB_LOAD:           out->err = worker_load(w, job, out); break;
    case MEDIA_JOB_STORE:          out->err = worker_store(w, job, out); break;
    case MEDIA_JOB_READ:           out->err = worker_read(w, job, out); break;
    case MEDIA_JOB_EXPORT:         out->err = media_cache_export(w->cache, job->sha256, job->path); break;
    case MEDIA_JOB_PREPARE_EMOTE:  out->err = worker_prepare_emote(w, job, out); break;
    case MEDIA_JOB_LOAD_EMOTE:     out->err = worker_load_emote(w, job, out); break;
    case MEDIA_JOB_STORE_EMOTE:    out->err = worker_store_emote(w, job, out); break;
    case MEDIA_JOB_PREPARE_AVATAR: out->err = worker_prepare_avatar(w, job, out); break;
    case MEDIA_JOB_LOAD_AVATAR:    out->err = worker_load_avatar(w, job, out); break;
    case MEDIA_JOB_STORE_AVATAR:   out->err = worker_store_avatar(w, job, out); break;
    }
}

// Blocks while the result queue is full, so a UI that stops polling slows
// the workers down instead of losing results.
static bool worker_deliver(MediaWorker *w, MediaResult *result) {
    while (!atomic_load(&w->should_stop)) {
        if (queue_push_wait(w->results, result, WORKER_WAIT_MS) == ERR_OK) {
            if (w->wake_fn != NULL) {
                w->wake_fn(w->wake_userdata);
            }
            return true;
        }
    }
    return false;
}

static void *worker_thread_main(void *arg) {
    MediaWorker *w = arg;
    while (!atomic_load(&w->should_stop)) {
        MediaJob job = {0};
        if (queue_pop_wait(w->jobs, &job, WORKER_WAIT_MS) != ERR_OK) {
            continue;
        }
        MediaResult result = {0};
        worker_run_job(w, &job, &result);
        media_job_release(&job);
        if (!worker_deliver(w, &result)) {
            media_result_release(&result);
        }
    }
    return NULL;
}

// ===========================================================================
// Lifecycle
// ===========================================================================

ErrCode media_worker_start(MediaCache *cache, MediaWakeFn wake_fn, void *wake_userdata,
                           MediaWorker **out_worker) {
    if (cache == NULL || out_worker == NULL) {
        return ERR_INVALID_ARG;
    }
    MediaWorker *w = calloc(1, sizeof(*w));
    if (w == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    w->cache = cache;
    w->wake_fn = wake_fn;
    w->wake_userdata = wake_userdata;
    atomic_init(&w->should_stop, false);
    ErrCode err = queue_create(WORKER_JOB_CAPACITY, sizeof(MediaJob), &w->jobs);
    if (err == ERR_OK) {
        err = queue_create(WORKER_RESULT_CAPACITY, sizeof(MediaResult), &w->results);
    }
    for (size_t i = 0; err == ERR_OK && i < MEDIA_WORKER_THREADS; i++) {
        if (pthread_create(&w->threads[i], NULL, worker_thread_main, w) != 0) {
            err = ERR_THREAD;
            break;
        }
        w->thread_count++;
    }
    if (err != ERR_OK) {
        media_worker_stop(&w);
        return err;
    }
    *out_worker = w;
    return ERR_OK;
}

void media_worker_stop(MediaWorker **worker) {
    if (worker == NULL || *worker == NULL) {
        return;
    }
    MediaWorker *w = *worker;
    atomic_store(&w->should_stop, true);
    for (size_t i = 0; i < w->thread_count; i++) {
        pthread_join(w->threads[i], NULL);
    }
    if (w->jobs != NULL) {
        MediaJob job = {0};
        while (queue_try_pop(w->jobs, &job) == ERR_OK) {
            media_job_release(&job);
        }
    }
    if (w->results != NULL) {
        MediaResult result = {0};
        while (queue_try_pop(w->results, &result) == ERR_OK) {
            media_result_release(&result);
        }
    }
    queue_destroy(&w->jobs);
    queue_destroy(&w->results);
    free(w);
    *worker = NULL;
}

ErrCode media_worker_submit(MediaWorker *worker, MediaJob *job) {
    if (worker == NULL || job == NULL) {
        return ERR_INVALID_ARG;
    }
    job->path[sizeof(job->path) - 1u] = '\0';  // Paths are always terminated.
    ErrCode err = queue_try_push(worker->jobs, job);
    if (err == ERR_OK) {
        memset(job, 0, sizeof(*job));
    }
    return err;
}

bool media_worker_poll(MediaWorker *worker, MediaResult *out_result) {
    return worker != NULL && queue_try_pop(worker->results, out_result) == ERR_OK;
}
