#include "db/store.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/log.h"
#include "core/queue.h"

#define STORE_QUEUE_CAPACITY 4096u
#define STORE_RESULT_CAPACITY 16u
#define STORE_POP_WAIT_MS    250u
#define STORE_PUSH_WAIT_MS   100u
#define STORE_MAX_BATCH      256u
#define STORE_MAX_PAGE_ROWS  1000u

typedef enum {
    STORE_CMD_UPSERT_USER,
    STORE_CMD_UPSERT_CHANNEL,
    STORE_CMD_ADD_MEMBER,
    STORE_CMD_INSERT_MESSAGE,
    STORE_CMD_SET_LAST_READ,
    STORE_CMD_SAVE_SESSION,
    STORE_CMD_LOAD_PAGE,
} StoreCommandType;

typedef struct {
    StoreCommandType type;
    union {
        struct {
            uint64_t id;
            char name[DB_MAX_NAME_BYTES + 1];
            size_t name_len;
        } named;  // UPSERT_USER and UPSERT_CHANNEL.
        struct {
            uint64_t channel_id;
            uint64_t user_id;
        } member;
        struct {
            uint64_t id;
            uint64_t channel_id;
            uint64_t author_id;
            int64_t sent_at_ms;
            char *body;  // Owned heap copy (may be empty with an attachment).
            size_t body_len;
            bool has_attachment;
            Attachment attachment;
        } message;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
        } last_read;
        struct {
            DbSession *session;  // Owned; holds a secret, wiped on release.
        } session;
        struct {
            StorePage *page;  // Owned; filled in by the store thread.
        } page;
    } data;
} StoreCommand;

struct Store {
    DbContext *db;
    Queue *commands;
    Queue *results;  // StorePage * items.
    pthread_t thread;
    bool has_thread;
    atomic_bool should_stop;
    StoreWakeFn wake_fn;
    void *wake_userdata;
};

// ===========================================================================
// Pages
// ===========================================================================

void store_page_free(StorePage **page) {
    if (page == NULL || *page == NULL) {
        return;
    }
    free((*page)->rows);
    free((*page)->text);
    free(*page);
    *page = NULL;
}

static StrSlice store_page_slice(const StorePage *page, uint32_t offset, uint32_t len) {
    if ((size_t)offset + len > page->text_len) {
        return str_make("", 0);
    }
    return str_make(&page->text[offset], len);
}

StrSlice store_page_author(const StorePage *page, uint32_t index) {
    if (page == NULL || index >= page->count) {
        return str_make("", 0);
    }
    return store_page_slice(page, page->rows[index].author_offset, page->rows[index].author_len);
}

StrSlice store_page_body(const StorePage *page, uint32_t index) {
    if (page == NULL || index >= page->count) {
        return str_make("", 0);
    }
    return store_page_slice(page, page->rows[index].body_offset, page->rows[index].body_len);
}

// Appends bytes to the page's text block, doubling it as needed.
static bool store_page_append(StorePage *page, StrSlice s, uint32_t *out_offset) {
    if (s.len > UINT32_MAX || page->text_len > UINT32_MAX - s.len) {
        return false;
    }
    size_t needed = page->text_len + s.len;
    if (needed > page->text_cap) {
        size_t cap = (page->text_cap == 0) ? 4096u : page->text_cap;
        while (cap < needed) {
            cap *= 2u;
        }
        char *grown = realloc(page->text, cap);
        if (grown == NULL) {
            return false;
        }
        page->text = grown;
        page->text_cap = cap;
    }
    if (s.len > 0) {
        memcpy(&page->text[page->text_len], s.ptr, s.len);
    }
    *out_offset = (uint32_t)page->text_len;
    page->text_len = needed;
    return true;
}

static void store_page_visit(const DbMessage *msg, void *userdata) {
    StorePage *page = userdata;
    if (page->has_failed || page->count >= page->limit) {
        return;
    }
    StorePageRow *row = &page->rows[page->count];
    row->id = msg->id;
    row->author_id = msg->author_id;
    row->sent_at_ms = msg->sent_at_ms;
    row->author_len = (uint32_t)msg->author_name.len;
    row->body_len = (uint32_t)msg->body.len;
    row->has_attachment = msg->has_attachment;
    if (msg->has_attachment) {
        row->attachment = msg->attachment;
    }
    if (!store_page_append(page, msg->author_name, &row->author_offset) ||
        !store_page_append(page, msg->body, &row->body_offset)) {
        page->has_failed = true;
        return;
    }
    page->count++;
}

static void store_load_page(Store *store, StorePage *page) {
    page->rows = calloc(page->limit, sizeof(StorePageRow));
    if (page->rows == NULL) {
        page->has_failed = true;
        return;
    }
    ErrCode err = db_load_page(store->db, page->channel_id, page->kind, page->anchor_id, page->limit,
                               store_page_visit, page);
    if (err != ERR_OK) {
        page->has_failed = true;
    }
}

