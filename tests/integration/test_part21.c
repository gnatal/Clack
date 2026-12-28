#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "storage/blob_store.h"
#include "crypto/crypto.h"
#include "hub/hub.h"
#include "net/transport.h"
#include "storage/segment_log.h"
#include "storage/server_db.h"
#include "test_util.h"
#include "enterprise/db_admin.h"
#include "features/account/db_users.h"
#include "features/channels/db_channels.h"
#include "storage/db_blobs.h"

#define TEST_PASSWORD  "part21-test-password"
#define MAX_IDS        16u
#define MAX_CHANNELS   16u
#define SEEDED_RECORDS 30u
#define DAY_MS         (24ll * 60 * 60 * 1000)

typedef struct {
    Hub *hub;
    pthread_t thread;
    bool is_running;
    uint16_t port;
    char dir[256];
    char db_path[300];
    char seg_dir[300];
    char blob_dir[300];
    char export_dir[300];
} LiveHub;

static void *hub_thread_fn(void *arg) {
    LiveHub *lh = arg;
    (void)hub_run(lh->hub);
    return NULL;
}

static HubConfig live_hub_config(const LiveHub *lh) {
    HubConfig cfg = {0};
    cfg.is_loopback_only = true;
    cfg.db_path = lh->db_path;
    cfg.blob_dir = lh->blob_dir;
    cfg.seg_dir = lh->seg_dir;
    cfg.export_dir = lh->export_dir;
    cfg.live.user_rate = (RateLimit){.burst = 400u, .per_second = 400u};
    cfg.password_cost = AUTH_COST_MIN;
    return cfg;
}

static void rm_tree_shallow(const char *dir) {
    DIR *d = opendir(dir);
    if (d == NULL) {
        return;
    }
    struct dirent *ent = NULL;
    char path[600];
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
            snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
            unlink(path);
        }
    }
    closedir(d);
    rmdir(dir);
}

static void live_hub_stop(LiveHub *lh) {
    if (lh->is_running) {
        hub_request_stop(lh->hub);
        pthread_join(lh->thread, NULL);
        hub_destroy(&lh->hub);
        lh->is_running = false;
    }
    rm_tree_shallow(lh->seg_dir);
    rm_tree_shallow(lh->blob_dir);
    rm_tree_shallow(lh->export_dir);
    rm_tree_shallow(lh->dir);
}

typedef struct {
    uint8_t orphan_sha[ATTACH_SHA256_BYTES];
} Seed;

static void seed_records(SegmentLog *log, uint64_t channel_id, uint64_t author_id, int64_t now_ms) {
    static const uint8_t CIPHERTEXT[200] = {9};
    static uint8_t frame[PROTO_MAX_PACKET_BYTES];
    for (uint32_t i = 0; i < SEEDED_RECORDS; i++) {
        Packet p = {.type = PACKET_E2EE_MESSAGE};
        p.data.e2ee_message.message_id = i + 1u;
        p.data.e2ee_message.channel_id = channel_id;
        p.data.e2ee_message.author_id = author_id;
        p.data.e2ee_message.sent_at_ms = now_ms - (90 - (int64_t)i) * DAY_MS;
        p.data.e2ee_message.msg_kind = PROTO_MSG_POST;
        p.data.e2ee_message.ciphertext = bytes_make(CIPHERTEXT, sizeof(CIPHERTEXT));
        size_t len = 0;
        CHECK(proto_packet_encode(&p, frame, sizeof(frame), &len) == ERR_OK);
        CHECK(seglog_append(log, channel_id, i + 1u, author_id, p.data.e2ee_message.sent_at_ms,
                            (uint8_t)PACKET_E2EE_MESSAGE, (uint8_t)PROTO_FLAG_E2EE, bytes_make(frame, len)) == ERR_OK);
    }
}

