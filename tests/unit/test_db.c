#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "db/db.h"
#include "db/store.h"
#include "test_util.h"

typedef struct {
    int count;
    uint64_t ids[16];
    char bodies[16][32];
} Collected;

static void collect(const DbMessage *msg, void *userdata) {
    Collected *c = userdata;
    if (c->count < 16) {
        c->ids[c->count] = msg->id;
        snprintf(c->bodies[c->count], sizeof(c->bodies[0]), "%.*s", (int)msg->body.len, msg->body.ptr);
    }
    c->count++;
}

static DbMessage make_msg(uint64_t id, uint64_t channel, uint64_t author, const char *body) {
    DbMessage msg = {0};
    msg.id = id;
    msg.channel_id = channel;
    msg.author_id = author;
    msg.body = str_from_cstr(body);
    msg.sent_at_ms = (int64_t)(1000 + id);
    return msg;
}

static void insert(DbContext *db, uint64_t id, uint64_t channel, uint64_t author, const char *body) {
    DbMessage msg = make_msg(id, channel, author, body);
    bool is_new = false;
    CHECK(db_insert_message(db, &msg, 0, &is_new) == ERR_OK && is_new);
}

static void test_duplicate_ids_are_ignored(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    insert(db, 10, 1, 2, "first");
    DbMessage again = make_msg(10, 1, 2, "replayed by backfill");
    bool is_new = true;
    CHECK(db_insert_message(db, &again, 0, &is_new) == ERR_OK && !is_new);
    Collected got = {0};
    CHECK(db_load_page(db, 1, DB_PAGE_LATEST, 0, 50, collect, &got) == ERR_OK);
    CHECK(got.count == 1 && strcmp(got.bodies[0], "first") == 0);
    db_close(&db);
    CHECK(db == NULL);
}

static void test_pages_are_ascending_and_bounded(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    for (uint64_t id = 1; id <= 10; id++) {
        insert(db, id, (id % 2) + 1, 7, "x");
    }
    Collected got = {0};
    CHECK(db_load_page(db, 1, DB_PAGE_LATEST, 0, 3, collect, &got) == ERR_OK);
    CHECK(got.count == 3 && got.ids[0] == 6 && got.ids[2] == 10);
    memset(&got, 0, sizeof(got));
    CHECK(db_load_page(db, 1, DB_PAGE_BEFORE, 6, 10, collect, &got) == ERR_OK);
    CHECK(got.count == 2 && got.ids[0] == 2 && got.ids[1] == 4);
    memset(&got, 0, sizeof(got));
    CHECK(db_load_page(db, 2, DB_PAGE_AFTER, 3, 2, collect, &got) == ERR_OK);
    CHECK(got.count == 2 && got.ids[0] == 5 && got.ids[1] == 7);
    db_close(&db);
}

typedef struct {
    int count;
    uint32_t unread[4];
    uint64_t last_id[4];
    uint64_t reaction_seq[4];
    uint64_t dm_peer[4];
    size_t name_len[4];
} Channels;

static void collect_channel(const DbChannel *ch, void *userdata) {
    Channels *c = userdata;
    if (c->count < 4) {
        c->unread[c->count] = ch->unread_count;
        c->last_id[c->count] = ch->last_message_id;
        c->reaction_seq[c->count] = ch->last_reaction_seq;
        c->dm_peer[c->count] = ch->dm_peer_id;
        c->name_len[c->count] = ch->name.len;
    }
    c->count++;
}

static void test_unread_counts_and_last_read(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    CHECK(db_upsert_channel(db, 1, str_from_cstr("general")) == ERR_OK);
    insert(db, 1, 1, 2, "from bob");
    insert(db, 2, 1, 1, "from me");
    insert(db, 3, 1, 2, "from bob");
    Channels got = {0};
    CHECK(db_load_channels(db, 1, collect_channel, &got) == ERR_OK);
    CHECK(got.count == 1 && got.unread[0] == 2 && got.last_id[0] == 3);
    CHECK(db_set_last_read(db, 1, 1) == ERR_OK);
    CHECK(db_set_last_read(db, 1, 0) == ERR_OK);
    memset(&got, 0, sizeof(got));
    CHECK(db_load_channels(db, 1, collect_channel, &got) == ERR_OK);
    CHECK(got.unread[0] == 1);
    db_close(&db);
}

