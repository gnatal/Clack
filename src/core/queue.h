#ifndef CLACK_CORE_QUEUE_H
#define CLACK_CORE_QUEUE_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

// Bounded, mutex-protected FIFO ring buffer of fixed-size items.
//
// Items are copied in and out by value. If an item carries a heap pointer,
// ownership moves with it: the producer gives it up on a successful push and
// the consumer becomes responsible for freeing it after a successful pop.
//
// The UI thread must only use the non-blocking try_* functions.
typedef struct Queue Queue;

ErrCode queue_create(size_t capacity, size_t item_size, Queue **out_queue);
void queue_destroy(Queue **queue);

ErrCode queue_try_push(Queue *queue, const void *item);  // ERR_QUEUE_FULL if full
ErrCode queue_try_pop(Queue *queue, void *out_item);     // ERR_QUEUE_EMPTY if empty

// Blocking variants for background threads. Return ERR_TIMEOUT on expiry.
ErrCode queue_push_wait(Queue *queue, const void *item, uint32_t timeout_ms);
ErrCode queue_pop_wait(Queue *queue, void *out_item, uint32_t timeout_ms);

size_t queue_count(Queue *queue);

#endif