static void seed_history(LiveHub *lh, Seed *seed) {
    HubConfig cfg = live_hub_config(lh);
    Hub *hub = NULL;
    CHECK(hub_create(&cfg, &hub) == ERR_OK);
    hub_destroy(&hub);

    int64_t now_ms = (int64_t)time(NULL) * 1000;
    ServerDb *db = NULL;
    SegmentLog *log = NULL;
    BlobStore *blobs = NULL;
    SegLogConfig seg = {.dir = lh->seg_dir};
    CHECK(sdb_open(lh->db_path, &db) == ERR_OK);
    CHECK(seglog_open(&seg, NULL, NULL, &log) == ERR_OK);
    CHECK(blob_store_open(lh->blob_dir, &blobs) == ERR_OK);
    uint8_t token_hash[SDB_TOKEN_HASH_BYTES] = {3};
    uint64_t archivist = 0;
    uint64_t old_channel = 0;
    CHECK(sdb_insert_user(db, str_from_cstr("archivist"), token_hash, NULL, now_ms - 100 * DAY_MS, &archivist) ==
          ERR_OK);
    CHECK(sdb_set_user_banned(db, archivist, now_ms - 50 * DAY_MS) == ERR_OK);
    CHECK(sdb_insert_channel(db, str_from_cstr("old-news"), archivist, 0, now_ms - 100 * DAY_MS, &old_channel) ==
          ERR_OK);
    seed_records(log, old_channel, archivist, now_ms);
    uint8_t data[128];
    memset(data, 'o', sizeof(data));
    CHECK(blob_store_put(blobs, bytes_make(data, sizeof(data)), seed->orphan_sha) == ERR_OK);
    CHECK(sdb_record_blob(db, seed->orphan_sha, sizeof(data), archivist, now_ms - 60 * DAY_MS) == ERR_OK);
    blob_store_close(&blobs);
    seglog_close(&log);
    sdb_close(&db);
}

static void live_hub_start(LiveHub *lh, Seed *seed) {
    memset(lh, 0, sizeof(*lh));
    snprintf(lh->dir, sizeof(lh->dir), "/tmp/clack-part21-XXXXXX");
    CHECK(mkdtemp(lh->dir) != NULL);
    snprintf(lh->db_path, sizeof(lh->db_path), "%s/server.db", lh->dir);
    snprintf(lh->seg_dir, sizeof(lh->seg_dir), "%s/server-segments", lh->dir);
    snprintf(lh->blob_dir, sizeof(lh->blob_dir), "%s/server-blobs", lh->dir);
    snprintf(lh->export_dir, sizeof(lh->export_dir), "%s/exports", lh->dir);
    seed_history(lh, seed);
    HubConfig cfg = live_hub_config(lh);
    CHECK(hub_create(&cfg, &lh->hub) == ERR_OK);
    lh->port = hub_port(lh->hub);
    CHECK(pthread_create(&lh->thread, NULL, hub_thread_fn, lh) == 0);
    lh->is_running = true;
}

typedef struct {
    uint64_t channel_id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    uint32_t member_epoch;
    ProtoPostingPolicy posting_policy;
} ChannelRecord;