static void test_dm_channels_roundtrip(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    CHECK(db_upsert_channel(db, 1, str_from_cstr("general")) == ERR_OK);
    CHECK(db_upsert_dm(db, 7, 2) == ERR_OK);
    CHECK(db_upsert_dm(db, 7, 2) == ERR_OK);
    CHECK(db_upsert_dm(db, 8, 0) == ERR_INVALID_ARG);
    insert(db, 1, 7, 2, "hi, just us");
    Channels got = {0};
    CHECK(db_load_channels(db, 1, collect_channel, &got) == ERR_OK);
    CHECK(got.count == 2);
    CHECK(got.dm_peer[0] == 2 && got.name_len[0] == 0 && got.unread[0] == 1);
    CHECK(got.dm_peer[1] == 0 && got.name_len[1] == 7);
    db_close(&db);
}

static void test_sql_metacharacters_are_data(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    insert(db, 1, 1, 1, "'); DROP TABLE messages; --");
    CHECK(db_upsert_user(db, 1, str_from_cstr("x'); --")) == ERR_OK);
    Collected got = {0};
    CHECK(db_load_page(db, 1, DB_PAGE_LATEST, 0, 10, collect, &got) == ERR_OK);
    CHECK(got.count == 1 && strcmp(got.bodies[0], "'); DROP TABLE messages; --") == 0);
    db_close(&db);
}

static void test_session_roundtrip_and_pin(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    DbSession s = {0};
    CHECK(db_load_session(db, &s) == ERR_NOT_FOUND);
    snprintf(s.server, sizeof(s.server), "127.0.0.1:7200");
    snprintf(s.user_name, sizeof(s.user_name), "alice");
    s.user_id = 4;
    s.has_legacy_token = true;
    memset(s.legacy_token, 0x77, sizeof(s.legacy_token));
    s.has_hub_identity = true;
    memset(s.hub_identity, 0x42, sizeof(s.hub_identity));
    CHECK(db_save_session(db, &s) == ERR_OK);
    DbSession loaded = {0};
    CHECK(db_load_session(db, &loaded) == ERR_OK);
    CHECK(loaded.has_legacy_token && loaded.legacy_token[0] == 0x77 && loaded.user_id == 4);
    CHECK(loaded.has_hub_identity && loaded.hub_identity[31] == 0x42);
    CHECK(strcmp(loaded.user_name, "alice") == 0);

    s.has_legacy_token = false;
    s.has_hub_identity = false;
    s.user_id = 5;
    CHECK(db_save_session(db, &s) == ERR_OK);
    memset(&loaded, 0, sizeof(loaded));
    CHECK(db_load_session(db, &loaded) == ERR_OK);
    CHECK(!loaded.has_legacy_token && loaded.user_id == 5);
    CHECK(loaded.has_hub_identity && loaded.hub_identity[0] == 0x42);

    CHECK(db_forget_hub_identity(db) == ERR_OK);
    memset(&loaded, 0, sizeof(loaded));
    CHECK(db_load_session(db, &loaded) == ERR_OK && !loaded.has_hub_identity);
    db_close(&db);
}

typedef struct {
    uint64_t rev;
    char display_name[PROFILE_MAX_DISPLAY_NAME_BYTES + 1];
    AvatarPair avatar;
} ProfileSeen;

static void collect_profile(const DbUser *user, void *userdata) {
    ProfileSeen *seen = userdata;
    if (user->id != 7) {
        return;
    }
    seen->rev = user->profile_rev;
    snprintf(seen->display_name, sizeof(seen->display_name), "%.*s", (int)user->display_name.len,
             user->display_name.ptr);
    seen->avatar = user->avatar;
}

