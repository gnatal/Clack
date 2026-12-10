#ifndef CLACK_SERVER_HUB_WORKER_H
#define CLACK_SERVER_HUB_WORKER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/profile.h"
#include "crypto/auth.h"
#include "media/avatar.h"
#include "net/protocol.h"

// Background threads for the hub's slow work (Part 5): Argon2id takes tens
// of milliseconds and 64 MiB by design, and decoding an avatar runs FFmpeg.
// Neither may stall the single-threaded poll loop.
//
// A job carries everything the hub needs to finish the request once the
// result comes back (the hub does not keep per-job state): the connection
// it came from is found again by `conn_serial`, and may be gone by then.
//
// Ownership: the worker owns a job after a successful submit; the hub owns
// a result after a successful poll and must call hub_job_release.

#define HUB_WORKER_THREADS 2u
#define HUB_WORKER_QUEUE   64u

typedef struct HubWorker HubWorker;

typedef enum {
    HUB_JOB_HASH_PASSWORD,    // password -> hash (new account or claim).
    HUB_JOB_VERIFY_PASSWORD,  // (hash, password) -> err OK / AUTH_FAILED.
    HUB_JOB_RESET_PASSWORD,   // new password -> hash (reset code already spent).
    HUB_JOB_NORMALIZE_AVATAR, // bytes -> renditions.
    // Part 15: account actions of a signed-in user.
    HUB_JOB_CHANGE_PASSWORD,   // (hash, old password) verified, then new password -> hash.
    HUB_JOB_VERIFY_FOR_ACTION, // (hash, password) -> err; `action` says what follows.
} HubJobType;

// What a HUB_JOB_VERIFY_FOR_ACTION unlocks once the password checks out.
typedef enum {
    HUB_ACTION_DELETE_ACCOUNT,
    HUB_ACTION_TOTP_BEGIN,
    HUB_ACTION_TOTP_DISABLE,
} HubAccountAction;

typedef struct {
    HubJobType type;
    uint64_t conn_serial;
    uint64_t user_id;  // 0 for a new account.
    char user_name[PROTO_MAX_NAME_BYTES + 1];
    // Passwords. SECRET: wiped by hub_job_release and as soon as hashed.
    AuthCost cost;
    char password[PASSWORD_MAX_BYTES + 1];
    size_t password_len;
    char hash[AUTH_PASSWORD_HASH_CHARS];  // VERIFY input, HASH output.
    // Part 15. CHANGE_PASSWORD: the new password (SECRET, wiped after
    // hashing) and its hash (output). VERIFY_FOR_ACTION: the action and,
    // for TOTP_DISABLE, the code to check once the password is right.
    char new_password[PASSWORD_MAX_BYTES + 1];
    size_t new_password_len;
    char new_hash[AUTH_PASSWORD_HASH_CHARS];
    HubAccountAction action;
    uint32_t totp_code;
    // New account through an invite (Part 13): only the code's hash.
    bool has_invite;
    uint8_t invite_hash[AUTH_SECRET_HASH_BYTES];
    // Avatars.
    uint8_t source_sha[ATTACH_SHA256_BYTES];
    uint8_t *bytes;  // NORMALIZE input: owned (bigbuf).
    size_t len;
    // Result.
    ErrCode err;
    AvatarRenditions renditions;  // NORMALIZE output: owned.
} HubJob;

// wake_fd: written (one byte) whenever a result is ready.
ErrCode hub_worker_start(int wake_fd, HubWorker **out_worker);
// Joins the threads; pending jobs and results are released.
void hub_worker_stop(HubWorker **worker);
// Never blocks. ERR_BUSY when the queue is full. On ERR_OK *job is zeroed.
ErrCode hub_worker_submit(HubWorker *worker, HubJob *job);
bool hub_worker_poll(HubWorker *worker, HubJob *out_result);
void hub_job_release(HubJob *job);

#endif