typedef struct {
    const char *name;
    Transport *t;
    uint64_t user_id;
    uint32_t welcome_count;
    uint32_t disconnect_count;
    ErrCode last_disconnect;
    ErrCode last_error;
    uint32_t error_count;
    ProtoRole roles[MAX_IDS];
    ProtoPresence presence[MAX_IDS];
    char names[MAX_IDS][PROTO_MAX_NAME_BYTES + 1];
    ChannelRecord channels[MAX_CHANNELS];
    uint32_t channel_count;
    uint32_t msg_count;
    uint64_t last_msg_id;
    uint64_t last_msg_author;
    uint32_t warning_count;
    uint64_t warning_channel_id;
    uint64_t warning_message_id;
    uint64_t warning_by_user_id;
    char warning_note[PROTO_MAX_REPORT_NOTE_BYTES + 1];
    uint32_t left_count;
    uint64_t left_by[MAX_CHANNELS];
    uint64_t left_user[MAX_CHANNELS];
    uint32_t result_count;
    uint8_t result_op;
    ErrCode result_error;
    uint64_t result_target;
    uint64_t result_value;
    char result_text[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
    uint32_t audit_count;
    uint32_t audit_denied;
    uint32_t audit_role_changed;
    uint32_t audit_deactivated;
    uint32_t list_done_count;
    uint32_t stats_count;
    bool stats_has_health;
    uint8_t stats_health_flags;
    uint32_t stats_users_online;
    uint32_t stats_connections_active;
    uint64_t stats_rss_bytes;
    uint64_t stats_segment_records;
} Client;

static ChannelRecord *client_channel(Client *c, uint64_t channel_id) {
    for (uint32_t i = 0; i < c->channel_count; i++) {
        if (c->channels[i].channel_id == channel_id) {
            return &c->channels[i];
        }
    }
    return NULL;
}

static ChannelRecord *client_channel_named(Client *c, const char *name) {
    for (uint32_t i = 0; i < c->channel_count; i++) {
        if (strcmp(c->channels[i].name, name) == 0) {
            return &c->channels[i];
        }
    }
    return NULL;
}

static void send_cmd(Client *c, NetCommand *cmd) {
    CHECK(transport_send(c->t, cmd) == ERR_OK);
}

static void on_channel(Client *c, const NetEvent *evt) {
    ChannelRecord *rec = client_channel(c, evt->data.channel.channel_id);
    if (rec == NULL) {
        CHECK(c->channel_count < MAX_CHANNELS);
        rec = &c->channels[c->channel_count++];
        NetCommand sync = {.type = NET_CMD_SYNC};
        sync.data.sync.channel_id = evt->data.channel.channel_id;
        send_cmd(c, &sync);
    }
    rec->channel_id = evt->data.channel.channel_id;
    snprintf(rec->name, sizeof(rec->name), "%s", evt->data.channel.name);
    rec->member_epoch = evt->data.channel.member_epoch;
    rec->posting_policy = evt->data.channel.posting_policy;
}

static void on_user(Client *c, const NetEvent *evt) {
    uint64_t uid = evt->data.user.user_id;
    if (uid < MAX_IDS) {
        c->roles[uid] = evt->data.user.role;
        c->presence[uid] = evt->data.user.presence;
        snprintf(c->names[uid], sizeof(c->names[uid]), "%s", evt->data.user.name);
    }
}

static void on_admin_result(Client *c, const NetEvent *evt) {
    c->result_count++;
    c->result_op = evt->data.admin_result.op;
    c->result_error = evt->data.admin_result.error;
    c->result_target = evt->data.admin_result.target_id;
    c->result_value = evt->data.admin_result.value;
    snprintf(c->result_text, sizeof(c->result_text), "%s", evt->data.admin_result.text);
}

static void on_audit(Client *c, const NetEvent *evt) {
    c->audit_count++;
    switch (evt->data.admin_audit.action) {
    case 2:  c->audit_role_changed++; break;
    case 3:  c->audit_deactivated++; break;
    case 24: c->audit_denied++; break;
    default: break;
    }
}

static void on_member_left(Client *c, const NetEvent *evt) {
    if (c->left_count < MAX_CHANNELS) {
        c->left_by[c->left_count] = evt->data.member_left.by_user_id;
        c->left_user[c->left_count] = evt->data.member_left.user_id;
        c->left_count++;
    }
}

static void client_handle(Client *c, const NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_WELCOME:
        c->welcome_count++;
        c->user_id = evt->data.welcome.user_id;
        break;
    case NET_EVT_DISCONNECTED:
        c->disconnect_count++;
        c->last_disconnect = evt->data.disconnected.reason;
        break;
    case NET_EVT_SERVER_ERROR:
        c->error_count++;
        c->last_error = evt->data.server_error.code;
        break;
    case NET_EVT_USER:              on_user(c, evt); break;
    case NET_EVT_CHANNEL:           on_channel(c, evt); break;
    case NET_EVT_E2EE_MESSAGE:
        c->msg_count++;
        c->last_msg_id = evt->data.e2ee_message.message_id;
        c->last_msg_author = evt->data.e2ee_message.author_id;
        break;
    case NET_EVT_MODERATION:
        if (evt->data.moderation.kind == PROTO_MODERATION_WARNING) {
            c->warning_count++;
            c->warning_channel_id = evt->data.moderation.channel_id;
            c->warning_message_id = evt->data.moderation.message_id;
            c->warning_by_user_id = evt->data.moderation.by_user_id;
            snprintf(c->warning_note, sizeof(c->warning_note), "%s", evt->data.moderation.note);
        }
        break;
    case NET_EVT_MEMBER_LEFT:       on_member_left(c, evt); break;
    case NET_EVT_ADMIN_RESULT:      on_admin_result(c, evt); break;
    case NET_EVT_ADMIN_AUDIT:       on_audit(c, evt); break;
    case NET_EVT_ADMIN_STATS:
        c->stats_count++;
        c->stats_has_health = evt->data.admin_stats.has_health;
        c->stats_health_flags = evt->data.admin_stats.health_flags;
        c->stats_users_online = evt->data.admin_stats.users_online;
        c->stats_connections_active = evt->data.admin_stats.connections_active;
        c->stats_rss_bytes = evt->data.admin_stats.resident_memory_bytes;
        c->stats_segment_records = evt->data.admin_stats.segment_records;
        break;
    case NET_EVT_ADMIN_LIST_DONE:   c->list_done_count++; break;
    default:
        break;
    }
}