static void test_profiles_only_move_forward(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    CHECK(db_upsert_user(db, 7, str_from_cstr("bob")) == ERR_OK);
    ProfileSeen seen = {0};
    CHECK(db_load_users(db, collect_profile, &seen) == ERR_OK && seen.rev == 0);

    DbProfile p = {.user_id = 7, .revision = 3};
    snprintf(p.display_name, sizeof(p.display_name), "Bobby");
    p.avatar.has_avatar = true;
    p.avatar.small.size = 10;
    p.avatar.large.size = 20;
    memset(p.avatar.small.sha256, 1, sizeof(p.avatar.small.sha256));
    memset(p.avatar.large.sha256, 2, sizeof(p.avatar.large.sha256));
    CHECK(db_set_profile(db, &p) == ERR_OK);

    DbProfile stale = {.user_id = 7, .revision = 2};
    snprintf(stale.display_name, sizeof(stale.display_name), "Old Bob");
    CHECK(db_set_profile(db, &stale) == ERR_OK);
    CHECK(db_upsert_user(db, 7, str_from_cstr("bob")) == ERR_OK);

    CHECK(db_load_users(db, collect_profile, &seen) == ERR_OK);
    CHECK(seen.rev == 3 && strcmp(seen.display_name, "Bobby") == 0);
    CHECK(avatar_pair_equal(&seen.avatar, &p.avatar));

    p.revision = 0;
    CHECK(db_set_profile(db, &p) == ERR_INVALID_ARG);
    db_close(&db);
}

static void remove_db_files(const char *path) {
    char extra[96];
    unlink(path);
    snprintf(extra, sizeof(extra), "%s-wal", path);
    unlink(extra);
    snprintf(extra, sizeof(extra), "%s-shm", path);
    unlink(extra);
}

static void test_store_writes_then_pages(void) {
    char path[] = "/tmp/clack_test_db_XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    close(fd);
    DbContext *db = NULL;
    CHECK(db_open(path, &db) == ERR_OK);
    Store *store = NULL;
    CHECK(store_start(&db, NULL, NULL, &store) == ERR_OK);
    CHECK(db == NULL);
    CHECK(store_upsert_user(store, 9, str_from_cstr("bob")) == ERR_OK);
    for (uint64_t id = 1; id <= 500; id++) {
        DbMessage msg = make_msg(id, 3, 9, "burst");
        CHECK(store_insert_message(store, &msg) == ERR_OK);
    }
    CHECK(store_request_page(store, 77, 3, DB_PAGE_LATEST, 0, 100, 0) == ERR_OK);
    StorePage *page = NULL;
    for (int i = 0; i < 5000 && !store_poll_page(store, &page); i++) {
        test_sleep_us(1000);
    }
    CHECK(page != NULL && page->request_id == 77 && page->count == 100 && !page->has_failed);
    if (page != NULL && page->count == 100) {
        CHECK(page->rows[0].id == 401 && page->rows[99].id == 500);
        StrSlice author = store_page_author(page, 0);
        CHECK(str_equals(author, str_from_cstr("bob")));
        CHECK(str_equals(store_page_body(page, 99), str_from_cstr("burst")));
    }
    store_page_free(&page);
    store_stop(&store);
    CHECK(store == NULL);

    CHECK(db_open(path, &db) == ERR_OK);
    Collected got = {0};
    CHECK(db_load_page(db, 3, DB_PAGE_AFTER, 0, 1000, collect, &got) == ERR_OK);
    CHECK(got.count == 500);
    db_close(&db);
    remove_db_files(path);
}

typedef struct {
    int count;
    bool has_attachment;
    Attachment attachment;
    size_t body_len;
} AttCollected;

static void collect_attachment(const DbMessage *msg, void *userdata) {
    AttCollected *c = userdata;
    c->count++;
    c->has_attachment = msg->has_attachment;
    c->attachment = msg->attachment;
    c->body_len = msg->body.len;
}

static void test_attachment_roundtrip(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    DbMessage msg = make_msg(1, 1, 2, "");
    msg.has_attachment = true;
    memset(msg.attachment.sha256, 0xA1, sizeof(msg.attachment.sha256));
    msg.attachment.size = 4242;
    msg.attachment.kind = ATTACH_KIND_VIDEO;
    msg.attachment.width = 1920;
    msg.attachment.height = 1080;
    msg.attachment.duration_ms = 61000;
    CHECK(attachment_set_name(&msg.attachment, str_from_cstr("clip'); DROP TABLE messages;--.mp4")));
    bool is_new = false;
    CHECK(db_insert_message(db, &msg, 0, &is_new) == ERR_OK && is_new);
    AttCollected got = {0};
    CHECK(db_load_page(db, 1, DB_PAGE_LATEST, 0, 10, collect_attachment, &got) == ERR_OK);
    CHECK(got.count == 1 && got.has_attachment && got.body_len == 0);
    CHECK(got.attachment.size == 4242 && got.attachment.kind == ATTACH_KIND_VIDEO);
    CHECK(got.attachment.width == 1920 && got.attachment.duration_ms == 61000);
    CHECK(attachment_sha_equal(got.attachment.sha256, msg.attachment.sha256));
    CHECK(str_equals(attachment_name(&got.attachment), attachment_name(&msg.attachment)));

    DbMessage empty = make_msg(2, 1, 2, "");
    CHECK(db_insert_message(db, &empty, 0, NULL) == ERR_INVALID_ARG);
    DbMessage bad = make_msg(3, 1, 2, "x");
    bad.has_attachment = true;
    bad.attachment.size = 1;
    CHECK(db_insert_message(db, &bad, 0, NULL) == ERR_INVALID_ARG);
    db_close(&db);
}

