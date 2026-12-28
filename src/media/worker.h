#ifndef CLACK_MEDIA_WORKER_H
#define CLACK_MEDIA_WORKER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/avatar_crop.h"
#include "core/emoji_data.h"
#include "core/err.h"
#include "media/decode.h"

#define MEDIA_WORKER_THREADS   2u
#define MEDIA_MAX_PATH_BYTES   1024u
#define MEDIA_AVATAR_PREVIEW_PX 1024u

typedef struct MediaCache MediaCache;
typedef struct MediaWorker MediaWorker;
typedef void (*MediaWakeFn)(void *userdata);

typedef enum {
    MEDIA_JOB_PREPARE_UPLOAD,
    MEDIA_JOB_PREPARE_MEMORY,
    MEDIA_JOB_LOAD,
    MEDIA_JOB_STORE,
    MEDIA_JOB_READ,
    MEDIA_JOB_EXPORT,
    MEDIA_JOB_PREPARE_EMOTE,
    MEDIA_JOB_LOAD_EMOTE,
    MEDIA_JOB_STORE_EMOTE,
    MEDIA_JOB_OPEN_AVATAR,
    MEDIA_JOB_PREPARE_AVATAR,
    MEDIA_JOB_LOAD_AVATAR,
    MEDIA_JOB_STORE_AVATAR,
} MediaJobType;

typedef struct {
    MediaJobType type;
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;
    AttachKind kind;
    uint32_t max_side;
    bool is_full_size;
    bool encrypt_e2ee;
    AttachmentCrypto e2ee;
    uint64_t channel_id;
    uint32_t stage_token;
    char emote_name[EMOJI_MAX_NAME_BYTES + 1];
    AvatarCrop avatar_crop;
    uint32_t avatar_token;
    uint8_t *bytes;
    char path[MEDIA_MAX_PATH_BYTES];
} MediaJob;

typedef struct {
    MediaJobType type;
    ErrCode err;
    uint8_t sha256[ATTACH_SHA256_BYTES];
    bool is_full_size;
    union {
        struct {
            uint64_t channel_id;
            uint32_t stage_token;
            char emote_name[EMOJI_MAX_NAME_BYTES + 1];
            EmoteReject reject;
            Attachment attachment;
            uint8_t *bytes;
            bool has_preview;
            MediaImage preview;
        } prepared;
        struct {
            MediaEmote frames;
        } emote;
        struct {
            AttachKind kind;
            bool has_image;
            MediaImage image;
        } loaded;
        struct {
            uint32_t token;
            uint8_t *bytes;
            size_t len;
            MediaImage preview;
        } avatar_opened;
        struct {
            uint32_t token;
            Attachment attachment;
            uint8_t *bytes;
            MediaImage preview;
        } avatar_prepared;
        struct {
            MediaImage image;
        } avatar;
        struct {
            uint8_t *bytes;
            size_t len;
        } read;
    } data;
} MediaResult;

ErrCode media_worker_start(MediaCache *cache, MediaWakeFn wake_fn, void *wake_userdata,
                           MediaWorker **out_worker);
void media_worker_stop(MediaWorker **worker);

ErrCode media_worker_submit(MediaWorker *worker, MediaJob *job);
bool media_worker_poll(MediaWorker *worker, MediaResult *out_result);

void media_job_release(MediaJob *job);
void media_result_release(MediaResult *result);

#endif