static void client_drain(Client *c) {
    NetEvent evt = {0};
    while (c->t != NULL && transport_poll_event(c->t, &evt)) {
        client_handle(c, &evt);
        net_event_release(&evt);
    }
}

static void pump(Client **clients, size_t count) {
    for (size_t k = 0; k < count; k++) {
        client_drain(clients[k]);
    }
    test_sleep_us(5000);
}

#define PUMP_UNTIL(clients, count, done)                           \
    do {                                                           \
        for (int pump_i = 0; pump_i < 2000 && !(done); pump_i++) { \
            pump((clients), (count));                              \
        }                                                          \
    } while (0)

static void client_connect(Client *c, uint16_t port, NetAuthMethod method) {
    NetCredentials creds = {0};
    snprintf(creds.user_name, sizeof(creds.user_name), "%s", c->name);
    creds.method = method;
    snprintf(creds.password, sizeof(creds.password), "%s", TEST_PASSWORD);
    creds.password_len = strlen(TEST_PASSWORD);
    CHECK(transport_start(&creds, NULL, NULL, &c->t) == ERR_OK);
    net_credentials_wipe(&creds);
    NetCommand conn = {.type = NET_CMD_CONNECT};
    snprintf(conn.data.connect.host, sizeof(conn.data.connect.host), "127.0.0.1");
    conn.data.connect.port = port;
    send_cmd(c, &conn);
}

static void client_start(Client *c, const char *name, uint16_t port) {
    memset(c, 0, sizeof(*c));
    c->name = name;
    client_connect(c, port, NET_AUTH_REGISTER);
    Client *one[1] = {c};
    PUMP_UNTIL(one, 1, c->welcome_count > 0);
    CHECK(c->welcome_count == 1 && c->user_id != 0 && c->user_id < MAX_IDS);
}

static void client_stop(Client *c) {
    if (c->t != NULL) {
        transport_stop(&c->t);
    }
}

static ErrCode admin_text(Client *c, Client **all, size_t count, ProtoAdminOp op, uint64_t target,
                          uint32_t value, const char *text) {
    NetCommand cmd = {0};
    CHECK(net_command_make_admin(op, target, 0, value, str_from_cstr(text), &cmd) == ERR_OK);
    uint32_t before = c->result_count;
    send_cmd(c, &cmd);
    PUMP_UNTIL(all, count, c->result_count > before);
    CHECK(c->result_count > before);
    CHECK(c->result_op == (uint8_t)op);
    return (c->result_count > before) ? c->result_error : ERR_TIMEOUT;
}

static ErrCode admin(Client *c, Client **all, size_t count, ProtoAdminOp op, uint64_t target, uint32_t value) {
    return admin_text(c, all, count, op, target, value, "");
}