typedef struct {
    int count;
    uint64_t message_ids[8];
    char names[8][33];
    uint32_t counts[8];
    bool is_mine[8];
} Reactions;

static void collect_reaction(const DbReactionSummary *r, void *userdata) {
    Reactions *c = userdata;
    if (c->count < 8) {
        c->message_ids[c->count] = r->message_id;
        snprintf(c->names[c->count], sizeof(c->names[0]), "%.*s", (int)r->name.len, r->name.ptr);
        c->counts[c->count] = r->count;
        c->is_mine[c->count] = r->is_mine;
    }
    c->count++;
}

static void react(DbContext *db, uint64_t message, uint64_t user, const char *name, bool is_active, uint64_t seq) {
    CHECK(db_apply_reaction(db, 1, message, user, str_from_cstr(name), is_active, seq) == ERR_OK);
}

static void test_reactions_aggregate_and_respect_seq(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    CHECK(db_upsert_channel(db, 1, str_from_cstr("general")) == ERR_OK);
    insert(db, 10, 1, 2, "hello");
    insert(db, 11, 1, 2, "again");
    react(db, 10, 1, "heart", true, 1);
    react(db, 10, 2, "heart", true, 2);
    react(db, 10, 2, "+1", true, 3);
    react(db, 11, 3, "party_parrot", true, 4);
    react(db, 10, 3, "heart", true, 6);
    react(db, 10, 3, "heart", false, 5);

    Reactions got = {0};
    CHECK(db_load_reactions(db, 1, 10, 11, 1, collect_reaction, &got) == ERR_OK);
    CHECK(got.count == 3);
    CHECK(got.message_ids[0] == 10 && strcmp(got.names[0], "heart") == 0 && got.counts[0] == 3 && got.is_mine[0]);
    CHECK(strcmp(got.names[1], "+1") == 0 && got.counts[1] == 1 && !got.is_mine[1]);
    CHECK(got.message_ids[2] == 11 && strcmp(got.names[2], "party_parrot") == 0);

    react(db, 11, 3, "party_parrot", false, 7);
    memset(&got, 0, sizeof(got));
    CHECK(db_load_reactions(db, 1, 11, 11, 1, collect_reaction, &got) == ERR_OK);
    CHECK(got.count == 0);

    Channels channels = {0};
    CHECK(db_load_channels(db, 1, collect_channel, &channels) == ERR_OK);
    CHECK(channels.count == 1 && channels.reaction_seq[0] == 7);
    db_close(&db);
}

typedef struct {
    int count;
    char names[4][33];
    uint64_t sizes[4];
} Emotes;

static void collect_emote(const DbEmote *e, void *userdata) {
    Emotes *c = userdata;
    if (c->count < 4) {
        snprintf(c->names[c->count], sizeof(c->names[0]), "%.*s", (int)e->name.len, e->name.ptr);
        c->sizes[c->count] = e->size;
    }
    c->count++;
}

static void test_emotes_roundtrip(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    uint8_t sha[32];
    memset(sha, 0x11, sizeof(sha));
    DbEmote e = {.id = 1, .creator_id = 2, .name = str_from_cstr("party_parrot"), .sha256 = sha, .size = 500};
    CHECK(db_upsert_emote(db, &e) == ERR_OK);
    CHECK(db_upsert_emote(db, &e) == ERR_OK);
    DbEmote bad = e;
    bad.id = 2;
    bad.name = str_from_cstr("smile");
    CHECK(db_upsert_emote(db, &bad) == ERR_INVALID_ARG);
    Emotes got = {0};
    CHECK(db_load_emotes(db, collect_emote, &got) == ERR_OK);
    CHECK(got.count == 1 && strcmp(got.names[0], "party_parrot") == 0 && got.sizes[0] == 500);
    db_close(&db);
}

