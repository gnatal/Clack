#include "db/store.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/emoji_data.h"
#include "core/log.h"
#include "core/queue.h"
#include "core/slab_ring.h"

#define STORE_QUEUE_CAPACITY 4096u
#define STORE_TEXT_SLAB_BYTES (64u * 1024u)
#define STORE_RESULT_CAPACITY 16u
#define STORE_PUSH_WAIT_MS   100u
#define STORE_MAX_BATCH      256u
#define STORE_MAX_PAGE_ROWS  1000u
#define STORE_MAX_PAGE_REACTIONS 20000u

typedef enum {
    STORE_CMD_UPSERT_USER,
    STORE_CMD_UPSERT_CHANNEL,
    STORE_CMD_ADD_MEMBER,
    STORE_CMD_INSERT_MESSAGE,
    STORE_CMD_REPLACE_MESSAGE,
    STORE_CMD_SET_LAST_READ,
    STORE_CMD_SAVE_SESSION,
    STORE_CMD_LOAD_PAGE,
    STORE_CMD_UPSERT_EMOTE,
    STORE_CMD_DELETE_EMOTE,
    STORE_CMD_APPLY_REACTION,
    STORE_CMD_SET_PROFILE,
    STORE_CMD_UPSERT_DM,
    STORE_CMD_UPSERT_GROUP_DM,
    STORE_CMD_SET_PEER_IDENTITY,
    STORE_CMD_DELETE_CHANNEL,
    STORE_CMD_DELETE_MEMBER,
    STORE_CMD_DISMISS_KEY_NOTICE,
    STORE_CMD_SAVE_SENDER_KEY,
    STORE_CMD_SAVE_DM_REPLAY,
    STORE_CMD_EDIT_MESSAGE,
    STORE_CMD_DELETE_MESSAGE,
    STORE_CMD_MODERATE_MESSAGE,
    STORE_CMD_FOLLOW_THREAD,
    STORE_CMD_SAVE_DRAFT,
    STORE_CMD_OUTBOX_ENQUEUE,
    STORE_CMD_OUTBOX_REMOVE,
    STORE_CMD_SET_PIN,
    STORE_CMD_CLEAR_PINS,
    STORE_CMD_UPSERT_BOOKMARK,
    STORE_CMD_DELETE_BOOKMARK,
    STORE_CMD_CLEAR_BOOKMARKS,
    STORE_CMD_UPSERT_REMINDER,
    STORE_CMD_DELETE_REMINDER,
    STORE_CMD_CLEAR_REMINDERS,
    STORE_CMD_UPSERT_SCHEDULED_DRAFT,
    STORE_CMD_DELETE_SCHEDULED_DRAFT,
    STORE_CMD_SET_PERSONAL_SYNC_VER,
    STORE_CMD_SET_CHANNEL_PREFS,
    STORE_CMD_ADD_ACTIVITY,
    STORE_CMD_MARK_ACTIVITY_READ,
    STORE_CMD_ADD_MOD_WARNING,
    STORE_CMD_DELETE_MOD_WARNING,
} StoreCommandType;

typedef struct {
    StoreCommandType type;
    union {
        struct {
            uint64_t id;
            char name[DB_MAX_NAME_BYTES + 1];
            size_t name_len;
        } named;
        struct {
            uint64_t channel_id;
            uint64_t user_id;
        } member;
        struct {
            uint64_t id;
            uint64_t channel_id;
            uint64_t author_id;
            int64_t sent_at_ms;
            char *body;
            size_t body_len;
            SlabRing *slab;
            uint32_t slab_offset;
            bool has_attachment;
            Attachment *attachment;
            uint64_t parent_id;
            bool broadcast_to_channel;
            int64_t edited_at_ms;
            bool is_deleted;
        } message;
        struct {
            uint64_t message_id;
            uint64_t author_id;
            int64_t edited_at_ms;
            char *body;
            size_t body_len;
        } edit_msg;
        struct {
            uint64_t message_id;
            uint64_t author_id;
        } delete_msg;
        struct {
            uint64_t channel_id;
            uint64_t parent_id;
            bool follow;
        } follow_thread;
        struct {
            uint64_t channel_id;
            uint64_t parent_id;
            char *body;
            size_t body_len;
            int64_t updated_at_ms;
        } draft;
        struct {
            uint64_t channel_id;
            uint64_t parent_id;
            bool broadcast_to_channel;
            uint8_t msg_kind;
            uint64_t target_message_id;
            uint64_t client_nonce;
            char *body;
            size_t body_len;
            int64_t created_at_ms;
        } outbox;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
        } last_read;
        struct {
            DbPin pin;
            bool is_pinned;
        } pin;
        struct {
            DbSession *session;
        } session;
        struct {
            StorePage *page;
        } page;
        struct {
            DbProfile *profile;
        } profile;
        struct {
            DbPeerIdentity *peer;
        } peer_id;
        struct {
            DbSenderKey key;
            int64_t installed_at_ms;
        } sender_key;
        struct {
            uint64_t replay_key;
            uint64_t message_id;
        } dm_replay;
        struct {
            uint64_t id;
            uint64_t creator_id;
            char name[DB_MAX_NAME_BYTES + 1];
            uint8_t sha256[ATTACH_SHA256_BYTES];
            uint64_t size;
        } emote;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            uint64_t user_id;
            uint64_t seq;
            char name[DB_MAX_NAME_BYTES + 1];
            bool is_active;
        } reaction;
        struct {
            DbBookmark *bookmark;
        } bookmark;
        struct {
            DbReminder *reminder;
        } reminder;
        struct {
            DbScheduledDraft *draft;
        } scheduled_draft;
        struct {
            uint64_t id;
        } prod_id;
        DbChannelPrefs channel_prefs;
        struct {
            DbActivity *activity;
        } activity;
        struct {
            DbModWarning *warning;
        } mod_warning;
    } data;
} StoreCommand;

