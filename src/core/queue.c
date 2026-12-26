#include "core/bigbuf.h"
#include "core/queue.h"

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct Queue {
    pthread_mutex_t mutex;
    pthread_cond_t not_empty;
    pthread_cond_t not_full;
    uint8_t *items;
    size_t capacity;
    size_t item_size;
    size_t head;
    size_t count;
    bool is_closed;
};

ErrCode queue_create(size_t capacity, size_t item_size, Queue **out_queue) {
    if (out_queue == NULL || capacity == 0 || item_size == 0) {
        return ERR_INVALID_ARG;
    }
    if (capacity > SIZE_MAX / item_size) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = ERR_OK;
    Queue *queue = calloc(1, sizeof(*queue));
    if (queue == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    queue->items = bigbuf_alloc(capacity * item_size);
    if (queue->items == NULL) {
        err = ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    queue->capacity = capacity;
    queue->item_size = item_size;
    pthread_mutex_init(&queue->mutex, NULL);
    pthread_cond_init(&queue->not_empty, NULL);
    pthread_cond_init(&queue->not_full, NULL);
    *out_queue = queue;
    queue = NULL;

cleanup:
    if (queue != NULL) {
        bigbuf_free(queue->items);
        free(queue);
    }
    return err;
}

void queue_destroy(Queue **queue) {
    if (queue == NULL || *queue == NULL) {
        return;
    }
    Queue *q = *queue;
    pthread_cond_destroy(&q->not_full);
    pthread_cond_destroy(&q->not_empty);
    pthread_mutex_destroy(&q->mutex);
    bigbuf_free(q->items);
    q->items = NULL;
    free(q);
    *queue = NULL;
}

static void queue_push_locked(Queue *q, const void *item) {
    size_t tail = (q->head + q->count) % q->capacity;
    memcpy(&q->items[tail * q->item_size], item, q->item_size);
    q->count++;
    pthread_cond_signal(&q->not_empty);
}

static void queue_pop_locked(Queue *q, void *out_item) {
    uint8_t *slot = &q->items[q->head * q->item_size];
    memcpy(out_item, slot, q->item_size);
    memset(slot, 0, q->item_size);
    q->head = (q->head + 1) % q->capacity;
    q->count--;
    pthread_cond_signal(&q->not_full);
}

static struct timespec queue_deadline(uint32_t timeout_ms) {
    struct timespec deadline = {0};
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += (time_t)(timeout_ms / 1000u);
    deadline.tv_nsec += (long)(timeout_ms % 1000u) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec += 1;
        deadline.tv_nsec -= 1000000000L;
    }
    return deadline;
}

ErrCode queue_try_push(Queue *queue, const void *item) {
    if (queue == NULL || item == NULL) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = ERR_OK;
    pthread_mutex_lock(&queue->mutex);
    if (queue->count == queue->capacity) {
        err = ERR_QUEUE_FULL;
    } else {
        queue_push_locked(queue, item);
    }
    pthread_mutex_unlock(&queue->mutex);
    return err;
}

ErrCode queue_try_pop(Queue *queue, void *out_item) {
    if (queue == NULL || out_item == NULL) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = ERR_OK;
    pthread_mutex_lock(&queue->mutex);
    if (queue->count == 0) {
        err = ERR_QUEUE_EMPTY;
    } else {
        queue_pop_locked(queue, out_item);
    }
    pthread_mutex_unlock(&queue->mutex);
    return err;
}

ErrCode queue_push_wait(Queue *queue, const void *item, uint32_t timeout_ms) {
    if (queue == NULL || item == NULL) {
        return ERR_INVALID_ARG;
    }
    struct timespec deadline = queue_deadline(timeout_ms);
    ErrCode err = ERR_OK;
    pthread_mutex_lock(&queue->mutex);
    while (queue->count == queue->capacity && !queue->is_closed) {
        int rc = pthread_cond_timedwait(&queue->not_full, &queue->mutex, &deadline);
        if (rc == ETIMEDOUT) {
            err = ERR_TIMEOUT;
            goto cleanup;
        }
    }
    if (queue->is_closed) {
        err = ERR_QUEUE_FULL;
        goto cleanup;
    }
    queue_push_locked(queue, item);

cleanup:
    pthread_mutex_unlock(&queue->mutex);
    return err;
}

ErrCode queue_pop_wait(Queue *queue, void *out_item, uint32_t timeout_ms) {
    if (queue == NULL || out_item == NULL) {
        return ERR_INVALID_ARG;
    }
    struct timespec deadline = queue_deadline(timeout_ms);
    ErrCode err = ERR_OK;
    pthread_mutex_lock(&queue->mutex);
    while (queue->count == 0 && !queue->is_closed) {
        int rc = pthread_cond_timedwait(&queue->not_empty, &queue->mutex, &deadline);
        if (rc == ETIMEDOUT) {
            err = ERR_TIMEOUT;
            goto cleanup;
        }
    }
    if (queue->count == 0) {
        err = ERR_QUEUE_EMPTY;
        goto cleanup;
    }
    queue_pop_locked(queue, out_item);

cleanup:
    pthread_mutex_unlock(&queue->mutex);
    return err;
}

ErrCode queue_pop_blocking(Queue *queue, void *out_item) {
    if (queue == NULL || out_item == NULL) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = ERR_OK;
    pthread_mutex_lock(&queue->mutex);
    while (queue->count == 0 && !queue->is_closed) {
        pthread_cond_wait(&queue->not_empty, &queue->mutex);
    }
    if (queue->count == 0) {
        err = ERR_QUEUE_EMPTY;
    } else {
        queue_pop_locked(queue, out_item);
    }
    pthread_mutex_unlock(&queue->mutex);
    return err;
}

void queue_close(Queue *queue) {
    if (queue == NULL) {
        return;
    }
    pthread_mutex_lock(&queue->mutex);
    queue->is_closed = true;
    pthread_cond_broadcast(&queue->not_empty);
    pthread_cond_broadcast(&queue->not_full);
    pthread_mutex_unlock(&queue->mutex);
}

size_t queue_count(Queue *queue) {
    if (queue == NULL) {
        return 0;
    }
    pthread_mutex_lock(&queue->mutex);
    size_t count = queue->count;
    pthread_mutex_unlock(&queue->mutex);
    return count;
}