typedef struct {
    uint8_t states[3];
    uint32_t count;
} ReminderStates;

static void collect_reminder_state(const DbReminder *reminder, void *userdata) {
    ReminderStates *seen = userdata;
    if (reminder->id >= 1u && reminder->id <= 3u) {
        seen->states[reminder->id - 1u] = reminder->state;
        seen->count++;
    }
}

static void test_reminder_states_roundtrip(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    for (uint8_t state = 0; state <= DB_REMINDER_STATE_MAX; state++) {
        DbReminder r = {.id = state + 1u, .remind_at_ms = 1000, .created_at_ms = 1, .state = state, .text = "x"};
        CHECK(db_upsert_reminder(db, &r) == ERR_OK);
    }
    DbReminder bad = {.id = 9u, .remind_at_ms = 1000, .state = DB_REMINDER_STATE_MAX + 1u, .text = "x"};
    CHECK(db_upsert_reminder(db, &bad) == ERR_INVALID_ARG);
    ReminderStates seen = {0};
    CHECK(db_load_reminders(db, DB_MAX_REMINDERS, collect_reminder_state, &seen) == ERR_OK);
    CHECK(seen.count == 3u);
    CHECK(seen.states[0] == 0u && seen.states[1] == 1u && seen.states[2] == 2u);
    db_close(&db);
}

static void test_invalid_args(void) {
    DbContext *db = NULL;
    CHECK(db_open(NULL, &db) == ERR_INVALID_ARG);
    CHECK(db_open("/nonexistent-dir/x/y.db", &db) == ERR_DB);
    CHECK(db == NULL);
    CHECK(db_insert_message(NULL, NULL, 0, NULL) == ERR_INVALID_ARG);
    CHECK(db_open(":memory:", &db) == ERR_OK);
    DbMessage bad = make_msg(1, 1, 1, "\xC0\xAF");
    CHECK(db_insert_message(db, &bad, 0, NULL) == ERR_INVALID_ARG);
    db_close(&db);
}

typedef struct {
    int count;
    uint64_t ids[8];
    uint32_t reply_counts[8];
    bool is_deleted[8];
    char bodies[8][64];
} MsgList;

static void collect_msg_list(const DbMessage *m, void *userdata) {
    MsgList *l = userdata;
    if (l->count < 8) {
        l->ids[l->count] = m->id;
        l->reply_counts[l->count] = m->reply_count;
        l->is_deleted[l->count] = m->is_deleted;
        snprintf(l->bodies[l->count], sizeof(l->bodies[0]), "%.*s", (int)m->body.len, m->body.ptr);
    }
    l->count++;
}

typedef struct {
    int count;
    uint64_t ch[4];
    uint64_t parent[4];
    char body[4][64];
} DraftList;

static void collect_draft_list(const DbDraft *d, void *userdata) {
    DraftList *l = userdata;
    if (l->count < 4) {
        l->ch[l->count] = d->channel_id;
        l->parent[l->count] = d->parent_id;
        snprintf(l->body[l->count], sizeof(l->body[0]), "%.*s", (int)d->body.len, d->body.ptr);
    }
    l->count++;
}

typedef struct {
    int count;
    uint64_t nonces[8];
    char body[8][64];
} OutboxList;

static void collect_outbox_list(const DbOutboxItem *it, void *userdata) {
    OutboxList *l = userdata;
    if (l->count < 8) {
        l->nonces[l->count] = it->client_nonce;
        snprintf(l->body[l->count], sizeof(l->body[0]), "%.*s", (int)it->body.len, it->body.ptr);
    }
    l->count++;
}

static void count_search_hit(const DbMessage *hit, void *userdata) {
    (void)hit;
    (*(int *)userdata)++;
}