static uint64_t report_message(Client *c, Client **all, size_t count, uint64_t channel_id, uint64_t message_id) {
    NetCommand cmd = {0};
    CHECK(net_command_make_report(channel_id, message_id, PROTO_REPORT_SPAM, str_from_cstr("reported"),
                                  bytes_make(NULL, 0), &cmd) == ERR_OK);
    uint32_t before = c->result_count;
    send_cmd(c, &cmd);
    PUMP_UNTIL(all, count, c->result_count > before);
    CHECK(c->result_count > before && c->result_op == 0 && c->result_error == ERR_OK);
    return c->result_target;
}

static bool admin_list(Client *c, Client **all, size_t count, ProtoAdminOp op, uint32_t value) {
    NetCommand cmd = {0};
    CHECK(net_command_make_admin(op, 0, 0, value, str_from_cstr(""), &cmd) == ERR_OK);
    uint32_t results = c->result_count;
    uint32_t done = c->list_done_count;
    send_cmd(c, &cmd);
    PUMP_UNTIL(all, count, c->result_count > results || c->list_done_count > done);
    return c->list_done_count > done && c->result_count == results;
}

static void post(Client *c, uint64_t channel_id, uint64_t nonce) {
    static const uint8_t OPAQUE[48] = {1, 2, 3};
    NetCommand cmd = {0};
    CHECK(net_command_make_send_e2ee(channel_id, nonce, bytes_make(OPAQUE, sizeof(OPAQUE)), &cmd) == ERR_OK);
    send_cmd(c, &cmd);
}

static void join(Client *c, uint64_t channel_id) {
    NetCommand cmd = {.type = NET_CMD_CHANNEL_JOIN};
    cmd.data.channel_join.channel_id = channel_id;
    send_cmd(c, &cmd);
}

typedef struct {
    LiveHub lh;
    Seed seed;
    Client alice;
    Client bob;
    Client carol;
    Client *all[3];
} Fixture;

static void test_roles(Fixture *f) {
    Client *alice = &f->alice, *bob = &f->bob, *carol = &f->carol;
    PUMP_UNTIL(f->all, 3, alice->roles[alice->user_id] == PROTO_ROLE_OWNER);
    CHECK(alice->roles[alice->user_id] == PROTO_ROLE_OWNER);
    CHECK(alice->roles[carol->user_id] == PROTO_ROLE_MEMBER);

    CHECK(!admin_list(carol, f->all, 3, PROTO_ADMIN_LIST_USERS, 0));
    CHECK(carol->result_error == ERR_FORBIDDEN);
    CHECK(admin(carol, f->all, 3, PROTO_ADMIN_SET_ROLE, carol->user_id, PROTO_ROLE_ADMIN) == ERR_FORBIDDEN);
    CHECK(admin(carol, f->all, 3, PROTO_ADMIN_DEACTIVATE, bob->user_id, 0) == ERR_FORBIDDEN);

    CHECK(admin(alice, f->all, 3, PROTO_ADMIN_SET_ROLE, bob->user_id, PROTO_ROLE_ADMIN) == ERR_OK);
    PUMP_UNTIL(f->all, 3, carol->roles[bob->user_id] == PROTO_ROLE_ADMIN);
    CHECK(carol->roles[bob->user_id] == PROTO_ROLE_ADMIN);

    CHECK(admin(bob, f->all, 3, PROTO_ADMIN_SET_ROLE, alice->user_id, PROTO_ROLE_MEMBER) == ERR_FORBIDDEN);
    CHECK(admin(bob, f->all, 3, PROTO_ADMIN_DEACTIVATE, alice->user_id, 0) == ERR_FORBIDDEN);
    CHECK(admin(bob, f->all, 3, PROTO_ADMIN_SET_ROLE, carol->user_id, PROTO_ROLE_OWNER) == ERR_FORBIDDEN);
    CHECK(admin(bob, f->all, 3, PROTO_ADMIN_EXPORT, 0, 0) == ERR_FORBIDDEN);
    CHECK(admin_list(bob, f->all, 3, PROTO_ADMIN_LIST_USERS, 0));
    CHECK(alice->roles[alice->user_id] == PROTO_ROLE_OWNER);
}

