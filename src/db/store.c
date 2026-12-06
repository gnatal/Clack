#include "db/store.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/queue.h"

#define STORE_QUEUE_CAPACITY 4096u
#define STORE_POP_WAIT_MS    250u
#define STORE_MAX_BATCH      256u

typedef enum {
    STORE_CMD_INSERT_MESSAGE,
} StoreCommandType;

typedef struct {
    StoreCommandType type;
    union {
        struct {
            bool is_outgoing;
            char author[DB_MAX_AUTHOR_BYTES + 1];
            size_t author_len;
            char *body;  // Owned heap copy.
            size_t body_len;
            int64_t sent_at_ms;
            int64_t received_at_ms;
        } insert_message;
    } data;
} StoreCommand;

struct Store {
    DbContext *db;
    Queue *commands;
    pthread_t thread;
    bool has_thread;
    atomic_bool should_stop;
};

static void store_command_release(StoreCommand *cmd) {
    switch (cmd->type) {
    case STORE_CMD_INSERT_MESSAGE:
        free(cmd->data.insert_message.body);
        cmd->data.insert_message.body = NULL;
        break;
    }
}

static void store_apply(Store *store, StoreCommand *cmd) {
    switch (cmd->type) {
    case STORE_CMD_INSERT_MESSAGE: {
        DbMessage msg = {0};
        msg.is_outgoing = cmd->data.insert_message.is_outgoing;
        msg.author = str_make(cmd->data.insert_message.author, cmd->data.insert_message.author_len);
        msg.body = str_make(cmd->data.insert_message.body, cmd->data.insert_message.body_len);
        msg.sent_at_ms = cmd->data.insert_message.sent_at_ms;
        msg.received_at_ms = cmd->data.insert_message.received_at_ms;
        if (db_insert_message(store->db, &msg) != ERR_OK) {
            LOG_ERROR("dropping message that failed to persist");
        }
        break;
    }
    }
    store_command_release(cmd);
}

// Writes `first` plus whatever else is already queued in one transaction.
static void store_write_batch(Store *store, StoreCommand *first) {
    bool in_txn = (db_begin(store->db) == ERR_OK);
    store_apply(store, first);
    StoreCommand next = {0};
    for (size_t i = 1; i < STORE_MAX_BATCH; i++) {
        if (queue_try_pop(store->commands, &next) != ERR_OK) {
            break;
        }
        store_apply(store, &next);
    }
    if (in_txn && db_commit(store->db) != ERR_OK) {
        LOG_ERROR("failed to commit message batch");
    }
}

static void *store_thread_main(void *arg) {
    Store *store = arg;
    // Keep going after should_stop until the queue is empty: no message the
    // UI accepted may be lost on a clean shutdown.
    for (;;) {
        StoreCommand cmd = {0};
        ErrCode err = queue_pop_wait(store->commands, &cmd, STORE_POP_WAIT_MS);
        if (err == ERR_OK) {
            store_write_batch(store, &cmd);
        } else if (atomic_load(&store->should_stop)) {
            break;
        }
    }
    return NULL;
}

ErrCode store_start(DbContext **db, Store **out_store) {
    if (db == NULL || *db == NULL || out_store == NULL) {
        return ERR_INVALID_ARG;
    }
    Store *store = calloc(1, sizeof(*store));
    if (store == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    atomic_init(&store->should_stop, false);
    ErrCode err = queue_create(STORE_QUEUE_CAPACITY, sizeof(StoreCommand), &store->commands);
    if (err != ERR_OK) {
        free(store);
        return err;
    }
    store->db = *db;
    if (pthread_create(&store->thread, NULL, store_thread_main, store) != 0) {
        queue_destroy(&store->commands);
        free(store);
        return ERR_THREAD;
    }
    store->has_thread = true;
    *db = NULL;
    *out_store = store;
    return ERR_OK;
}

void store_stop(Store **store) {
    if (store == NULL || *store == NULL) {
        return;
    }
    Store *s = *store;
    atomic_store(&s->should_stop, true);
    if (s->has_thread) {
        pthread_join(s->thread, NULL);
    }
    StoreCommand leftover = {0};
    while (queue_try_pop(s->commands, &leftover) == ERR_OK) {
        store_command_release(&leftover);
    }
    queue_destroy(&s->commands);
    db_close(&s->db);
    free(s);
    *store = NULL;
}

ErrCode store_insert_message(Store *store, const DbMessage *msg) {
    if (store == NULL || msg == NULL || msg->author.len > DB_MAX_AUTHOR_BYTES ||
        msg->body.len == SIZE_MAX) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_INSERT_MESSAGE;
    cmd.data.insert_message.body = malloc(msg->body.len + 1);
    if (cmd.data.insert_message.body == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    if (msg->body.len > 0) {
        memcpy(cmd.data.insert_message.body, msg->body.ptr, msg->body.len);
    }
    cmd.data.insert_message.body[msg->body.len] = '\0';
    cmd.data.insert_message.body_len = msg->body.len;
    if (msg->author.len > 0) {
        memcpy(cmd.data.insert_message.author, msg->author.ptr, msg->author.len);
    }
    cmd.data.insert_message.author_len = msg->author.len;
    cmd.data.insert_message.is_outgoing = msg->is_outgoing;
    cmd.data.insert_message.sent_at_ms = msg->sent_at_ms;
    cmd.data.insert_message.received_at_ms = msg->received_at_ms;

    ErrCode err = queue_try_push(store->commands, &cmd);
    if (err != ERR_OK) {
        store_command_release(&cmd);
    }
    return err;
}
