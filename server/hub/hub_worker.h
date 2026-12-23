#ifndef CLACK_SERVER_HUB_WORKER_H
#define CLACK_SERVER_HUB_WORKER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/profile.h"
#include "crypto/auth.h"
#include "media/avatar_normalize.h"
#include "net/protocol.h"

#define HUB_WORKER_THREADS 2u
#define HUB_WORKER_QUEUE   64u

typedef struct HubWorker HubWorker;

typedef enum {
    HUB_JOB_HASH_PASSWORD,
    HUB_JOB_VERIFY_PASSWORD,
    HUB_JOB_RESET_PASSWORD,
    HUB_JOB_NORMALIZE_AVATAR,
    HUB_JOB_CHANGE_PASSWORD,
    HUB_JOB_VERIFY_FOR_ACTION,
} HubJobType;

typedef enum {
    HUB_ACTION_DELETE_ACCOUNT,
    HUB_ACTION_TOTP_BEGIN,
    HUB_ACTION_TOTP_DISABLE,
} HubAccountAction;

typedef struct {
    HubJobType type;
    uint64_t conn_serial;
    uint64_t user_id;
    char user_name[PROTO_MAX_NAME_BYTES + 1];
    AuthCost cost;
    char password[PASSWORD_MAX_BYTES + 1];
    size_t password_len;
    char hash[AUTH_PASSWORD_HASH_CHARS];
    char new_password[PASSWORD_MAX_BYTES + 1];
    size_t new_password_len;
    char new_hash[AUTH_PASSWORD_HASH_CHARS];
    HubAccountAction action;
    uint32_t totp_code;
    bool has_invite;
    uint8_t invite_hash[AUTH_SECRET_HASH_BYTES];
    uint8_t source_sha[ATTACH_SHA256_BYTES];
    uint8_t *bytes;
    size_t len;
    ErrCode err;
    AvatarRenditions renditions;
} HubJob;

ErrCode hub_worker_start(int wake_fd, HubWorker **out_worker);
void hub_worker_stop(HubWorker **worker);
ErrCode hub_worker_submit(HubWorker *worker, HubJob *job);
bool hub_worker_poll(HubWorker *worker, HubJob *out_result);
void hub_job_release(HubJob *job);

#endif
