#ifndef CLACK_CORE_QUEUE_H
#define CLACK_CORE_QUEUE_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

typedef struct Queue Queue;

ErrCode queue_create(size_t capacity, size_t item_size, Queue **out_queue);
void queue_destroy(Queue **queue);

ErrCode queue_try_push(Queue *queue, const void *item);
ErrCode queue_try_pop(Queue *queue, void *out_item);

ErrCode queue_push_wait(Queue *queue, const void *item, uint32_t timeout_ms);
ErrCode queue_pop_wait(Queue *queue, void *out_item, uint32_t timeout_ms);
ErrCode queue_pop_blocking(Queue *queue, void *out_item);
void queue_close(Queue *queue);

size_t queue_count(Queue *queue);

#endif