static uint64_t make_announcements(Fixture *f) {
    Client *alice = &f->alice, *bob = &f->bob, *carol = &f->carol;
    NetCommand cmd = {.type = NET_CMD_CREATE_CHANNEL};
    snprintf(cmd.data.create_channel.name, sizeof(cmd.data.create_channel.name), "announcements");
    cmd.data.create_channel.visibility = PROTO_VISIBILITY_PUBLIC;
    send_cmd(alice, &cmd);
    PUMP_UNTIL(f->all, 3, client_channel_named(alice, "announcements") != NULL);
    ChannelRecord *rec = client_channel_named(alice, "announcements");
    CHECK(rec != NULL);
    uint64_t id = (rec != NULL) ? rec->channel_id : 0;
    join(bob, id);
    join(carol, id);
    PUMP_UNTIL(f->all, 3, client_channel(bob, id) != NULL && client_channel(carol, id) != NULL);
    CHECK(admin(alice, f->all, 3, PROTO_ADMIN_CHANNEL_POSTING, id, PROTO_POST_MANAGERS) == ERR_OK);
    PUMP_UNTIL(f->all, 3, client_channel(carol, id) != NULL &&
                              client_channel(carol, id)->posting_policy == PROTO_POST_MANAGERS);
    CHECK(client_channel(carol, id) != NULL && client_channel(carol, id)->posting_policy == PROTO_POST_MANAGERS);
    return id;
}

static void test_posting_policy(Fixture *f, uint64_t announcements) {
    Client *alice = &f->alice, *bob = &f->bob, *carol = &f->carol;
    uint32_t carol_errors = carol->error_count;
    uint32_t bob_msgs = bob->msg_count;
    post(carol, announcements, 101);
    PUMP_UNTIL(f->all, 3, carol->error_count > carol_errors);
    CHECK(carol->error_count > carol_errors);
    CHECK(carol->last_error == ERR_POSTING_RESTRICTED);
    post(alice, announcements, 102);
    post(bob, announcements, 103);
    PUMP_UNTIL(f->all, 3, bob->msg_count >= bob_msgs + 2);
    CHECK(bob->msg_count == bob_msgs + 2);
    CHECK(carol->last_error == ERR_POSTING_RESTRICTED);
}

static void test_moderation_warnings(Fixture *f, uint64_t general_id) {
    Client *alice = &f->alice, *bob = &f->bob, *carol = &f->carol;
    uint32_t before_msgs = bob->msg_count;
    post(carol, general_id, 202);
    PUMP_UNTIL(f->all, 3, bob->msg_count > before_msgs);
    uint64_t msg1 = bob->last_msg_id;
    CHECK(msg1 != 0 && bob->last_msg_author == carol->user_id);

    uint64_t report1 = report_message(bob, f->all, 3, general_id, msg1);
    CHECK(report1 != 0);
    CHECK(admin_text(alice, f->all, 3, PROTO_ADMIN_REPORT_RESOLVE, report1, PROTO_REPORT_WARN,
                     "Please keep it civil") == ERR_OK);
    PUMP_UNTIL(f->all, 3, carol->warning_count == 1u);
    CHECK(carol->warning_count == 1u);
    CHECK(carol->warning_channel_id == general_id);
    CHECK(carol->warning_message_id == msg1);
    CHECK(carol->warning_by_user_id == alice->user_id);
    CHECK(strcmp(carol->warning_note, "Please keep it civil") == 0);

    before_msgs = bob->msg_count;
    post(carol, general_id, 203);
    PUMP_UNTIL(f->all, 3, bob->msg_count > before_msgs);
    uint64_t msg2 = bob->last_msg_id;
    CHECK(msg2 > msg1 && bob->last_msg_author == carol->user_id);

    client_stop(carol);
    PUMP_UNTIL(f->all, 2, alice->presence[carol->user_id] == PROTO_PRESENCE_OFFLINE);
    CHECK(alice->presence[carol->user_id] == PROTO_PRESENCE_OFFLINE);

    uint64_t report2 = report_message(bob, f->all, 2, general_id, msg2);
    CHECK(report2 != 0);
    CHECK(admin_text(alice, f->all, 2, PROTO_ADMIN_REPORT_RESOLVE, report2, PROTO_REPORT_WARN,
                     "Follow workspace rules") == ERR_OK);

    client_connect(carol, f->lh.port, NET_AUTH_LOGIN);
    PUMP_UNTIL(f->all, 3, carol->warning_count == 2u);
    CHECK(carol->warning_count == 2u);
    CHECK(carol->warning_channel_id == general_id);
    CHECK(carol->warning_message_id == msg2);
    CHECK(carol->warning_by_user_id == alice->user_id);
    CHECK(strcmp(carol->warning_note, "Follow workspace rules") == 0);

    uint32_t welcomes = carol->welcome_count;
    client_stop(carol);
    PUMP_UNTIL(f->all, 2, alice->presence[carol->user_id] == PROTO_PRESENCE_OFFLINE);
    client_connect(carol, f->lh.port, NET_AUTH_LOGIN);
    PUMP_UNTIL(f->all, 3, carol->welcome_count > welcomes && alice->presence[carol->user_id] == PROTO_PRESENCE_ONLINE);
    for (int i = 0; i < 15; i++) {
        pump(f->all, 3);
    }
    CHECK(carol->warning_count == 2u);
}