// Hands a page to the UI. Waits (in slices) while the result queue is full,
// giving up only on shutdown so no request is silently lost.
static void store_deliver_page(Store *store, StorePage *page) {
    while (!atomic_load(&store->should_stop)) {
        if (queue_push_wait(store->results, &page, STORE_PUSH_WAIT_MS) == ERR_OK) {
            if (store->wake_fn != NULL) {
                store->wake_fn(store->wake_userdata);
            }
            return;
        }
    }
    store_page_free(&page);
}

// ===========================================================================
// Command execution (store thread)
// ===========================================================================

static void store_command_release(StoreCommand *cmd) {
    switch (cmd->type) {
    case STORE_CMD_INSERT_MESSAGE:
        free(cmd->data.message.body);
        cmd->data.message.body = NULL;
        break;
    case STORE_CMD_SAVE_SESSION:
        if (cmd->data.session.session != NULL) {
            memset(cmd->data.session.session, 0, sizeof(DbSession));
            free(cmd->data.session.session);
            cmd->data.session.session = NULL;
        }
        break;
    case STORE_CMD_LOAD_PAGE:
        store_page_free(&cmd->data.page.page);
        break;
    case STORE_CMD_UPSERT_USER:
    case STORE_CMD_UPSERT_CHANNEL:
    case STORE_CMD_ADD_MEMBER:
    case STORE_CMD_SET_LAST_READ:
        break;
    }
}

static int64_t store_wall_clock_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

static ErrCode store_apply_message(Store *store, const StoreCommand *cmd) {
    DbMessage msg = {0};
    msg.id = cmd->data.message.id;
    msg.channel_id = cmd->data.message.channel_id;
    msg.author_id = cmd->data.message.author_id;
    msg.sent_at_ms = cmd->data.message.sent_at_ms;
    msg.body = str_make(cmd->data.message.body, cmd->data.message.body_len);
    msg.has_attachment = cmd->data.message.has_attachment;
    msg.attachment = cmd->data.message.attachment;
    bool is_new = false;
    return db_insert_message(store->db, &msg, store_wall_clock_ms(), &is_new);
}

static StrSlice store_named_slice(const StoreCommand *cmd) {
    return str_make(cmd->data.named.name, cmd->data.named.name_len);
}

static ErrCode store_execute(Store *store, StoreCommand *cmd) {
    switch (cmd->type) {
    case STORE_CMD_UPSERT_USER:
        return db_upsert_user(store->db, cmd->data.named.id, store_named_slice(cmd));
    case STORE_CMD_UPSERT_CHANNEL:
        return db_upsert_channel(store->db, cmd->data.named.id, store_named_slice(cmd));
    case STORE_CMD_ADD_MEMBER:
        return db_insert_member(store->db, cmd->data.member.channel_id, cmd->data.member.user_id);
    case STORE_CMD_INSERT_MESSAGE: return store_apply_message(store, cmd);
    case STORE_CMD_SET_LAST_READ:
        return db_set_last_read(store->db, cmd->data.last_read.channel_id,
                                cmd->data.last_read.message_id);
    case STORE_CMD_SAVE_SESSION:   return db_save_session(store->db, cmd->data.session.session);
    case STORE_CMD_LOAD_PAGE:
        store_load_page(store, cmd->data.page.page);
        store_deliver_page(store, cmd->data.page.page);
        cmd->data.page.page = NULL;  // Ownership moved to the UI.
        return ERR_OK;
    }
    return ERR_INVALID_ARG;
}

static void store_apply(Store *store, StoreCommand *cmd) {
    ErrCode err = store_execute(store, cmd);
    if (err != ERR_OK) {
        LOG_ERROR("local store command %d failed: %s", (int)cmd->type, err_str(err));
    }
    store_command_release(cmd);
}

// Runs `first` plus whatever else is already queued in one transaction.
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
        LOG_ERROR("failed to commit local store batch");
    }
}

