#include "hub_worker.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/bigbuf.h"
#include "core/queue.h"
#include "crypto/crypto.h"

#define HUB_WORKER_WAIT_MS 200u

struct HubWorker {
    Queue *jobs;
    Queue *results;
    int wake_fd;
    atomic_bool should_stop;
    pthread_t threads[HUB_WORKER_THREADS];
    uint32_t thread_count;
};

void hub_job_release(HubJob *job) {
    if (job == NULL) {
        return;
    }
    bigbuf_free(job->bytes);
    job->bytes = NULL;
    media_avatar_renditions_free(&job->renditions);
    crypto_wipe(job, sizeof(*job));
}

static void hub_job_run(HubJob *job) {
    StrSlice password = str_make(job->password, job->password_len);
    switch (job->type) {
    case HUB_JOB_HASH_PASSWORD:
    case HUB_JOB_RESET_PASSWORD:
        job->err = auth_password_hash(password, job->cost, job->hash);
        break;
    case HUB_JOB_VERIFY_PASSWORD:
        job->err = auth_password_verify(job->hash, password);
        break;
    case HUB_JOB_NORMALIZE_AVATAR:
        job->err = media_avatar_normalize(bytes_make(job->bytes, job->len), &job->renditions);
        bigbuf_free(job->bytes);  // The source is not needed any more.
        job->bytes = NULL;
        break;
    case HUB_JOB_VERIFY_FOR_ACTION:
        job->err = auth_password_verify(job->hash, password);
        break;
    case HUB_JOB_CHANGE_PASSWORD:
        // The new password is hashed only once the old one is proven.
        job->err = auth_password_verify(job->hash, password);
        if (job->err == ERR_OK) {
            job->err = auth_password_hash(str_make(job->new_password, job->new_password_len), job->cost,
                                          job->new_hash);
        }
        break;
    }
    crypto_wipe(job->new_password, sizeof(job->new_password));
    job->new_password_len = 0;
    // The password has been used: it never travels back to the hub thread.
    crypto_wipe(job->password, sizeof(job->password));
    job->password_len = 0;
}

static void *hub_worker_main(void *arg) {
    HubWorker *w = arg;
    while (!atomic_load(&w->should_stop)) {
        HubJob job = {0};
        if (queue_pop_wait(w->jobs, &job, HUB_WORKER_WAIT_MS) != ERR_OK) {
            continue;
        }
        hub_job_run(&job);
        ErrCode err = ERR_TIMEOUT;
        while (err != ERR_OK && !atomic_load(&w->should_stop)) {
            err = queue_push_wait(w->results, &job, HUB_WORKER_WAIT_MS);
        }
        if (err != ERR_OK) {
            hub_job_release(&job);
            continue;
        }
        uint8_t byte = 1;
        ssize_t ignored = write(w->wake_fd, &byte, 1);  // A full pipe is already a wake-up.
        (void)ignored;
    }
    return NULL;
}

static void hub_worker_free(HubWorker *w) {
    HubJob job = {0};
    while (w->jobs != NULL && queue_try_pop(w->jobs, &job) == ERR_OK) {
        hub_job_release(&job);
    }
    while (w->results != NULL && queue_try_pop(w->results, &job) == ERR_OK) {
        hub_job_release(&job);
    }
    queue_destroy(&w->jobs);
    queue_destroy(&w->results);
    free(w);
}

ErrCode hub_worker_start(int wake_fd, HubWorker **out_worker) {
    if (out_worker == NULL || wake_fd < 0) {
        return ERR_INVALID_ARG;
    }
    HubWorker *w = calloc(1, sizeof(*w));
    if (w == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    w->wake_fd = wake_fd;
    atomic_init(&w->should_stop, false);
    // Results get as much room as jobs, so a finished job always has a slot
    // unless the hub stopped draining (then the worker waits, see above).
    ErrCode err = queue_create(HUB_WORKER_QUEUE, sizeof(HubJob), &w->jobs);
    if (err == ERR_OK) {
        err = queue_create(HUB_WORKER_QUEUE, sizeof(HubJob), &w->results);
    }
    for (uint32_t i = 0; i < HUB_WORKER_THREADS && err == ERR_OK; i++) {
        if (pthread_create(&w->threads[i], NULL, hub_worker_main, w) != 0) {
            err = ERR_THREAD;
        } else {
            w->thread_count++;
        }
    }
    if (err != ERR_OK) {
        hub_worker_stop(&w);
        return err;
    }
    *out_worker = w;
    return ERR_OK;
}

void hub_worker_stop(HubWorker **worker) {
    if (worker == NULL || *worker == NULL) {
        return;
    }
    HubWorker *w = *worker;
    atomic_store(&w->should_stop, true);
    for (uint32_t i = 0; i < w->thread_count; i++) {
        pthread_join(w->threads[i], NULL);
    }
    hub_worker_free(w);
    *worker = NULL;
}

ErrCode hub_worker_submit(HubWorker *worker, HubJob *job) {
    if (worker == NULL || job == NULL) {
        return ERR_INVALID_ARG;
    }
    if (queue_try_push(worker->jobs, job) != ERR_OK) {
        return ERR_BUSY;
    }
    // Ownership moved: scrub our copy (it may hold a password).
    crypto_wipe(job, sizeof(*job));
    return ERR_OK;
}

bool hub_worker_poll(HubWorker *worker, HubJob *out_result) {
    if (worker == NULL || out_result == NULL) {
        return false;
    }
    return queue_try_pop(worker->results, out_result) == ERR_OK;
}