static void test_part12_threads_edit_delete_fts_drafts_outbox(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    CHECK(db_upsert_user(db, 1, str_from_cstr("alice")) == ERR_OK);
    CHECK(db_upsert_user(db, 2, str_from_cstr("bob")) == ERR_OK);
    CHECK(db_upsert_channel(db, 10, str_from_cstr("general")) == ERR_OK);

    DbMessage root = make_msg(100, 10, 1, "original secret alpha");
    CHECK(db_insert_message(db, &root, 0, NULL) == ERR_OK);
    DbMessage r1 = make_msg(101, 10, 2, "thread only reply");
    r1.parent_id = 100;
    CHECK(db_insert_message(db, &r1, 0, NULL) == ERR_OK);
    DbMessage r2 = make_msg(102, 10, 1, "broadcast reply beta");
    r2.parent_id = 100;
    r2.broadcast_to_channel = true;
    CHECK(db_insert_message(db, &r2, 0, NULL) == ERR_OK);

    MsgList main_page = {0};
    CHECK(db_load_page(db, 10, DB_PAGE_LATEST, 0, 10, collect_msg_list, &main_page) == ERR_OK);
    CHECK(main_page.count == 2);
    CHECK(main_page.ids[0] == 100 && main_page.reply_counts[0] == 2u);
    CHECK(main_page.ids[1] == 102);

    MsgList replies = {0};
    CHECK(db_load_thread_replies(db, 10, 100, 10, collect_msg_list, &replies) == ERR_OK);
    CHECK(replies.count == 3 && replies.ids[0] == 100 && replies.ids[1] == 101 && replies.ids[2] == 102);

    MsgList threads = {0};
    CHECK(db_load_threads(db, 2, 10, collect_msg_list, &threads) == ERR_OK);
    CHECK(threads.count == 1 && threads.ids[0] == 100 && threads.reply_counts[0] == 2u);

    bool updated = false;
    CHECK(db_edit_message(db, 100, 2, str_from_cstr("forged"), 9999, &updated) == ERR_OK && !updated);
    CHECK(db_delete_message(db, 100, 2, &updated) == ERR_OK && !updated);

    CHECK(db_edit_message(db, 100, 1, str_from_cstr("edited gamma"), 5555, &updated) == ERR_OK && updated);
    int hits = 0;
    CHECK(db_search_messages(db, str_from_cstr("alpha"), 10, count_search_hit, &hits) == ERR_OK && hits == 0);
    CHECK(db_search_messages(db, str_from_cstr("gamma"), 10, count_search_hit, &hits) == ERR_OK && hits == 1);

    CHECK(db_delete_message(db, 102, 1, &updated) == ERR_OK && updated);
    hits = 0;
    CHECK(db_search_messages(db, str_from_cstr("beta"), 10, count_search_hit, &hits) == ERR_OK && hits == 0);
    memset(&main_page, 0, sizeof(main_page));
    CHECK(db_load_page(db, 10, DB_PAGE_LATEST, 0, 10, collect_msg_list, &main_page) == ERR_OK);
    CHECK(main_page.count == 2 && main_page.reply_counts[0] == 1u);
    CHECK(main_page.ids[1] == 102 && main_page.is_deleted[1] && main_page.bodies[1][0] == '\0');

    CHECK(db_save_draft(db, 10, 0, str_from_cstr("wip channel draft"), 1000) == ERR_OK);
    CHECK(db_save_draft(db, 10, 100, str_from_cstr("wip thread draft"), 2000) == ERR_OK);
    DraftList dl = {0};
    CHECK(db_load_drafts(db, collect_draft_list, &dl) == ERR_OK && dl.count == 2);
    CHECK(db_save_draft(db, 10, 0, str_make("", 0), 3000) == ERR_OK);
    memset(&dl, 0, sizeof(dl));
    CHECK(db_load_drafts(db, collect_draft_list, &dl) == ERR_OK && dl.count == 1 && dl.parent[0] == 100);

    DbOutboxItem o1 = {.channel_id = 10, .client_nonce = 501, .msg_kind = 0, .body = str_from_cstr("first"), .created_at_ms = 1000};
    DbOutboxItem o2 = {.channel_id = 10, .client_nonce = 502, .msg_kind = 0, .body = str_from_cstr("second"), .created_at_ms = 2000};
    CHECK(db_outbox_enqueue(db, &o1, NULL) == ERR_OK);
    CHECK(db_outbox_enqueue(db, &o2, NULL) == ERR_OK);
    OutboxList ol = {0};
    CHECK(db_outbox_load(db, collect_outbox_list, &ol) == ERR_OK);
    CHECK(ol.count == 2 && ol.nonces[0] == 501 && ol.nonces[1] == 502);
    CHECK(strcmp(ol.body[0], "first") == 0 && strcmp(ol.body[1], "second") == 0);
    CHECK(db_outbox_remove(db, 501) == ERR_OK);
    memset(&ol, 0, sizeof(ol));
    CHECK(db_outbox_load(db, collect_outbox_list, &ol) == ERR_OK && ol.count == 1 && ol.nonces[0] == 502);

    db_close(&db);
}

