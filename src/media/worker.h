#ifndef CLACK_MEDIA_WORKER_H
#define CLACK_MEDIA_WORKER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/emoji_data.h"
#include "core/err.h"
#include "media/decode.h"

// Worker thread pool for everything about media that is too slow for the UI
// thread: reading and hashing files, verifying downloads, writing the disk
// cache and decoding thumbnails (CLAUDE.md §2, "Worker Thread Pool").
//
// The UI thread submits jobs with media_worker_submit (non-blocking) and
// collects results with media_worker_poll. Results never touch AppState;
// the wake callback only says "results are waiting".
//
// Ownership: a job's `bytes` belong to the worker once submitted; a result's
// heap buffers belong to whoever polled it (media_result_release).

#define MEDIA_WORKER_THREADS   2u
#define MEDIA_MAX_PATH_BYTES   1024u

typedef struct MediaCache MediaCache;
typedef struct MediaWorker MediaWorker;
typedef void (*MediaWakeFn)(void *userdata);

typedef enum {
    // Read a file the user picked, hash and classify it, copy it into the
    // cache, and return an Attachment plus the bytes to upload.
    MEDIA_JOB_PREPARE_UPLOAD,
    // Hash, classify, cache, and optionally E2EE-encrypt an in-memory buffer
    // (used for snippets and forwarding cached attachments).
    MEDIA_JOB_PREPARE_MEMORY,
    // Make a cached blob displayable: a thumbnail for images and videos,
    // just "present" for audio and other files. ERR_NOT_FOUND when the blob
    // is not cached yet (the caller then fetches it from the hub).
    MEDIA_JOB_LOAD,
    // Verify downloaded bytes against their digest, cache them, then LOAD.
    MEDIA_JOB_STORE,
    // Read a cached blob into memory (for the player).
    MEDIA_JOB_READ,
    // Copy a cached blob to a path the user chose in a save dialog.
    MEDIA_JOB_EXPORT,
    // Part 4, custom emotes. PREPARE: read a picked file, check it decodes
    // as an emote within the limits, cache it, return it for upload.
    // LOAD: decode a cached emote (ERR_NOT_FOUND when not cached).
    // STORE: verify downloaded bytes, cache them, then decode.
    MEDIA_JOB_PREPARE_EMOTE,
    MEDIA_JOB_LOAD_EMOTE,
    MEDIA_JOB_STORE_EMOTE,
    // Part 5, avatars. PREPARE: read a picked photo, crop it square, shrink
    // it to AVATAR_UPLOAD_PX and re-encode it as PNG (dropping its EXIF), for
    // upload; also returns a circle-masked preview. LOAD / STORE: like the
    // emote jobs, for a hub rendition, decoded square and circle-masked.
    MEDIA_JOB_PREPARE_AVATAR,
    MEDIA_JOB_LOAD_AVATAR,
    MEDIA_JOB_STORE_AVATAR,
} MediaJobType;

typedef struct {
    MediaJobType type;
    uint8_t sha256[ATTACH_SHA256_BYTES];  // Unused by PREPARE_UPLOAD.
    uint64_t size;                        // Expected blob size (LOAD/STORE/READ).
    AttachKind kind;                      // How to present it (LOAD/STORE).
    uint32_t max_side;                    // Thumbnail bound (LOAD/STORE).
    bool is_full_size;                    // LOAD for the full-window viewer (echoed in the result).
    bool encrypt_e2ee;                    // PREPARE_UPLOAD: encrypt blob client-side (Part 9).
    AttachmentCrypto e2ee;                // STORE: decrypt downloaded E2EE blob before caching.
    uint64_t channel_id;                  // PREPARE_UPLOAD: where to post it.
    uint32_t stage_token;                 // PREPARE_UPLOAD: staged tray slot identifier.
    char emote_name[EMOJI_MAX_NAME_BYTES + 1];  // PREPARE_EMOTE.
    uint8_t *bytes;                       // STORE: owned (bigbuf), `size` bytes.
    char path[MEDIA_MAX_PATH_BYTES];      // PREPARE_UPLOAD source / EXPORT target.
} MediaJob;

typedef struct {
    MediaJobType type;
    ErrCode err;
    uint8_t sha256[ATTACH_SHA256_BYTES];
    bool is_full_size;  // Copied from the job.
    union {
        struct {
            uint64_t channel_id;
            uint32_t stage_token;
            char emote_name[EMOJI_MAX_NAME_BYTES + 1];  // PREPARE_EMOTE only.
            EmoteReject reject;  // PREPARE_EMOTE failures: which limit was broken.
            Attachment attachment;
            uint8_t *bytes;  // Owned (bigbuf), attachment.size bytes.
            bool has_preview;
            MediaImage preview;  // Owned when has_preview (PREPARE_UPLOAD).
        } prepared;  // PREPARE_UPLOAD, PREPARE_MEMORY, and PREPARE_EMOTE.
        struct {
            MediaEmote frames;  // Owned.
        } emote;  // LOAD_EMOTE and STORE_EMOTE.
        struct {
            AttachKind kind;
            bool has_image;
            MediaImage image;  // Owned when has_image.
        } loaded;              // LOAD and STORE.
        struct {
            Attachment attachment;
            uint8_t *bytes;      // Owned (bigbuf): the PNG to upload.
            MediaImage preview;  // Owned: circle-masked, AVATAR_UPLOAD_PX square.
        } avatar_prepared;       // PREPARE_AVATAR.
        struct {
            MediaImage image;    // Owned: circle-masked square.
        } avatar;                // LOAD_AVATAR and STORE_AVATAR.
        struct {
            uint8_t *bytes;    // Owned (bigbuf).
            size_t len;
        } read;
    } data;
} MediaResult;

ErrCode media_worker_start(MediaCache *cache, MediaWakeFn wake_fn, void *wake_userdata,
                           MediaWorker **out_worker);
// Joins the threads and frees every queued job and unclaimed result.
void media_worker_stop(MediaWorker **worker);

// On ERR_OK the job (and its bytes) belongs to the worker and *job is zeroed.
// ERR_QUEUE_FULL when the pool is saturated: the caller keeps ownership.
ErrCode media_worker_submit(MediaWorker *worker, MediaJob *job);
bool media_worker_poll(MediaWorker *worker, MediaResult *out_result);

void media_job_release(MediaJob *job);
void media_result_release(MediaResult *result);

#endif