static void *store_thread_main(void *arg) {
    Store *store = arg;
    // Keep going after should_stop until the queue is empty: nothing the UI
    // accepted may be lost on a clean shutdown.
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

// ===========================================================================
// Lifecycle
// ===========================================================================

ErrCode store_start(DbContext **db, StoreWakeFn wake_fn, void *wake_userdata, Store **out_store) {
    if (db == NULL || *db == NULL || out_store == NULL) {
        return ERR_INVALID_ARG;
    }
    Store *store = calloc(1, sizeof(*store));
    if (store == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    atomic_init(&store->should_stop, false);
    store->wake_fn = wake_fn;
    store->wake_userdata = wake_userdata;
    ErrCode err = queue_create(STORE_QUEUE_CAPACITY, sizeof(StoreCommand), &store->commands);
    if (err == ERR_OK) {
        err = queue_create(STORE_RESULT_CAPACITY, sizeof(StorePage *), &store->results);
    }
    store->db = *db;
    if (err == ERR_OK && pthread_create(&store->thread, NULL, store_thread_main, store) != 0) {
        err = ERR_THREAD;
    }
    if (err != ERR_OK) {
        queue_destroy(&store->commands);
        queue_destroy(&store->results);
        free(store);
        return err;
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
    StorePage *page = NULL;
    while (queue_try_pop(s->results, &page) == ERR_OK) {
        store_page_free(&page);
    }
    queue_destroy(&s->commands);
    queue_destroy(&s->results);
    db_close(&s->db);
    free(s);
    *store = NULL;
}

// ===========================================================================
// Requests (UI thread)
// ===========================================================================

static ErrCode store_push(Store *store, StoreCommand *cmd) {
    ErrCode err = queue_try_push(store->commands, cmd);
    if (err != ERR_OK) {
        store_command_release(cmd);
    }
    return err;
}

static ErrCode store_push_named(Store *store, StoreCommandType type, uint64_t id, StrSlice name) {
    if (store == NULL || name.len == 0 || name.len > DB_MAX_NAME_BYTES) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = type;
    cmd.data.named.id = id;
    memcpy(cmd.data.named.name, name.ptr, name.len);
    cmd.data.named.name_len = name.len;
    return store_push(store, &cmd);
}

ErrCode store_upsert_user(Store *store, uint64_t id, StrSlice name) {
    return store_push_named(store, STORE_CMD_UPSERT_USER, id, name);
}

ErrCode store_upsert_channel(Store *store, uint64_t id, StrSlice name) {
    return store_push_named(store, STORE_CMD_UPSERT_CHANNEL, id, name);
}

ErrCode store_add_member(Store *store, uint64_t channel_id, uint64_t user_id) {
    if (store == NULL) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_ADD_MEMBER;
    cmd.data.member.channel_id = channel_id;
    cmd.data.member.user_id = user_id;
    return store_push(store, &cmd);
}

ErrCode store_insert_message(Store *store, const DbMessage *msg) {
    bool has_content = msg != NULL && (msg->body.len > 0 || msg->has_attachment);
    if (store == NULL || !has_content || msg->body.len > DB_MAX_BODY_BYTES) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_INSERT_MESSAGE;
    cmd.data.message.body = malloc(msg->body.len + 1);
    if (cmd.data.message.body == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    if (msg->body.len > 0) {
        memcpy(cmd.data.message.body, msg->body.ptr, msg->body.len);
    }
    cmd.data.message.has_attachment = msg->has_attachment;
    if (msg->has_attachment) {
        cmd.data.message.attachment = msg->attachment;
    }
    cmd.data.message.body[msg->body.len] = '\0';
    cmd.data.message.body_len = msg->body.len;
    cmd.data.message.id = msg->id;
    cmd.data.message.channel_id = msg->channel_id;
    cmd.data.message.author_id = msg->author_id;
    cmd.data.message.sent_at_ms = msg->sent_at_ms;
    return store_push(store, &cmd);
}

ErrCode store_set_last_read(Store *store, uint64_t channel_id, uint64_t message_id) {
    if (store == NULL) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_SET_LAST_READ;
    cmd.data.last_read.channel_id = channel_id;
    cmd.data.last_read.message_id = message_id;
    return store_push(store, &cmd);
}

ErrCode store_save_session(Store *store, const DbSession *session) {
    if (store == NULL || session == NULL) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_SAVE_SESSION;
    cmd.data.session.session = malloc(sizeof(DbSession));
    if (cmd.data.session.session == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    *cmd.data.session.session = *session;
    return store_push(store, &cmd);
}

ErrCode store_request_page(Store *store, uint32_t request_id, uint64_t channel_id, DbPageKind kind,
                           uint64_t anchor_id, uint32_t limit) {
    if (store == NULL || channel_id == 0 || limit == 0 || limit > STORE_MAX_PAGE_ROWS) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_LOAD_PAGE;
    cmd.data.page.page = calloc(1, sizeof(StorePage));
    if (cmd.data.page.page == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    StorePage *page = cmd.data.page.page;
    page->request_id = request_id;
    page->channel_id = channel_id;
    page->kind = kind;
    page->anchor_id = anchor_id;
    page->limit = limit;
    return store_push(store, &cmd);
}

bool store_poll_page(Store *store, StorePage **out_page) {
    if (store == NULL || out_page == NULL) {
        return false;
    }
    return queue_try_pop(store->results, out_page) == ERR_OK;
}