static void test_ban(Fixture *f, uint64_t general, uint64_t announcements) {
    Client *alice = &f->alice, *bob = &f->bob, *carol = &f->carol;
    uint32_t general_epoch = client_channel(alice, general)->member_epoch;
    uint32_t news_epoch = client_channel(alice, announcements)->member_epoch;
    CHECK(admin(bob, f->all, 3, PROTO_ADMIN_DEACTIVATE, carol->user_id, 0) == ERR_OK);
    PUMP_UNTIL(f->all, 3, carol->disconnect_count > 0 && alice->left_count >= 2 &&
                              client_channel(alice, general)->member_epoch > general_epoch &&
                              client_channel(alice, announcements)->member_epoch > news_epoch);
    CHECK(carol->disconnect_count > 0);
    uint32_t by_bob = 0;
    for (uint32_t i = 0; i < alice->left_count; i++) {
        by_bob += (alice->left_user[i] == carol->user_id && alice->left_by[i] == bob->user_id) ? 1u : 0u;
    }
    CHECK(by_bob == 2);
    CHECK(client_channel(alice, general)->member_epoch > general_epoch);
    CHECK(client_channel(alice, announcements)->member_epoch > news_epoch);
    client_stop(carol);

    Client again = {.name = "carol"};
    client_connect(&again, f->lh.port, NET_AUTH_LOGIN);
    Client *one[1] = {&again};
    PUMP_UNTIL(one, 1, again.last_disconnect == ERR_ACCOUNT_DISABLED || again.last_error == ERR_ACCOUNT_DISABLED);
    CHECK(again.welcome_count == 0);
    CHECK(again.last_disconnect == ERR_ACCOUNT_DISABLED || again.last_error == ERR_ACCOUNT_DISABLED);
    client_stop(&again);
    f->all[2] = &f->alice;
}

static void test_audit(Fixture *f) {
    Client *alice = &f->alice;
    CHECK(admin_list(alice, f->all, 3, PROTO_ADMIN_AUDIT_QUERY, 100));
    CHECK(alice->audit_count >= 6);
    CHECK(alice->audit_role_changed == 1);
    CHECK(alice->audit_deactivated == 1);
    CHECK(alice->audit_denied >= 7);
}

static void test_health_stats(Fixture *f) {
    Client *alice = &f->alice;
    NetCommand cmd = {0};
    CHECK(net_command_make_admin(PROTO_ADMIN_STORAGE_STATS, 0, 0, 0, str_from_cstr(""), &cmd) == ERR_OK);
    uint32_t before = alice->stats_count;
    send_cmd(alice, &cmd);
    PUMP_UNTIL(f->all, 3, alice->stats_count > before);
    CHECK(alice->stats_count > before);
    CHECK(alice->stats_has_health);
    CHECK((alice->stats_health_flags & PROTO_HEALTH_DB_OK) != 0);
    CHECK((alice->stats_health_flags & PROTO_HEALTH_SEGLOG_OK) != 0);
    CHECK(alice->stats_users_online >= 2u);
    CHECK(alice->stats_connections_active >= 2u);
    CHECK(alice->stats_rss_bytes > 0);
    CHECK(alice->stats_segment_records >= 4u);
}