struct Store {
    DbContext *db;
    Queue *commands;
    Queue *results;
    SlabRing *text_slab;
    pthread_t thread;
    bool has_thread;
    atomic_bool should_stop;
    StoreWakeFn wake_fn;
    void *wake_userdata;
};

void store_page_free(StorePage **page) {
    if (page == NULL || *page == NULL) {
        return;
    }
    free((*page)->rows);
    free((*page)->text);
    free((*page)->reactions);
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
    row->channel_id = msg->channel_id;
    row->author_id = msg->author_id;
    row->sent_at_ms = msg->sent_at_ms;
    row->author_len = (uint32_t)msg->author_name.len;
    row->body_len = (uint32_t)msg->body.len;
    row->has_attachment = msg->has_attachment;
    row->parent_id = msg->parent_id;
    row->broadcast_to_channel = msg->broadcast_to_channel;
    row->reply_count = msg->reply_count;
    row->last_reply_at_ms = msg->last_reply_at_ms;
    row->edited_at_ms = msg->edited_at_ms;
    row->is_deleted = msg->is_deleted;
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

static void store_reaction_visit(const DbReactionSummary *r, void *userdata) {
    StorePage *page = userdata;
    if (page->has_failed || page->reaction_count >= STORE_MAX_PAGE_REACTIONS || r->name.len > DB_MAX_NAME_BYTES) {
        return;
    }
    if (page->reaction_count == page->reaction_cap) {
        uint32_t cap = (page->reaction_cap == 0) ? 64u : page->reaction_cap * 2u;
        StoreReactionRow *grown = realloc(page->reactions, (size_t)cap * sizeof(StoreReactionRow));
        if (grown == NULL) {
            page->has_failed = true;
            return;
        }
        page->reactions = grown;
        page->reaction_cap = cap;
    }
    StoreReactionRow *row = &page->reactions[page->reaction_count++];
    memset(row, 0, sizeof(*row));
    row->message_id = r->message_id;
    memcpy(row->name, r->name.ptr, r->name.len);
    row->count = r->count;
    row->is_mine = r->is_mine;
}

static void store_load_page_reactions(Store *store, StorePage *page) {
    if (!page->is_reactions_only) {
        if (page->count == 0) {
            return;
        }
        page->first_id = page->rows[0].id;
        page->last_id = page->rows[page->count - 1u].id;
    }
    ErrCode err = db_load_reactions(store->db, page->channel_id, page->first_id, page->last_id,
                                    page->self_user_id, store_reaction_visit, page);
    if (err != ERR_OK) {
        page->has_failed = true;
    }
}

static void store_load_search(Store *store, StorePage *page) {
    page->rows = calloc(page->limit, sizeof(StorePageRow));
    if (page->rows == NULL) {
        page->has_failed = true;
        return;
    }
    SearchQuery sq = {0};
    sq.file_kind_filter = -1;
    ErrCode err = ERR_OK;
    if (page->query_len > 0) {
        err = search_query_parse(str_make(page->query, page->query_len), &sq);
    } else if (!page->is_files_list) {
        err = ERR_INVALID_ARG;
    }
    if (err == ERR_OK) {
        sq.sort = page->search_sort;
        if (page->search_files_only || page->is_files_list) {
            sq.has_file = true;
        }
        sq.file_kind_filter = page->file_kind_filter;
        err = page->is_files_list
                  ? db_list_files(store->db, &sq, page->limit, store_page_visit, page)
                  : db_search_messages_structured(store->db, &sq, page->limit, store_page_visit, page);
    }
    if (err != ERR_OK) {
        page->has_failed = true;
    }
}

static void store_load_pin_or_cursor(Store *store, StorePage *page) {
    if (page->is_read_cursor) {
        ErrCode err = db_set_read_cursor(store->db, page->channel_id, page->last_read_id);
        if (err == ERR_OK) {
            err = db_count_unread(store->db, page->channel_id, page->last_read_id, page->self_user_id,
                                  &page->unread_count);
        }
        page->has_failed = (err != ERR_OK);
        return;
    }
    page->rows = calloc(page->limit, sizeof(StorePageRow));
    if (page->rows == NULL ||
        db_load_pinned_messages(store->db, page->channel_id, page->limit, store_page_visit, page) != ERR_OK) {
        page->has_failed = true;
    }
}

static void store_load_page(Store *store, StorePage *page) {
    if (page->is_pins || page->is_read_cursor) {
        store_load_pin_or_cursor(store, page);
        return;
    }
    if (page->is_search || page->is_files_list) {
        store_load_search(store, page);
        return;
    }
    if (page->is_threads_list) {
        page->rows = calloc(page->limit, sizeof(StorePageRow));
        if (page->rows == NULL) {
            page->has_failed = true;
            return;
        }
        ErrCode err = db_load_threads(store->db, page->self_user_id, page->limit,
                                      store_page_visit, page);
        if (err != ERR_OK) {
            page->has_failed = true;
        }
        return;
    }
    if (page->is_thread) {
        page->rows = calloc(page->limit, sizeof(StorePageRow));
        if (page->rows == NULL) {
            page->has_failed = true;
            return;
        }
        ErrCode err = db_load_thread_replies(store->db, page->channel_id, page->parent_id,
                                             page->limit, store_page_visit, page);
        if (err != ERR_OK) {
            page->has_failed = true;
        } else {
            store_load_page_reactions(store, page);
        }
        return;
    }
    if (!page->is_reactions_only) {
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
    if (!page->has_failed) {
        store_load_page_reactions(store, page);
    }
}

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

static void store_command_release(StoreCommand *cmd) {
    switch (cmd->type) {
    case STORE_CMD_INSERT_MESSAGE:
    case STORE_CMD_REPLACE_MESSAGE:
        if (cmd->data.message.slab != NULL) {
            slab_ring_release(cmd->data.message.slab, cmd->data.message.slab_offset);
            cmd->data.message.slab = NULL;
            cmd->data.message.slab_offset = SLAB_RING_INVALID_OFFSET;
        } else {
            free(cmd->data.message.body);
        }
        cmd->data.message.body = NULL;
        free(cmd->data.message.attachment);
        cmd->data.message.attachment = NULL;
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
    case STORE_CMD_SET_PROFILE:
        free(cmd->data.profile.profile);
        cmd->data.profile.profile = NULL;
        break;
    case STORE_CMD_SET_PEER_IDENTITY:
        free(cmd->data.peer_id.peer);
        cmd->data.peer_id.peer = NULL;
        break;
    case STORE_CMD_SAVE_SENDER_KEY:
        memset(&cmd->data.sender_key, 0, sizeof(cmd->data.sender_key));
        break;
    case STORE_CMD_EDIT_MESSAGE:
        free(cmd->data.edit_msg.body);
        cmd->data.edit_msg.body = NULL;
        break;
    case STORE_CMD_SAVE_DRAFT:
        free(cmd->data.draft.body);
        cmd->data.draft.body = NULL;
        break;
    case STORE_CMD_OUTBOX_ENQUEUE:
        free(cmd->data.outbox.body);
        cmd->data.outbox.body = NULL;
        break;
    case STORE_CMD_UPSERT_BOOKMARK:
        free(cmd->data.bookmark.bookmark);
        cmd->data.bookmark.bookmark = NULL;
        break;
    case STORE_CMD_UPSERT_REMINDER:
        free(cmd->data.reminder.reminder);
        cmd->data.reminder.reminder = NULL;
        break;
    case STORE_CMD_ADD_ACTIVITY:
        free(cmd->data.activity.activity);
        cmd->data.activity.activity = NULL;
        break;
    case STORE_CMD_ADD_MOD_WARNING:
        if (cmd->data.mod_warning.warning != NULL) {
            memset(cmd->data.mod_warning.warning, 0, sizeof(DbModWarning));
            free(cmd->data.mod_warning.warning);
            cmd->data.mod_warning.warning = NULL;
        }
        break;
    case STORE_CMD_UPSERT_SCHEDULED_DRAFT:
        free(cmd->data.scheduled_draft.draft);
        cmd->data.scheduled_draft.draft = NULL;
        break;
    case STORE_CMD_DELETE_MESSAGE:
    case STORE_CMD_MODERATE_MESSAGE:
    case STORE_CMD_FOLLOW_THREAD:
    case STORE_CMD_SAVE_DM_REPLAY:
    case STORE_CMD_OUTBOX_REMOVE:
    case STORE_CMD_DELETE_CHANNEL:
    case STORE_CMD_DELETE_MEMBER:
    case STORE_CMD_DISMISS_KEY_NOTICE:
    case STORE_CMD_UPSERT_USER:
    case STORE_CMD_UPSERT_CHANNEL:
    case STORE_CMD_ADD_MEMBER:
    case STORE_CMD_UPSERT_DM:
    case STORE_CMD_UPSERT_GROUP_DM:
    case STORE_CMD_SET_LAST_READ:
    case STORE_CMD_UPSERT_EMOTE:
    case STORE_CMD_DELETE_EMOTE:
    case STORE_CMD_APPLY_REACTION:
    case STORE_CMD_SET_PIN:
    case STORE_CMD_CLEAR_PINS:
    case STORE_CMD_DELETE_BOOKMARK:
    case STORE_CMD_CLEAR_BOOKMARKS:
    case STORE_CMD_DELETE_REMINDER:
    case STORE_CMD_CLEAR_REMINDERS:
    case STORE_CMD_DELETE_SCHEDULED_DRAFT:
    case STORE_CMD_SET_PERSONAL_SYNC_VER:
    case STORE_CMD_SET_CHANNEL_PREFS:
    case STORE_CMD_MARK_ACTIVITY_READ:
    case STORE_CMD_DELETE_MOD_WARNING:
        break;
    }
}

static int64_t store_wall_clock_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

static void store_build_db_message(const StoreCommand *cmd, DbMessage *out) {
    memset(out, 0, sizeof(*out));
    out->id = cmd->data.message.id;
    out->channel_id = cmd->data.message.channel_id;
    out->author_id = cmd->data.message.author_id;
    out->sent_at_ms = cmd->data.message.sent_at_ms;
    out->body = str_make(cmd->data.message.body, cmd->data.message.body_len);
    out->has_attachment = cmd->data.message.has_attachment && cmd->data.message.attachment != NULL;
    if (out->has_attachment) {
        out->attachment = *cmd->data.message.attachment;
    }
    out->parent_id = cmd->data.message.parent_id;
    out->broadcast_to_channel = cmd->data.message.broadcast_to_channel;
    out->edited_at_ms = cmd->data.message.edited_at_ms;
    out->is_deleted = cmd->data.message.is_deleted;
}

static ErrCode store_apply_message(Store *store, const StoreCommand *cmd) {
    DbMessage msg = {0};
    store_build_db_message(cmd, &msg);
    bool is_new = false;
    return db_insert_message(store->db, &msg, store_wall_clock_ms(), &is_new);
}

static ErrCode store_apply_replace_message(Store *store, const StoreCommand *cmd) {
    DbMessage msg = {0};
    store_build_db_message(cmd, &msg);
    return db_replace_message(store->db, &msg, NULL);
}

static ErrCode store_apply_moderation(Store *store, uint64_t message_id) {
    bool found = false;
    uint64_t author_id = 0;
    uint64_t parent_id = 0;
    bool is_deleted = false;
    ErrCode err = db_get_message_info(store->db, message_id, &found, &author_id, &parent_id, &is_deleted);
    if (err != ERR_OK || !found || is_deleted || author_id == 0) {
        return err;
    }
    return db_delete_message(store->db, message_id, author_id, NULL);
}

static ErrCode store_apply_emote(Store *store, const StoreCommand *cmd) {
    DbEmote emote = {
        .id = cmd->data.emote.id,
        .creator_id = cmd->data.emote.creator_id,
        .name = str_from_cstr(cmd->data.emote.name),
        .sha256 = cmd->data.emote.sha256,
        .size = cmd->data.emote.size,
    };
    return db_upsert_emote(store->db, &emote);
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
    case STORE_CMD_UPSERT_DM:
        return db_upsert_dm(store->db, cmd->data.member.channel_id, cmd->data.member.user_id);
    case STORE_CMD_UPSERT_GROUP_DM:
        return db_upsert_group_dm(store->db, cmd->data.member.channel_id);
    case STORE_CMD_INSERT_MESSAGE:  return store_apply_message(store, cmd);
    case STORE_CMD_REPLACE_MESSAGE: return store_apply_replace_message(store, cmd);
    case STORE_CMD_SET_LAST_READ:
        return db_set_last_read(store->db, cmd->data.last_read.channel_id,
                                cmd->data.last_read.message_id);
    case STORE_CMD_SAVE_SESSION:   return db_save_session(store->db, cmd->data.session.session);
    case STORE_CMD_SET_PROFILE:    return db_set_profile(store->db, cmd->data.profile.profile);
    case STORE_CMD_SET_PEER_IDENTITY:
        return db_set_peer_identity(store->db, cmd->data.peer_id.peer);
    case STORE_CMD_UPSERT_EMOTE:   return store_apply_emote(store, cmd);
    case STORE_CMD_DELETE_EMOTE:   return db_delete_emote(store->db, cmd->data.emote.id);
    case STORE_CMD_APPLY_REACTION:
        return db_apply_reaction(store->db, cmd->data.reaction.channel_id, cmd->data.reaction.message_id,
                                 cmd->data.reaction.user_id, str_from_cstr(cmd->data.reaction.name),
                                 cmd->data.reaction.is_active, cmd->data.reaction.seq);
    case STORE_CMD_DELETE_CHANNEL: return db_delete_channel(store->db, cmd->data.member.channel_id);
    case STORE_CMD_DISMISS_KEY_NOTICE: return db_dismiss_key_notice(store->db, cmd->data.member.channel_id);
    case STORE_CMD_DELETE_MEMBER:
        return db_delete_member(store->db, cmd->data.member.channel_id, cmd->data.member.user_id);
    case STORE_CMD_SAVE_SENDER_KEY:
        return db_save_sender_key(store->db, &cmd->data.sender_key.key, cmd->data.sender_key.installed_at_ms);
    case STORE_CMD_SAVE_DM_REPLAY:
        return db_save_dm_replay(store->db, cmd->data.dm_replay.replay_key, cmd->data.dm_replay.message_id);
    case STORE_CMD_EDIT_MESSAGE:
        return db_edit_message(store->db, cmd->data.edit_msg.message_id, cmd->data.edit_msg.author_id,
                               str_make(cmd->data.edit_msg.body, cmd->data.edit_msg.body_len),
                               cmd->data.edit_msg.edited_at_ms, NULL);
    case STORE_CMD_DELETE_MESSAGE:
        return db_delete_message(store->db, cmd->data.delete_msg.message_id,
                                 cmd->data.delete_msg.author_id, NULL);
    case STORE_CMD_MODERATE_MESSAGE:
        return store_apply_moderation(store, cmd->data.delete_msg.message_id);
    case STORE_CMD_FOLLOW_THREAD:
        return db_follow_thread(store->db, cmd->data.follow_thread.channel_id,
                                cmd->data.follow_thread.parent_id, cmd->data.follow_thread.follow);
    case STORE_CMD_SAVE_DRAFT:
        return db_save_draft(store->db, cmd->data.draft.channel_id, cmd->data.draft.parent_id,
                             str_make(cmd->data.draft.body != NULL ? cmd->data.draft.body : "",
                                      cmd->data.draft.body_len),
                             cmd->data.draft.updated_at_ms);
    case STORE_CMD_OUTBOX_ENQUEUE: {
        DbOutboxItem item = {
            .channel_id = cmd->data.outbox.channel_id,
            .parent_id = cmd->data.outbox.parent_id,
            .broadcast_to_channel = cmd->data.outbox.broadcast_to_channel,
            .msg_kind = cmd->data.outbox.msg_kind,
            .target_message_id = cmd->data.outbox.target_message_id,
            .client_nonce = cmd->data.outbox.client_nonce,
            .body = str_make(cmd->data.outbox.body != NULL ? cmd->data.outbox.body : "",
                             cmd->data.outbox.body_len),
            .created_at_ms = cmd->data.outbox.created_at_ms,
        };
        return db_outbox_enqueue(store->db, &item, NULL);
    }
    case STORE_CMD_OUTBOX_REMOVE:
        return db_outbox_remove(store->db, cmd->data.outbox.client_nonce);
    case STORE_CMD_SET_PIN:
        return db_set_pin(store->db, &cmd->data.pin.pin, cmd->data.pin.is_pinned);
    case STORE_CMD_CLEAR_PINS:
        return db_clear_pins(store->db);
    case STORE_CMD_UPSERT_BOOKMARK:
        return db_upsert_bookmark(store->db, cmd->data.bookmark.bookmark);
    case STORE_CMD_DELETE_BOOKMARK:
        return db_delete_bookmark(store->db, cmd->data.prod_id.id);
    case STORE_CMD_CLEAR_BOOKMARKS:
        return db_clear_bookmarks(store->db);
    case STORE_CMD_UPSERT_REMINDER:
        return db_upsert_reminder(store->db, cmd->data.reminder.reminder);
    case STORE_CMD_DELETE_REMINDER:
        return db_delete_reminder(store->db, cmd->data.prod_id.id);
    case STORE_CMD_CLEAR_REMINDERS:
        return db_clear_reminders(store->db);
    case STORE_CMD_UPSERT_SCHEDULED_DRAFT:
        return db_upsert_scheduled_draft(store->db, cmd->data.scheduled_draft.draft);
    case STORE_CMD_DELETE_SCHEDULED_DRAFT:
        return db_delete_scheduled_draft(store->db, cmd->data.prod_id.id);
    case STORE_CMD_SET_PERSONAL_SYNC_VER:
        return db_set_personal_sync_version(store->db, cmd->data.prod_id.id);
    case STORE_CMD_SET_CHANNEL_PREFS:
        return db_set_channel_prefs(store->db, &cmd->data.channel_prefs);
    case STORE_CMD_ADD_ACTIVITY:
        return db_add_activity(store->db, cmd->data.activity.activity);
    case STORE_CMD_MARK_ACTIVITY_READ:
        return db_mark_activity_read(store->db, cmd->data.prod_id.id);
    case STORE_CMD_ADD_MOD_WARNING:
        return db_add_moderation_warning(store->db, cmd->data.mod_warning.warning);
    case STORE_CMD_DELETE_MOD_WARNING:
        return db_delete_moderation_warning(store->db, cmd->data.prod_id.id);
    case STORE_CMD_LOAD_PAGE:
        store_load_page(store, cmd->data.page.page);
        store_deliver_page(store, cmd->data.page.page);
        cmd->data.page.page = NULL;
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
    for (;;) {
        StoreCommand cmd = {0};
        ErrCode err = queue_pop_blocking(store->commands, &cmd);
        if (err == ERR_OK) {
            store_write_batch(store, &cmd);
        } else {
            break;
        }
    }
    return NULL;
}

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
    if (err == ERR_OK) {
        err = slab_ring_create(STORE_TEXT_SLAB_BYTES, &store->text_slab);
    }
    store->db = *db;
    if (err == ERR_OK && pthread_create(&store->thread, NULL, store_thread_main, store) != 0) {
        err = ERR_THREAD;
    }
    if (err != ERR_OK) {
        queue_destroy(&store->commands);
        queue_destroy(&store->results);
        slab_ring_destroy(&store->text_slab);
        free(store);
        return err;
    }
    store->has_thread = true;
    *db = NULL;
    *out_store = store;
    return ERR_OK;
}

void store_stop_and_take_db(Store **store, DbContext **out_db) {
    if (out_db == NULL) {
        return;
    }
    *out_db = NULL;
    if (store == NULL || *store == NULL) {
        return;
    }
    Store *s = *store;
    atomic_store(&s->should_stop, true);
    queue_close(s->commands);
    queue_close(s->results);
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
    slab_ring_destroy(&s->text_slab);
    *out_db = s->db;
    s->db = NULL;
    free(s);
    *store = NULL;
}

void store_stop(Store **store) {
    DbContext *db = NULL;
    store_stop_and_take_db(store, &db);
    db_close(&db);
}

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

ErrCode store_upsert_dm(Store *store, uint64_t channel_id, uint64_t peer_id) {
    if (store == NULL || channel_id == 0 || peer_id == 0) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_UPSERT_DM;
    cmd.data.member.channel_id = channel_id;
    cmd.data.member.user_id = peer_id;
    return store_push(store, &cmd);
}

ErrCode store_upsert_group_dm(Store *store, uint64_t channel_id) {
    if (store == NULL || channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_UPSERT_GROUP_DM;
    cmd.data.member.channel_id = channel_id;
    return store_push(store, &cmd);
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

static ErrCode store_push_message(Store *store, StoreCommandType type, const DbMessage *msg) {
    bool has_content = msg != NULL && (msg->body.len > 0 || msg->has_attachment || msg->is_deleted);
    if (store == NULL || !has_content || msg->body.len > DB_MAX_BODY_BYTES) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = type;
    cmd.data.message.slab_offset = SLAB_RING_INVALID_OFFSET;
    if (store->text_slab != NULL &&
        slab_ring_alloc_str(store->text_slab, msg->body, &cmd.data.message.body,
                            &cmd.data.message.slab_offset) == ERR_OK) {
        cmd.data.message.slab = store->text_slab;
    } else {
        cmd.data.message.body = malloc(msg->body.len + 1);
        if (cmd.data.message.body == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        if (msg->body.len > 0) {
            memcpy(cmd.data.message.body, msg->body.ptr, msg->body.len);
        }
        cmd.data.message.body[msg->body.len] = '\0';
    }
    cmd.data.message.has_attachment = msg->has_attachment;
    if (msg->has_attachment) {
        cmd.data.message.attachment = malloc(sizeof(Attachment));
        if (cmd.data.message.attachment == NULL) {
            store_command_release(&cmd);
            return ERR_OUT_OF_MEMORY;
        }
        *cmd.data.message.attachment = msg->attachment;
    }
    cmd.data.message.body_len = msg->body.len;
    cmd.data.message.id = msg->id;
    cmd.data.message.channel_id = msg->channel_id;
    cmd.data.message.author_id = msg->author_id;
    cmd.data.message.sent_at_ms = msg->sent_at_ms;
    cmd.data.message.parent_id = msg->parent_id;
    cmd.data.message.broadcast_to_channel = msg->broadcast_to_channel;
    cmd.data.message.edited_at_ms = msg->edited_at_ms;
    cmd.data.message.is_deleted = msg->is_deleted;
    return store_push(store, &cmd);
}

ErrCode store_insert_message(Store *store, const DbMessage *msg) {
    return store_push_message(store, STORE_CMD_INSERT_MESSAGE, msg);
}

ErrCode store_replace_message(Store *store, const DbMessage *msg) {
    if (msg == NULL || msg->id == 0 || msg->channel_id == 0 || msg->author_id == 0 || msg->is_deleted) {
        return ERR_INVALID_ARG;
    }
    return store_push_message(store, STORE_CMD_REPLACE_MESSAGE, msg);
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

ErrCode store_set_profile(Store *store, const DbProfile *profile) {
    if (store == NULL || profile == NULL) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_SET_PROFILE;
    cmd.data.profile.profile = malloc(sizeof(DbProfile));
    if (cmd.data.profile.profile == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    *cmd.data.profile.profile = *profile;
    return store_push(store, &cmd);
}

ErrCode store_set_peer_identity(Store *store, const DbPeerIdentity *peer) {
    if (store == NULL || peer == NULL || peer->user_id == 0) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_SET_PEER_IDENTITY;
    cmd.data.peer_id.peer = malloc(sizeof(DbPeerIdentity));
    if (cmd.data.peer_id.peer == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    *cmd.data.peer_id.peer = *peer;
    return store_push(store, &cmd);
}

ErrCode store_request_page(Store *store, uint32_t request_id, uint64_t channel_id, DbPageKind kind,
                           uint64_t anchor_id, uint32_t limit, uint64_t self_user_id) {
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
    page->self_user_id = self_user_id;
    return store_push(store, &cmd);
}

ErrCode store_request_reactions(Store *store, uint32_t request_id, uint64_t channel_id, uint64_t first_id,
                                uint64_t last_id, uint64_t self_user_id) {
    if (store == NULL || channel_id == 0 || first_id > last_id) {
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
    page->is_reactions_only = true;
    page->channel_id = channel_id;
    page->first_id = first_id;
    page->last_id = last_id;
    page->self_user_id = self_user_id;
    return store_push(store, &cmd);
}

static ErrCode store_push_pair(Store *store, StoreCommandType type, uint64_t channel_id, uint64_t user_id) {
    StoreCommand cmd = {0};
    cmd.type = type;
    cmd.data.member.channel_id = channel_id;
    cmd.data.member.user_id = user_id;
    return store_push(store, &cmd);
}

ErrCode store_delete_channel(Store *store, uint64_t channel_id) {
    if (store == NULL || channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    return store_push_pair(store, STORE_CMD_DELETE_CHANNEL, channel_id, 0);
}

ErrCode store_dismiss_key_notice(Store *store, uint64_t channel_id) {
    if (store == NULL || channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    return store_push_pair(store, STORE_CMD_DISMISS_KEY_NOTICE, channel_id, 0);
}

ErrCode store_delete_member(Store *store, uint64_t channel_id, uint64_t user_id) {
    if (store == NULL || channel_id == 0 || user_id == 0) {
        return ERR_INVALID_ARG;
    }
    return store_push_pair(store, STORE_CMD_DELETE_MEMBER, channel_id, user_id);
}

ErrCode store_save_sender_key(Store *store, const DbSenderKey *key) {
    if (store == NULL || key == NULL || key->channel_id == 0 || key->sender_id == 0 || key->epoch == 0) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_SAVE_SENDER_KEY;
    cmd.data.sender_key.key = *key;
    cmd.data.sender_key.installed_at_ms = store_wall_clock_ms();
    ErrCode err = store_push(store, &cmd);
    memset(&cmd, 0, sizeof(cmd));
    return err;
}

ErrCode store_save_dm_replay(Store *store, uint64_t replay_key, uint64_t message_id) {
    if (store == NULL || message_id == 0) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_SAVE_DM_REPLAY;
    cmd.data.dm_replay.replay_key = replay_key;
    cmd.data.dm_replay.message_id = message_id;
    return store_push(store, &cmd);
}

ErrCode store_request_search_ex(Store *store, uint32_t request_id, StrSlice query,
                                SearchSort sort, bool files_only, int8_t file_kind_filter,
                                uint32_t limit) {
    if (store == NULL || query.ptr == NULL || query.len == 0 || query.len > DB_SEARCH_MAX_QUERY ||
        limit == 0 || limit > DB_SEARCH_MAX_RESULTS) {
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
    page->is_search = true;
    page->search_sort = sort;
    page->search_files_only = files_only;
    page->file_kind_filter = file_kind_filter;
    page->limit = limit;
    memcpy(page->query, query.ptr, query.len);
    page->query_len = query.len;
    return store_push(store, &cmd);
}

ErrCode store_request_files(Store *store, uint32_t request_id, StrSlice filter_query,
                            int8_t file_kind_filter, uint32_t limit) {
    if (store == NULL || filter_query.len > DB_SEARCH_MAX_QUERY || limit == 0 ||
        limit > DB_SEARCH_MAX_RESULTS) {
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
    page->is_files_list = true;
    page->search_sort = SEARCH_SORT_RECENT;
    page->search_files_only = true;
    page->file_kind_filter = file_kind_filter;
    page->limit = limit;
    if (filter_query.len > 0 && filter_query.ptr != NULL) {
        memcpy(page->query, filter_query.ptr, filter_query.len);
        page->query_len = filter_query.len;
    }
    return store_push(store, &cmd);
}

ErrCode store_edit_message(Store *store, uint64_t message_id, uint64_t author_id, StrSlice new_body,
                           int64_t edited_at_ms) {
    if (store == NULL || message_id == 0 || author_id == 0 || new_body.len == 0 ||
        new_body.len > DB_MAX_BODY_BYTES) {
        return ERR_INVALID_ARG;
    }
    char *copy = malloc(new_body.len + 1u);
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(copy, new_body.ptr, new_body.len);
    copy[new_body.len] = '\0';
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_EDIT_MESSAGE;
    cmd.data.edit_msg.message_id = message_id;
    cmd.data.edit_msg.author_id = author_id;
    cmd.data.edit_msg.edited_at_ms = edited_at_ms;
    cmd.data.edit_msg.body = copy;
    cmd.data.edit_msg.body_len = new_body.len;
    return store_push(store, &cmd);
}

ErrCode store_moderate_message(Store *store, uint64_t message_id) {
    if (store == NULL || message_id == 0) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_MODERATE_MESSAGE;
    cmd.data.delete_msg.message_id = message_id;
    return store_push(store, &cmd);
}

ErrCode store_delete_message(Store *store, uint64_t message_id, uint64_t author_id) {
    if (store == NULL || message_id == 0 || author_id == 0) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_DELETE_MESSAGE;
    cmd.data.delete_msg.message_id = message_id;
    cmd.data.delete_msg.author_id = author_id;
    return store_push(store, &cmd);
}

ErrCode store_request_thread(Store *store, uint32_t request_id, uint64_t channel_id,
                             uint64_t parent_id, uint32_t limit, uint64_t self_user_id) {
    if (store == NULL || channel_id == 0 || parent_id == 0 || limit == 0 ||
        limit > STORE_MAX_PAGE_ROWS) {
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
    page->is_thread = true;
    page->channel_id = channel_id;
    page->parent_id = parent_id;
    page->limit = limit;
    page->self_user_id = self_user_id;
    return store_push(store, &cmd);
}

ErrCode store_request_threads_list(Store *store, uint32_t request_id, uint64_t self_user_id,
                                   uint32_t limit) {
    if (store == NULL || self_user_id == 0 || limit == 0 || limit > STORE_MAX_PAGE_ROWS) {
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
    page->is_threads_list = true;
    page->self_user_id = self_user_id;
    page->limit = limit;
    return store_push(store, &cmd);
}

ErrCode store_set_pin(Store *store, const DbPin *pin, bool is_pinned) {
    if (store == NULL || pin == NULL || pin->channel_id == 0 || pin->message_id == 0) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_SET_PIN;
    cmd.data.pin.pin = *pin;
    cmd.data.pin.is_pinned = is_pinned;
    return store_push(store, &cmd);
}

ErrCode store_clear_pins(Store *store) {
    if (store == NULL) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_CLEAR_PINS;
    return store_push(store, &cmd);
}

static ErrCode store_push_page(Store *store, const StorePage *request) {
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_LOAD_PAGE;
    cmd.data.page.page = calloc(1, sizeof(StorePage));
    if (cmd.data.page.page == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    *cmd.data.page.page = *request;
    return store_push(store, &cmd);
}

ErrCode store_request_pins(Store *store, uint32_t request_id, uint64_t channel_id, uint32_t limit) {
    if (store == NULL || channel_id == 0 || limit == 0 || limit > STORE_MAX_PAGE_ROWS) {
        return ERR_INVALID_ARG;
    }
    StorePage request = {0};
    request.request_id = request_id;
    request.is_pins = true;
    request.channel_id = channel_id;
    request.limit = limit;
    return store_push_page(store, &request);
}

ErrCode store_set_read_cursor(Store *store, uint32_t request_id, uint64_t channel_id, uint64_t last_read_id,
                              uint64_t self_user_id) {
    if (store == NULL || channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    StorePage request = {0};
    request.request_id = request_id;
    request.is_read_cursor = true;
    request.channel_id = channel_id;
    request.last_read_id = last_read_id;
    request.self_user_id = self_user_id;
    return store_push_page(store, &request);
}

ErrCode store_follow_thread(Store *store, uint64_t channel_id, uint64_t parent_id, bool follow) {
    if (store == NULL || channel_id == 0 || parent_id == 0) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_FOLLOW_THREAD;
    cmd.data.follow_thread.channel_id = channel_id;
    cmd.data.follow_thread.parent_id = parent_id;
    cmd.data.follow_thread.follow = follow;
    return store_push(store, &cmd);
}

ErrCode store_save_draft(Store *store, uint64_t channel_id, uint64_t parent_id, StrSlice body) {
    if (store == NULL || channel_id == 0 || body.len > DB_MAX_BODY_BYTES) {
        return ERR_INVALID_ARG;
    }
    char *copy = NULL;
    if (body.len > 0) {
        copy = malloc(body.len + 1u);
        if (copy == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        memcpy(copy, body.ptr, body.len);
        copy[body.len] = '\0';
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_SAVE_DRAFT;
    cmd.data.draft.channel_id = channel_id;
    cmd.data.draft.parent_id = parent_id;
    cmd.data.draft.body = copy;
    cmd.data.draft.body_len = body.len;
    cmd.data.draft.updated_at_ms = store_wall_clock_ms();
    return store_push(store, &cmd);
}

ErrCode store_outbox_enqueue(Store *store, const DbOutboxItem *item) {
    if (store == NULL || item == NULL || item->channel_id == 0 || item->client_nonce == 0 ||
        item->body.len > DB_MAX_BODY_BYTES) {
        return ERR_INVALID_ARG;
    }
    char *copy = NULL;
    if (item->body.len > 0) {
        copy = malloc(item->body.len + 1u);
        if (copy == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        memcpy(copy, item->body.ptr, item->body.len);
        copy[item->body.len] = '\0';
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_OUTBOX_ENQUEUE;
    cmd.data.outbox.channel_id = item->channel_id;
    cmd.data.outbox.parent_id = item->parent_id;
    cmd.data.outbox.broadcast_to_channel = item->broadcast_to_channel;
    cmd.data.outbox.msg_kind = item->msg_kind;
    cmd.data.outbox.target_message_id = item->target_message_id;
    cmd.data.outbox.client_nonce = item->client_nonce;
    cmd.data.outbox.body = copy;
    cmd.data.outbox.body_len = item->body.len;
    cmd.data.outbox.created_at_ms = item->created_at_ms;
    return store_push(store, &cmd);
}

ErrCode store_outbox_remove(Store *store, uint64_t client_nonce) {
    if (store == NULL || client_nonce == 0) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_OUTBOX_REMOVE;
    cmd.data.outbox.client_nonce = client_nonce;
    return store_push(store, &cmd);
}

ErrCode store_upsert_emote(Store *store, const DbEmote *emote) {
    if (store == NULL || emote == NULL || emote->sha256 == NULL || !emote_name_is_valid(emote->name)) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_UPSERT_EMOTE;
    cmd.data.emote.id = emote->id;
    cmd.data.emote.creator_id = emote->creator_id;
    memcpy(cmd.data.emote.name, emote->name.ptr, emote->name.len);
    memcpy(cmd.data.emote.sha256, emote->sha256, ATTACH_SHA256_BYTES);
    cmd.data.emote.size = emote->size;
    return store_push(store, &cmd);
}

ErrCode store_delete_emote(Store *store, uint64_t emote_id) {
    if (store == NULL || emote_id == 0) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_DELETE_EMOTE;
    cmd.data.emote.id = emote_id;
    return store_push(store, &cmd);
}

ErrCode store_apply_reaction(Store *store, uint64_t channel_id, uint64_t message_id, uint64_t user_id,
                             StrSlice name, bool is_active, uint64_t seq) {
    if (store == NULL || !emoji_name_is_valid(name)) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_APPLY_REACTION;
    cmd.data.reaction.channel_id = channel_id;
    cmd.data.reaction.message_id = message_id;
    cmd.data.reaction.user_id = user_id;
    cmd.data.reaction.seq = seq;
    memcpy(cmd.data.reaction.name, name.ptr, name.len);
    cmd.data.reaction.is_active = is_active;
    return store_push(store, &cmd);
}

bool store_poll_page(Store *store, StorePage **out_page) {
    if (store == NULL || out_page == NULL) {
        return false;
    }
    return queue_try_pop(store->results, out_page) == ERR_OK;
}

static ErrCode store_push_prod_id(Store *store, StoreCommandType type, uint64_t id) {
    if (store == NULL) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = type;
    cmd.data.prod_id.id = id;
    return store_push(store, &cmd);
}

ErrCode store_upsert_bookmark(Store *store, const DbBookmark *bookmark) {
    if (store == NULL || bookmark == NULL || bookmark->message_id == 0 || bookmark->channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    DbBookmark *copy = malloc(sizeof(DbBookmark));
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    *copy = *bookmark;
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_UPSERT_BOOKMARK;
    cmd.data.bookmark.bookmark = copy;
    return store_push(store, &cmd);
}

ErrCode store_delete_bookmark(Store *store, uint64_t message_id) {
    if (message_id == 0) {
        return ERR_INVALID_ARG;
    }
    return store_push_prod_id(store, STORE_CMD_DELETE_BOOKMARK, message_id);
}

ErrCode store_clear_bookmarks(Store *store) {
    return store_push_prod_id(store, STORE_CMD_CLEAR_BOOKMARKS, 0);
}

ErrCode store_upsert_reminder(Store *store, const DbReminder *reminder) {
    if (store == NULL || reminder == NULL || reminder->id == 0 || reminder->remind_at_ms <= 0) {
        return ERR_INVALID_ARG;
    }
    DbReminder *copy = malloc(sizeof(DbReminder));
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    *copy = *reminder;
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_UPSERT_REMINDER;
    cmd.data.reminder.reminder = copy;
    return store_push(store, &cmd);
}

ErrCode store_delete_reminder(Store *store, uint64_t id) {
    if (id == 0) {
        return ERR_INVALID_ARG;
    }
    return store_push_prod_id(store, STORE_CMD_DELETE_REMINDER, id);
}

ErrCode store_clear_reminders(Store *store) {
    return store_push_prod_id(store, STORE_CMD_CLEAR_REMINDERS, 0);
}

ErrCode store_upsert_scheduled_draft(Store *store, const DbScheduledDraft *draft) {
    if (store == NULL || draft == NULL || draft->scheduled_id == 0 || draft->channel_id == 0 ||
        draft->deliver_at_ms <= 0 || draft->body_len > DB_SCHEDULED_BODY_MAX) {
        return ERR_INVALID_ARG;
    }
    DbScheduledDraft *copy = malloc(sizeof(DbScheduledDraft));
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    *copy = *draft;
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_UPSERT_SCHEDULED_DRAFT;
    cmd.data.scheduled_draft.draft = copy;
    return store_push(store, &cmd);
}

ErrCode store_delete_scheduled_draft(Store *store, uint64_t scheduled_id) {
    if (scheduled_id == 0) {
        return ERR_INVALID_ARG;
    }
    return store_push_prod_id(store, STORE_CMD_DELETE_SCHEDULED_DRAFT, scheduled_id);
}

ErrCode store_set_personal_sync_version(Store *store, uint64_t version) {
    return store_push_prod_id(store, STORE_CMD_SET_PERSONAL_SYNC_VER, version);
}

ErrCode store_set_channel_prefs(Store *store, const DbChannelPrefs *prefs) {
    if (store == NULL || prefs == NULL || prefs->channel_id == 0 || prefs->notify_level > DB_NOTIFY_LEVEL_MAX) {
        return ERR_INVALID_ARG;
    }
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_SET_CHANNEL_PREFS;
    cmd.data.channel_prefs = *prefs;
    return store_push(store, &cmd);
}

ErrCode store_add_activity(Store *store, const DbActivity *activity) {
    if (store == NULL || activity == NULL || activity->message_id == 0 || activity->channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    DbActivity *copy = malloc(sizeof(DbActivity));
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    *copy = *activity;
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_ADD_ACTIVITY;
    cmd.data.activity.activity = copy;
    return store_push(store, &cmd);
}

ErrCode store_mark_activity_read(Store *store, uint64_t message_id) {
    return store_push_prod_id(store, STORE_CMD_MARK_ACTIVITY_READ, message_id);
}

ErrCode store_add_moderation_warning(Store *store, const DbModWarning *warning) {
    if (store == NULL || warning == NULL || warning->id == 0 || warning->channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    DbModWarning *copy = malloc(sizeof(DbModWarning));
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    *copy = *warning;
    StoreCommand cmd = {0};
    cmd.type = STORE_CMD_ADD_MOD_WARNING;
    cmd.data.mod_warning.warning = copy;
    return store_push(store, &cmd);
}

ErrCode store_delete_moderation_warning(Store *store, uint64_t id) {
    if (id == 0) {
        return ERR_INVALID_ARG;
    }
    return store_push_prod_id(store, STORE_CMD_DELETE_MOD_WARNING, id);
}
