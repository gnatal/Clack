#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#include "core/queue.h"
#include "test_util.h"

static void test_fifo_order_and_bounds(void) {
    Queue *queue = NULL;
    CHECK(queue_create(3, sizeof(int), &queue) == ERR_OK);
    int out = 0;
    CHECK(queue_try_pop(queue, &out) == ERR_QUEUE_EMPTY);
    for (int i = 1; i <= 3; i++) {
        CHECK(queue_try_push(queue, &i) == ERR_OK);
    }
    int extra = 99;
    CHECK(queue_try_push(queue, &extra) == ERR_QUEUE_FULL);
    CHECK(queue_count(queue) == 3);
    for (int i = 1; i <= 3; i++) {
        CHECK(queue_try_pop(queue, &out) == ERR_OK && out == i);
    }
    for (int round = 0; round < 10; round++) {
        CHECK(queue_try_push(queue, &round) == ERR_OK);
        CHECK(queue_try_pop(queue, &out) == ERR_OK && out == round);
    }
    queue_destroy(&queue);
    CHECK(queue == NULL);
}

static void test_invalid_args_and_timeouts(void) {
    Queue *queue = NULL;
    CHECK(queue_create(0, 4, &queue) == ERR_INVALID_ARG);
    CHECK(queue_create(4, 0, &queue) == ERR_INVALID_ARG);
    CHECK(queue_create(SIZE_MAX, 8, &queue) == ERR_INVALID_ARG);
    CHECK(queue_create(1, sizeof(int), &queue) == ERR_OK);
    int value = 7;
    CHECK(queue_try_push(queue, &value) == ERR_OK);
    CHECK(queue_push_wait(queue, &value, 20) == ERR_TIMEOUT);
    CHECK(queue_try_pop(queue, &value) == ERR_OK);
    CHECK(queue_pop_wait(queue, &value, 20) == ERR_TIMEOUT);
    queue_destroy(&queue);
    queue_destroy(&queue);
}

#define PRODUCED_ITEMS 100000u

static void *producer_main(void *arg) {
    Queue *queue = arg;
    for (uint32_t i = 0; i < PRODUCED_ITEMS; i++) {
        while (queue_push_wait(queue, &i, 1000) != ERR_OK) {
        }
    }
    return NULL;
}

static void test_threaded_producer_consumer(void) {
    Queue *queue = NULL;
    CHECK(queue_create(64, sizeof(uint32_t), &queue) == ERR_OK);
    pthread_t producer;
    CHECK(pthread_create(&producer, NULL, producer_main, queue) == 0);
    bool is_ordered = true;
    for (uint32_t expected = 0; expected < PRODUCED_ITEMS; expected++) {
        uint32_t got = 0;
        if (queue_pop_wait(queue, &got, 5000) != ERR_OK || got != expected) {
            is_ordered = false;
            break;
        }
    }
    pthread_join(producer, NULL);
    CHECK(is_ordered);
    queue_destroy(&queue);
}

static void *closer_main(void *arg) {
    Queue *queue = arg;
    int first = 11;
    int second = 22;
    (void)queue_try_push(queue, &first);
    (void)queue_try_push(queue, &second);
    queue_close(queue);
    return NULL;
}

static void test_blocking_pop_and_close(void) {
    Queue *queue = NULL;
    CHECK(queue_create(4, sizeof(int), &queue) == ERR_OK);
    CHECK(queue_pop_blocking(NULL, NULL) == ERR_INVALID_ARG);
    pthread_t producer;
    CHECK(pthread_create(&producer, NULL, closer_main, queue) == 0);
    int out = 0;
    CHECK(queue_pop_blocking(queue, &out) == ERR_OK && out == 11);
    CHECK(queue_pop_blocking(queue, &out) == ERR_OK && out == 22);
    CHECK(queue_pop_blocking(queue, &out) == ERR_QUEUE_EMPTY);
    CHECK(queue_pop_wait(queue, &out, 100) == ERR_QUEUE_EMPTY);
    pthread_join(producer, NULL);
    queue_close(NULL);
    queue_destroy(&queue);
}

int main(void) {
    RUN_TEST(test_fifo_order_and_bounds);
    RUN_TEST(test_invalid_args_and_timeouts);
    RUN_TEST(test_threaded_producer_consumer);
    RUN_TEST(test_blocking_pop_and_close);
    return test_finish("queue");
}