static void test_retention(Fixture *f) {
    Client *alice = &f->alice;
    CHECK(admin(alice, f->all, 3, PROTO_ADMIN_SET_RETENTION, 0, 30) == ERR_OK);
    CHECK(admin(alice, f->all, 3, PROTO_ADMIN_RUN_RETENTION, 0, 0) == ERR_OK);
    CHECK(alice->result_target == SEEDED_RECORDS);
    CHECK(alice->result_value > 0);
    BlobStore *blobs = NULL;
    CHECK(blob_store_open(f->lh.blob_dir, &blobs) == ERR_OK);
    uint64_t size = 0;
    CHECK(blob_store_stat(blobs, f->seed.orphan_sha, &size) == ERR_NOT_FOUND);
    blob_store_close(&blobs);
    CHECK(admin(alice, f->all, 3, PROTO_ADMIN_RUN_RETENTION, 0, 0) == ERR_OK);
    CHECK(alice->result_target == 0);
}

static void test_export(Fixture *f, uint32_t expected_messages) {
    Client *alice = &f->alice;
    CHECK(admin(alice, f->all, 3, PROTO_ADMIN_EXPORT, 0, 0) == ERR_OK);
    CHECK(strncmp(alice->result_text, "clack-export-workspace-", 23) == 0);
    CHECK(strstr(alice->result_text, "/") == NULL);
    CHECK(alice->result_value > 0);
    char path[700];
    snprintf(path, sizeof(path), "%s/%s", f->lh.export_dir, alice->result_text);
    uint64_t messages = 0;
    uint32_t files = 0;
    CHECK(hub_export_verify_file(path, &messages, &files) == ERR_OK);
    if (messages != expected_messages) {
        fprintf(stderr, "    export holds %llu messages, expected %u\n", (unsigned long long)messages,
                expected_messages);
    }
    CHECK(messages == expected_messages);
    CHECK(files >= 5);

    FILE *zip = fopen(path, "r+b");
    CHECK(zip != NULL);
    if (zip != NULL) {
        CHECK(fseek(zip, 200, SEEK_SET) == 0);
        int c = fgetc(zip);
        CHECK(fseek(zip, 200, SEEK_SET) == 0);
        fputc(c ^ 0x55, zip);
        fclose(zip);
        CHECK(hub_export_verify_file(path, &messages, &files) != ERR_OK);
    }
    unlink(path);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    Fixture f = {0};
    live_hub_start(&f.lh, &f.seed);
    client_start(&f.alice, "alice", f.lh.port);
    client_start(&f.bob, "bob", f.lh.port);
    client_start(&f.carol, "carol", f.lh.port);
    f.all[0] = &f.alice;
    f.all[1] = &f.bob;
    f.all[2] = &f.carol;
    PUMP_UNTIL(f.all, 3, client_channel_named(&f.carol, "general") != NULL);
    ChannelRecord *general = client_channel_named(&f.alice, "general");
    CHECK(general != NULL);
    uint64_t general_id = (general != NULL) ? general->channel_id : 0;

    fprintf(stderr, "- roles\n");
    test_roles(&f);
    fprintf(stderr, "- posting policy\n");
    uint64_t announcements = make_announcements(&f);
    test_posting_policy(&f, announcements);
    post(&f.bob, general_id, 201);
    PUMP_UNTIL(f.all, 3, f.alice.msg_count >= 3);
    fprintf(stderr, "- moderation warnings\n");
    test_moderation_warnings(&f, general_id);
    fprintf(stderr, "- deactivation\n");
    test_ban(&f, general_id, announcements);
    fprintf(stderr, "- audit log\n");
    test_audit(&f);
    fprintf(stderr, "- server health stats\n");
    test_health_stats(&f);
    fprintf(stderr, "- retention\n");
    test_retention(&f);
    fprintf(stderr, "- export\n");
    test_export(&f, 5);

    client_stop(&f.alice);
    client_stop(&f.bob);
    client_stop(&f.carol);
    live_hub_stop(&f.lh);
    return test_finish("part21");
}