static void count_dismissed(uint64_t channel_id, uint64_t user_id, bool is_key_notice_dismissed, void *userdata) {
    uint32_t *mask = userdata;
    if (channel_id == 1u && is_key_notice_dismissed) {
        *mask |= 1u << user_id;
    }
    CHECK(channel_id == 1u || !is_key_notice_dismissed);
}

static void test_dismissed_key_notice_covers_current_members(void) {
    DbContext *db = NULL;
    uint32_t mask = 0;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    CHECK(db_insert_member(db, 1, 2) == ERR_OK && db_insert_member(db, 2, 2) == ERR_OK);
    CHECK(db_dismiss_key_notice(db, 1) == ERR_OK);
    CHECK(db_insert_member(db, 1, 2) == ERR_OK && db_insert_member(db, 1, 3) == ERR_OK);
    CHECK(db_load_members(db, count_dismissed, &mask) == ERR_OK);
    CHECK(mask == (1u << 2));
    CHECK(db_dismiss_key_notice(db, 0) == ERR_INVALID_ARG);
    db_close(&db);
}

static void test_replace_message_updates_body_attachment_and_fts(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    CHECK(db_upsert_user(db, 1, str_from_cstr("alice")) == ERR_OK);
    CHECK(db_upsert_user(db, 2, str_from_cstr("bob")) == ERR_OK);
    CHECK(db_upsert_channel(db, 10, str_from_cstr("general")) == ERR_OK);

    DbMessage locked = make_msg(100, 10, 1, "[Unable to decrypt E2EE message]");
    CHECK(db_insert_message(db, &locked, 0, NULL) == ERR_OK);

    DbMessage wrong_author = make_msg(100, 10, 2, "forged");
    bool replaced = false;
    CHECK(db_replace_message(db, &wrong_author, &replaced) == ERR_OK && !replaced);

    DbMessage unlocked = make_msg(100, 10, 1, "secret pineapple");
    unlocked.has_attachment = true;
    unlocked.attachment.kind = ATTACH_KIND_FILE;
    unlocked.attachment.size = 123u;
    memset(unlocked.attachment.sha256, 0x5A, sizeof(unlocked.attachment.sha256));
    CHECK(attachment_set_name(&unlocked.attachment, str_from_cstr("notes.txt")));
    CHECK(db_replace_message(db, &unlocked, &replaced) == ERR_OK && replaced);

    MsgList page = {0};
    CHECK(db_load_page(db, 10, DB_PAGE_LATEST, 0, 10, collect_msg_list, &page) == ERR_OK);
    CHECK(page.count == 1 && strcmp(page.bodies[0], "secret pineapple") == 0);

    int hits = 0;
    CHECK(db_search_messages(db, str_from_cstr("pineapple"), 10, count_search_hit, &hits) == ERR_OK && hits == 1);
    hits = 0;
    CHECK(db_search_messages(db, str_from_cstr("decrypt"), 10, count_search_hit, &hits) == ERR_OK && hits == 0);

    bool edited = false;
    CHECK(db_edit_message(db, 100, 1, str_from_cstr("edited pineapple"), 5000, &edited) == ERR_OK && edited);
    CHECK(db_replace_message(db, &unlocked, &replaced) == ERR_OK && !replaced);

    bool deleted = false;
    CHECK(db_delete_message(db, 100, 1, &deleted) == ERR_OK && deleted);
    CHECK(db_replace_message(db, &unlocked, &replaced) == ERR_OK && !replaced);

    db_close(&db);
}

typedef struct {
    DbModWarning items[DB_MAX_MOD_WARNINGS + 4u];
    size_t count;
} ModWarningList;

static void collect_mod_warning(const DbModWarning *w, void *userdata) {
    ModWarningList *list = userdata;
    if (list->count < sizeof(list->items) / sizeof(list->items[0])) {
        list->items[list->count++] = *w;
    }
}

static void test_moderation_warnings_roundtrip_and_cap(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);

    DbModWarning bad_id = {.id = 0, .channel_id = 10, .received_at_ms = 100};
    DbModWarning bad_ch = {.id = 1, .channel_id = 0, .received_at_ms = 100};
    DbModWarning bad_utf8 = {.id = 1, .channel_id = 10, .received_at_ms = 100, .note = "\xFF\xFE"};
    CHECK(db_add_moderation_warning(db, &bad_id) == ERR_INVALID_ARG);
    CHECK(db_add_moderation_warning(db, &bad_ch) == ERR_INVALID_ARG);
    CHECK(db_add_moderation_warning(db, &bad_utf8) == ERR_INVALID_UTF8);
    CHECK(db_delete_moderation_warning(db, 0) == ERR_INVALID_ARG);

    DbModWarning w1 = {.id = 1, .channel_id = 10, .message_id = 42, .by_user_id = 2,
                       .received_at_ms = 1000, .note = "Keep it civil"};
    DbModWarning w2 = {.id = 2, .channel_id = 11, .message_id = 43, .by_user_id = 0,
                       .received_at_ms = 2000, .note = ""};
    CHECK(db_add_moderation_warning(db, &w1) == ERR_OK);
    CHECK(db_add_moderation_warning(db, &w2) == ERR_OK);

    ModWarningList list = {0};
    CHECK(db_load_moderation_warnings(db, DB_MAX_MOD_WARNINGS, collect_mod_warning, &list) == ERR_OK);
    CHECK(list.count == 2u);
    CHECK(list.items[0].id == 1 && list.items[0].channel_id == 10 && list.items[0].message_id == 42);
    CHECK(list.items[0].by_user_id == 2 && strcmp(list.items[0].note, "Keep it civil") == 0);
    CHECK(list.items[1].id == 2 && list.items[1].channel_id == 11 && list.items[1].note[0] == '\0');

    CHECK(db_delete_moderation_warning(db, 1) == ERR_OK);
    memset(&list, 0, sizeof(list));
    CHECK(db_load_moderation_warnings(db, DB_MAX_MOD_WARNINGS, collect_mod_warning, &list) == ERR_OK);
    CHECK(list.count == 1u && list.items[0].id == 2);

    for (uint64_t i = 3; i <= 25; i++) {
        DbModWarning w = {.id = i, .channel_id = 10, .message_id = i, .by_user_id = 1, .received_at_ms = (int64_t)i};
        snprintf(w.note, sizeof(w.note), "note %llu", (unsigned long long)i);
        CHECK(db_add_moderation_warning(db, &w) == ERR_OK);
    }
    memset(&list, 0, sizeof(list));
    CHECK(db_load_moderation_warnings(db, 100u, collect_mod_warning, &list) == ERR_OK);
    CHECK(list.count == DB_MAX_MOD_WARNINGS);
    CHECK(list.items[0].id == 10 && list.items[list.count - 1u].id == 25);

    db_close(&db);
}

int main(void) {
    RUN_TEST(test_dismissed_key_notice_covers_current_members);
    RUN_TEST(test_replace_message_updates_body_attachment_and_fts);
    RUN_TEST(test_moderation_warnings_roundtrip_and_cap);
    RUN_TEST(test_duplicate_ids_are_ignored);
    RUN_TEST(test_reminder_states_roundtrip);
    RUN_TEST(test_pages_are_ascending_and_bounded);
    RUN_TEST(test_unread_counts_and_last_read);
    RUN_TEST(test_dm_channels_roundtrip);
    RUN_TEST(test_sql_metacharacters_are_data);
    RUN_TEST(test_session_roundtrip_and_pin);
    RUN_TEST(test_profiles_only_move_forward);
    RUN_TEST(test_store_writes_then_pages);
    RUN_TEST(test_attachment_roundtrip);
    RUN_TEST(test_reactions_aggregate_and_respect_seq);
    RUN_TEST(test_emotes_roundtrip);
    RUN_TEST(test_invalid_args);
    RUN_TEST(test_part12_threads_edit_delete_fts_drafts_outbox);
    return test_finish("db");
}
