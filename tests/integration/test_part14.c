// Part 14A integration test (protocol v13): pins, typing indicators and read
// cursors against a live hub.
//
//   * Pins sync to every member, survive reconnect (bootstrap replay), are
//     refused for non-members and capped per channel.
//   * TYPING fans out to other members only, is rate-limited per connection
//     (extra packets are dropped silently) and is never persisted: it takes
//     no message id and is not replayed on reconnect.
//   * READ_CURSOR syncs to the user's own devices (mark read and mark
//     unread), reaches other members only when shared, is replayed on
//     reconnect and is refused for non-members and future ids.

#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "crypto/sender_keys.h"
#include "hub.h"
#include "net/transport.h"
#include "test_util.h"
#include "ui/bookmarks.h"
#include "ui/reminders.h"
#include "ui/snippet.h"

#define TEST_PASSWORD "part14-test-password"
#define CHANNEL_NAME  "productivity-room"
#define MAX_RECORDS   256u
#define PIN_CAP       100u  // HUB_MAX_PINS_PER_CHANNEL.

typedef struct {
    Hub *hub;
    pthread_t thread;
    uint16_t port;
    char dir[256];
    char db_path[300];
    char seg_dir[300];
    char blob_dir[300];
} LiveHub;

static void *hub_thread_fn(void *arg) {
    LiveHub *lh = arg;
    (void)hub_run(lh->hub);
    return NULL;
}

static void live_hub_start(LiveHub *lh) {
    memset(lh, 0, sizeof(*lh));
    snprintf(lh->dir, sizeof(lh->dir), "/tmp/clack-part14-XXXXXX");
    CHECK(mkdtemp(lh->dir) != NULL);
    snprintf(lh->db_path, sizeof(lh->db_path), "%s/server.db", lh->dir);
    snprintf(lh->seg_dir, sizeof(lh->seg_dir), "%s/server-segments", lh->dir);
    snprintf(lh->blob_dir, sizeof(lh->blob_dir), "%s/server-blobs", lh->dir);
    HubConfig cfg = {0};
    cfg.port = 0;
    cfg.is_loopback_only = true;
    cfg.db_path = lh->db_path;
    cfg.blob_dir = lh->blob_dir;
    cfg.seg_dir = lh->seg_dir;
    cfg.live.user_rate = (RateLimit){.burst = 400u, .per_second = 400u};
    cfg.password_cost = AUTH_COST_MIN;
    CHECK(hub_create(&cfg, &lh->hub) == ERR_OK);
    lh->port = hub_port(lh->hub);
    CHECK(pthread_create(&lh->thread, NULL, hub_thread_fn, lh) == 0);
}

static void rm_tree_shallow(const char *dir) {
    DIR *d = opendir(dir);
    if (d == NULL) {
        return;
    }
    struct dirent *ent = NULL;
    char path[512];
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
    hub_request_stop(lh->hub);
    pthread_join(lh->thread, NULL);
    hub_destroy(&lh->hub);
    rm_tree_shallow(lh->seg_dir);
    rm_tree_shallow(lh->blob_dir);
    rm_tree_shallow(lh->dir);
}

typedef struct {
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t user_id;  // pinned_by, typing user or cursor owner.
    int64_t at_ms;
    bool is_pinned;
} Record;

typedef struct {
    const char *name;
    Transport *t;
    uint64_t user_id;
    uint8_t token[PROTO_TOKEN_BYTES];
    bool has_token;
    uint64_t channel_id;
    uint64_t channel2_id;
    uint64_t msg_ids[MAX_RECORDS];
    uint32_t msg_count;
    Record pins[MAX_RECORDS];
    uint32_t pin_count;
    Record typing[MAX_RECORDS];
    uint32_t typing_count;
    Record cursors[MAX_RECORDS];
    uint32_t cursor_count;
    uint64_t sched_ids[MAX_RECORDS];
    ProtoScheduledStatus sched_statuses[MAX_RECORDS];
    uint32_t sched_count;
    uint32_t sched_list_done_count;
    uint32_t e2ee_count;
    uint64_t e2ee_channel_ids[MAX_RECORDS];
    uint8_t e2ee_last_ct[4096];
    size_t e2ee_last_ct_len;
    uint32_t bsync_count;
    uint64_t bsync_version;
    uint8_t bsync_blob[4096];
    size_t bsync_blob_len;
    uint32_t forbidden_count;
    uint32_t limit_count;
} Client;

static void record_push(Record *list, uint32_t *count, Record rec) {
    if (*count < MAX_RECORDS) {
        list[*count] = rec;
    }
    (*count)++;
}

static void client_on_error(Client *c, ErrCode code) {
    if (code == ERR_FORBIDDEN) {
        c->forbidden_count++;
    }
    if (code == ERR_LIMIT_REACHED) {
        c->limit_count++;
    }
}

static void client_handle(Client *c, const NetEvent *evt) {
    Record rec = {0};
    switch (evt->type) {
    case NET_EVT_WELCOME:
        c->user_id = evt->data.welcome.user_id;
        if (evt->data.welcome.has_new_token) {
            memcpy(c->token, evt->data.welcome.token, PROTO_TOKEN_BYTES);
            c->has_token = true;
        }
        break;
    case NET_EVT_CHANNEL:
        if (!evt->data.channel.is_dm && strcmp(evt->data.channel.name, CHANNEL_NAME) == 0) {
            c->channel_id = evt->data.channel.channel_id;
            // The hub only fans live messages out to connections that have
            // synced the channel.
            NetCommand sync = {.type = NET_CMD_SYNC};
            sync.data.sync.channel_id = c->channel_id;
            CHECK(transport_send(c->t, &sync) == ERR_OK);
        } else if (!evt->data.channel.is_dm && strcmp(evt->data.channel.name, "forward-dst") == 0) {
            c->channel2_id = evt->data.channel.channel_id;
            NetCommand sync = {.type = NET_CMD_SYNC};
            sync.data.sync.channel_id = c->channel2_id;
            CHECK(transport_send(c->t, &sync) == ERR_OK);
        }
        break;
    case NET_EVT_MESSAGE:
        if (c->msg_count < MAX_RECORDS) {
            c->msg_ids[c->msg_count++] = evt->data.message.message_id;
        }
        break;
    case NET_EVT_PIN_UPDATE:
        rec.channel_id = evt->data.pin_update.channel_id;
        rec.message_id = evt->data.pin_update.message_id;
        rec.user_id = evt->data.pin_update.pinned_by;
        rec.at_ms = evt->data.pin_update.pinned_at_ms;
        rec.is_pinned = evt->data.pin_update.is_pinned;
        record_push(c->pins, &c->pin_count, rec);
        break;
    case NET_EVT_TYPING:
        rec.channel_id = evt->data.typing.channel_id;
        rec.user_id = evt->data.typing.user_id;
        record_push(c->typing, &c->typing_count, rec);
        break;
    case NET_EVT_READ_CURSOR:
        rec.channel_id = evt->data.read_cursor.channel_id;
        rec.message_id = evt->data.read_cursor.last_read_message_id;
        rec.user_id = evt->data.read_cursor.user_id;
        rec.at_ms = evt->data.read_cursor.read_at_ms;
        record_push(c->cursors, &c->cursor_count, rec);
        break;
    case NET_EVT_SCHEDULED_ITEM:
        if (c->sched_count < MAX_RECORDS) {
            c->sched_ids[c->sched_count] = evt->data.scheduled_item.scheduled_id;
            c->sched_statuses[c->sched_count] = evt->data.scheduled_item.status;
            c->sched_count++;
        }
        break;
    case NET_EVT_SCHEDULED_LIST_DONE:
        c->sched_list_done_count++;
        break;
    case NET_EVT_BOOKMARK_SYNC:
        c->bsync_version = evt->data.bookmark_sync.version;
        if (evt->data.bookmark_sync.blob != NULL &&
            evt->data.bookmark_sync.blob_len <= sizeof(c->bsync_blob)) {
            memcpy(c->bsync_blob, evt->data.bookmark_sync.blob, evt->data.bookmark_sync.blob_len);
            c->bsync_blob_len = evt->data.bookmark_sync.blob_len;
        }
        c->bsync_count++;
        break;
    case NET_EVT_E2EE_MESSAGE:
        if (c->e2ee_count < MAX_RECORDS) {
            c->e2ee_channel_ids[c->e2ee_count] = evt->data.e2ee_message.channel_id;
        }
        if (evt->data.e2ee_message.ciphertext != NULL &&
            evt->data.e2ee_message.ciphertext_len <= sizeof(c->e2ee_last_ct)) {
            memcpy(c->e2ee_last_ct, evt->data.e2ee_message.ciphertext,
                   evt->data.e2ee_message.ciphertext_len);
            c->e2ee_last_ct_len = evt->data.e2ee_message.ciphertext_len;
        }
        c->e2ee_count++;
        break;
    case NET_EVT_SERVER_ERROR:
        client_on_error(c, evt->data.server_error.code);
        break;
    default:
        break;
    }
}

static void client_drain(Client *c) {
    if (c == NULL || c->t == NULL) {
        return;
    }
    NetEvent evt = {0};
    while (transport_poll_event(c->t, &evt)) {
        client_handle(c, &evt);
        net_event_release(&evt);
    }
}

static void client_connect(Client *c, uint16_t port, bool use_token) {
    NetCredentials creds = {0};
    snprintf(creds.user_name, sizeof(creds.user_name), "%s", c->name);
    if (use_token) {
        creds.method = NET_AUTH_TOKEN;
        memcpy(creds.token, c->token, PROTO_TOKEN_BYTES);
    } else {
        creds.method = NET_AUTH_REGISTER;
        snprintf(creds.password, sizeof(creds.password), "%s", TEST_PASSWORD);
        creds.password_len = strlen(TEST_PASSWORD);
    }
    CHECK(transport_start(&creds, NULL, NULL, &c->t) == ERR_OK);
    net_credentials_wipe(&creds);
    NetCommand conn = {.type = NET_CMD_CONNECT};
    snprintf(conn.data.connect.host, sizeof(conn.data.connect.host), "127.0.0.1");
    conn.data.connect.port = port;
    CHECK(transport_send(c->t, &conn) == ERR_OK);
}

// A fresh connection for an already registered user (a second device or a
// reconnect). Only the token and name carry over; every counter restarts.
static void client_reconnect_as(Client *fresh, const Client *from, uint16_t port) {
    memset(fresh, 0, sizeof(*fresh));
    fresh->name = from->name;
    memcpy(fresh->token, from->token, PROTO_TOKEN_BYTES);
    fresh->has_token = from->has_token;
    client_connect(fresh, port, true);
}

static void client_stop(Client *c) {
    if (c->t != NULL) {
        transport_stop(&c->t);
    }
}

static void pump(Client **clients, size_t n, int steps) {
    for (int i = 0; i < steps; i++) {
        for (size_t k = 0; k < n; k++) {
            client_drain(clients[k]);
        }
        test_sleep_us(5000);
    }
}

// Pumps until `*counter` reaches `want` (or ~4 s pass).
static void pump_until(Client **clients, size_t n, const uint32_t *counter, uint32_t want) {
    for (int i = 0; i < 800 && *counter < want; i++) {
        pump(clients, n, 1);
    }
}

static void send_cmd(Client *c, NetCommand *cmd) {
    CHECK(transport_send(c->t, cmd) == ERR_OK);
}

static void send_text(Client *c, const char *text) {
    NetCommand cmd = {0};
    CHECK(net_command_make_send_text(c->channel_id, str_from_cstr(text), &cmd) == ERR_OK);
    send_cmd(c, &cmd);
}

static void send_pin(Client *c, uint64_t channel_id, uint64_t message_id, bool is_pinned) {
    NetCommand cmd = {.type = NET_CMD_PIN_SET};
    cmd.data.pin_set.channel_id = channel_id;
    cmd.data.pin_set.message_id = message_id;
    cmd.data.pin_set.is_pinned = is_pinned;
    send_cmd(c, &cmd);
}

static void send_typing(Client *c, uint64_t channel_id) {
    NetCommand cmd = {.type = NET_CMD_TYPING};
    cmd.data.typing.channel_id = channel_id;
    send_cmd(c, &cmd);
}

static void send_cursor(Client *c, uint64_t channel_id, uint64_t last_read, bool share) {
    NetCommand cmd = {.type = NET_CMD_READ_CURSOR};
    cmd.data.read_cursor.channel_id = channel_id;
    cmd.data.read_cursor.last_read_message_id = last_read;
    cmd.data.read_cursor.share_receipt = share;
    send_cmd(c, &cmd);
}

static bool has_pin(const Client *c, uint64_t message_id, bool is_pinned) {
    for (uint32_t i = 0; i < c->pin_count && i < MAX_RECORDS; i++) {
        if (c->pins[i].message_id == message_id && c->pins[i].is_pinned == is_pinned) {
            return true;
        }
    }
    return false;
}

static const Record *last_cursor(const Client *c, uint64_t user_id) {
    const Record *found = NULL;
    for (uint32_t i = 0; i < c->cursor_count && i < MAX_RECORDS; i++) {
        if (c->cursors[i].user_id == user_id) {
            found = &c->cursors[i];
        }
    }
    return found;
}

// --- Fixture: alice owns the channel, bob is invited, carol is an outsider.

typedef struct {
    LiveHub lh;
    Client alice;
    Client bob;
    Client carol;
    uint64_t channel_id;
} Fixture;

static void fixture_setup(Fixture *f) {
    memset(f, 0, sizeof(*f));
    live_hub_start(&f->lh);
    f->alice.name = "alice";
    f->bob.name = "bob";
    f->carol.name = "carol";
    client_connect(&f->alice, f->lh.port, false);
    client_connect(&f->bob, f->lh.port, false);
    client_connect(&f->carol, f->lh.port, false);
    Client *all[] = {&f->alice, &f->bob, &f->carol};
    for (int i = 0; i < 800 && (f->alice.user_id == 0 || f->bob.user_id == 0 || f->carol.user_id == 0); i++) {
        pump(all, 3, 1);
    }
    CHECK(f->alice.user_id != 0 && f->bob.user_id != 0 && f->carol.user_id != 0);

    NetCommand create = {.type = NET_CMD_CREATE_CHANNEL};
    snprintf(create.data.create_channel.name, sizeof(create.data.create_channel.name), "%s", CHANNEL_NAME);
    send_cmd(&f->alice, &create);
    for (int i = 0; i < 800 && f->alice.channel_id == 0; i++) {
        pump(all, 3, 1);
    }
    NetCommand inv = {.type = NET_CMD_INVITE};
    inv.data.invite.channel_id = f->alice.channel_id;
    snprintf(inv.data.invite.user_name, sizeof(inv.data.invite.user_name), "bob");
    send_cmd(&f->alice, &inv);
    for (int i = 0; i < 800 && f->bob.channel_id == 0; i++) {
        pump(all, 3, 1);
    }
    CHECK(f->alice.channel_id != 0 && f->bob.channel_id == f->alice.channel_id);
    CHECK(f->carol.channel_id == 0);
    f->channel_id = f->alice.channel_id;
}

static void fixture_teardown(Fixture *f) {
    client_stop(&f->alice);
    client_stop(&f->bob);
    client_stop(&f->carol);
    live_hub_stop(&f->lh);
}

// Posts `n` messages as alice and waits until bob has them all.
static void post_messages(Fixture *f, uint32_t n) {
    Client *all[] = {&f->alice, &f->bob, &f->carol};
    uint32_t want = f->bob.msg_count + n;
    char text[32];
    for (uint32_t i = 0; i < n; i++) {
        snprintf(text, sizeof(text), "message %u", i);
        send_text(&f->alice, text);
    }
    pump_until(all, 3, &f->bob.msg_count, want);
    CHECK(f->bob.msg_count == want);
}

// --- Pins ----------------------------------------------------------------

static void test_pins_sync_and_reconnect(void) {
    Fixture f;
    fixture_setup(&f);
    Client *all[] = {&f.alice, &f.bob, &f.carol};
    post_messages(&f, 3);
    uint64_t m1 = f.bob.msg_ids[0];
    uint64_t m2 = f.bob.msg_ids[1];

    // Bob pins; both members see it, the outsider does not.
    send_pin(&f.bob, f.channel_id, m1, true);
    pump_until(all, 3, &f.alice.pin_count, 1);
    pump(all, 3, 10);
    CHECK(has_pin(&f.alice, m1, true) && has_pin(&f.bob, m1, true));
    CHECK(f.alice.pins[0].user_id == f.bob.user_id && f.alice.pins[0].at_ms > 0);
    CHECK(f.carol.pin_count == 0);

    // Pinning twice is a no-op: no second fan-out.
    send_pin(&f.alice, f.channel_id, m1, true);
    send_pin(&f.alice, f.channel_id, m2, true);
    pump_until(all, 3, &f.bob.pin_count, 2);
    pump(all, 3, 10);
    CHECK(f.bob.pin_count == 2 && has_pin(&f.bob, m2, true));

    // Non-member and bogus targets are refused; nothing fans out.
    send_pin(&f.carol, f.channel_id, m1, false);
    send_pin(&f.alice, f.channel_id, m2 + 1000u, true);
    pump_until(all, 3, &f.carol.forbidden_count, 1);
    pump_until(all, 3, &f.alice.forbidden_count, 1);
    pump(all, 3, 10);
    CHECK(f.carol.forbidden_count == 1 && f.alice.forbidden_count == 1);
    CHECK(f.bob.pin_count == 2);

    // Unpin m1, then reconnect bob: the bootstrap replays exactly {m2}.
    send_pin(&f.alice, f.channel_id, m1, false);
    pump_until(all, 3, &f.bob.pin_count, 3);
    CHECK(has_pin(&f.bob, m1, false));
    client_stop(&f.bob);
    Client bob2;
    client_reconnect_as(&bob2, &f.bob, f.lh.port);
    Client *after[] = {&f.alice, &bob2};
    for (int i = 0; i < 800 && bob2.pin_count < 1; i++) {
        pump(after, 2, 1);
    }
    pump(after, 2, 20);
    CHECK(bob2.pin_count == 1 && has_pin(&bob2, m2, true) && !has_pin(&bob2, m1, true));
    client_stop(&bob2);
    fixture_teardown(&f);
}

static void test_pin_cap(void) {
    Fixture f;
    fixture_setup(&f);
    Client *all[] = {&f.alice, &f.bob, &f.carol};
    post_messages(&f, PIN_CAP + 1u);
    for (uint32_t i = 0; i < PIN_CAP + 1u; i++) {
        send_pin(&f.alice, f.channel_id, f.bob.msg_ids[i], true);
    }
    pump_until(all, 3, &f.alice.limit_count, 1);
    pump_until(all, 3, &f.bob.pin_count, PIN_CAP);
    pump(all, 3, 20);
    CHECK(f.alice.limit_count == 1);
    CHECK(f.bob.pin_count == PIN_CAP);
    CHECK(!has_pin(&f.bob, f.bob.msg_ids[PIN_CAP], true));
    fixture_teardown(&f);
}

// --- Typing --------------------------------------------------------------

static void test_typing_fanout_rate_limit_and_ephemeral(void) {
    Fixture f;
    fixture_setup(&f);
    Client *all[] = {&f.alice, &f.bob, &f.carol};
    post_messages(&f, 1);
    uint64_t before_id = f.bob.msg_ids[0];

    // A burst of typing reaches bob exactly once; never the sender or carol.
    for (int i = 0; i < 10; i++) {
        send_typing(&f.alice, f.channel_id);
    }
    pump_until(all, 3, &f.bob.typing_count, 1);
    pump(all, 3, 40);
    CHECK(f.bob.typing_count == 1);
    CHECK(f.bob.typing[0].user_id == f.alice.user_id && f.bob.typing[0].channel_id == f.channel_id);
    CHECK(f.alice.typing_count == 0 && f.carol.typing_count == 0);

    // Non-members are dropped silently (no error, no fan-out).
    send_typing(&f.carol, f.channel_id);
    pump(all, 3, 40);
    CHECK(f.alice.typing_count == 0 && f.bob.typing_count == 1 && f.carol.forbidden_count == 0);

    // After the 2 s window the next one goes through.
    test_sleep_us(2100 * 1000);
    send_typing(&f.alice, f.channel_id);
    pump_until(all, 3, &f.bob.typing_count, 2);
    CHECK(f.bob.typing_count == 2);

    // Ephemeral: typing consumed no message id and is not replayed.
    post_messages(&f, 1);
    CHECK(f.bob.msg_ids[1] == before_id + 1u);
    client_stop(&f.bob);
    Client bob2;
    client_reconnect_as(&bob2, &f.bob, f.lh.port);
    Client *after[] = {&f.alice, &bob2};
    for (int i = 0; i < 800 && bob2.channel_id == 0; i++) {
        pump(after, 2, 1);
    }
    pump(after, 2, 60);
    CHECK(bob2.channel_id == f.channel_id && bob2.typing_count == 0);
    client_stop(&bob2);
    fixture_teardown(&f);
}

// --- Read cursors --------------------------------------------------------

static void test_read_cursor_sync(void) {
    Fixture f;
    fixture_setup(&f);
    post_messages(&f, 3);
    uint64_t m1 = f.bob.msg_ids[0];
    uint64_t m3 = f.bob.msg_ids[2];

    // A second device for alice.
    Client alice2;
    client_reconnect_as(&alice2, &f.alice, f.lh.port);
    Client *all[] = {&f.alice, &f.bob, &f.carol, &alice2};
    for (int i = 0; i < 800 && alice2.channel_id == 0; i++) {
        pump(all, 4, 1);
    }
    pump(all, 4, 20);
    uint32_t base2 = alice2.cursor_count;

    // Mark read (private): alice's other device follows, bob sees nothing.
    send_cursor(&f.alice, f.channel_id, m3, false);
    pump_until(all, 4, &alice2.cursor_count, base2 + 1u);
    pump(all, 4, 10);
    const Record *seen = last_cursor(&alice2, f.alice.user_id);
    CHECK(seen != NULL && seen->message_id == m3 && seen->at_ms > 0);
    CHECK(last_cursor(&f.bob, f.alice.user_id) == NULL);

    // Mark unread from m1: the cursor moves backward on every device.
    test_sleep_us(600 * 1000);  // Stay clear of the per-connection cursor bucket.
    send_cursor(&f.alice, f.channel_id, m1 - 1u, false);
    pump_until(all, 4, &alice2.cursor_count, base2 + 2u);
    seen = last_cursor(&alice2, f.alice.user_id);
    CHECK(seen != NULL && seen->message_id == m1 - 1u);

    // Shared receipts reach the other member.
    test_sleep_us(600 * 1000);
    send_cursor(&f.alice, f.channel_id, m3, true);
    pump_until(all, 4, &f.bob.cursor_count, 1);
    seen = last_cursor(&f.bob, f.alice.user_id);
    CHECK(seen != NULL && seen->message_id == m3);

    // Refusals: outsider, and a cursor past the newest message id.
    send_cursor(&f.carol, f.channel_id, m1, true);
    test_sleep_us(600 * 1000);
    send_cursor(&f.alice, f.channel_id, m3 + 1000u, false);
    pump_until(all, 4, &f.carol.forbidden_count, 1);
    pump_until(all, 4, &f.alice.forbidden_count, 1);
    CHECK(f.carol.forbidden_count == 1 && f.alice.forbidden_count == 1);

    // Reconnect: alice gets her own cursor back; bob gets alice's shared one.
    client_stop(&alice2);
    client_stop(&f.bob);
    Client alice3;
    Client bob2;
    client_reconnect_as(&alice3, &f.alice, f.lh.port);
    client_reconnect_as(&bob2, &f.bob, f.lh.port);
    Client *after[] = {&f.alice, &alice3, &bob2};
    for (int i = 0; i < 800 && (alice3.cursor_count == 0 || bob2.cursor_count == 0); i++) {
        pump(after, 3, 1);
    }
    seen = last_cursor(&alice3, f.alice.user_id);
    CHECK(seen != NULL && seen->message_id == m3);
    seen = last_cursor(&bob2, f.alice.user_id);
    CHECK(seen != NULL && seen->message_id == m3);
    client_stop(&alice3);
    client_stop(&bob2);
    fixture_teardown(&f);
}

// --- Part 14B: Scheduled E2EE, Bookmark/Reminder Sync & Forwarding ---------

static int64_t test_wall_now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000ll + (int64_t)(ts.tv_nsec / 1000000ll);
}

static void test_scheduled_e2ee_lifecycle_and_delivery(void) {
    Fixture f;
    fixture_setup(&f);
    Client *all[] = {&f.alice, &f.bob, &f.carol};

    uint8_t ct_keep[64];
    uint8_t ct_cancel[64];
    memset(ct_keep, 0xA1, sizeof(ct_keep));
    memset(ct_cancel, 0xB2, sizeof(ct_cancel));
    int64_t now = test_wall_now_ms();

    NetCommand s1 = {0};
    CHECK(net_command_make_scheduled_create(f.channel_id, now + 5000ll, 0u, false,
                                            bytes_make(ct_cancel, sizeof(ct_cancel)), &s1) == ERR_OK);
    send_cmd(&f.alice, &s1);

    NetCommand s2 = {0};
    CHECK(net_command_make_scheduled_create(f.channel_id, now + 260ll, 0u, false,
                                            bytes_make(ct_keep, sizeof(ct_keep)), &s2) == ERR_OK);
    send_cmd(&f.alice, &s2);

    pump_until(all, 3, &f.alice.sched_count, 2u);
    CHECK(f.alice.sched_count == 2u);
    CHECK(f.alice.sched_statuses[0] == PROTO_SCHED_PENDING);
    CHECK(f.alice.sched_statuses[1] == PROTO_SCHED_PENDING);
    uint64_t cancel_id = f.alice.sched_ids[0];

    // List confirms both items.
    NetCommand list_cmd = {.type = NET_CMD_SCHEDULED_LIST};
    send_cmd(&f.alice, &list_cmd);
    pump_until(all, 3, &f.alice.sched_list_done_count, 1u);
    CHECK(f.alice.sched_count >= 4u);

    // Cancel s1 before delivery; wait past s2's deliver_at_ms for timer tick.
    NetCommand cancel_cmd = {.type = NET_CMD_SCHEDULED_CANCEL};
    cancel_cmd.data.scheduled_cancel.scheduled_id = cancel_id;
    send_cmd(&f.alice, &cancel_cmd);

    pump_until(all, 3, &f.bob.e2ee_count, 1u);
    pump(all, 3, 25);
    CHECK(f.bob.e2ee_count == 1u);
    CHECK(f.alice.e2ee_count == 1u);
    CHECK(f.bob.e2ee_last_ct_len == sizeof(ct_keep));
    CHECK(memcmp(f.bob.e2ee_last_ct, ct_keep, sizeof(ct_keep)) == 0);
    // Non-member carol never receives the scheduled frame.
    CHECK(f.carol.e2ee_count == 0u);

    fixture_teardown(&f);
}

static void test_scheduled_dropped_on_leave_or_kick(void) {
    Fixture f;
    fixture_setup(&f);
    Client *all[] = {&f.alice, &f.bob, &f.carol};

    uint8_t ct[48];
    memset(ct, 0xC3, sizeof(ct));
    int64_t now = test_wall_now_ms();
    NetCommand sc = {0};
    CHECK(net_command_make_scheduled_create(f.channel_id, now + 350ll, 0u, false,
                                            bytes_make(ct, sizeof(ct)), &sc) == ERR_OK);
    send_cmd(&f.bob, &sc);
    pump_until(all, 3, &f.bob.sched_count, 1u);
    CHECK(f.bob.sched_count == 1u);

    // Alice kicks Bob BEFORE deliver_at_ms expires.
    NetCommand kick = {.type = NET_CMD_KICK};
    kick.data.kick.channel_id = f.channel_id;
    kick.data.kick.user_id = f.bob.user_id;
    send_cmd(&f.alice, &kick);

    // Pump well past deliver_at_ms (~550ms total).
    pump(all, 3, 110);
    CHECK(f.alice.e2ee_count == 0u);
    CHECK(f.carol.e2ee_count == 0u);

    fixture_teardown(&f);
}

static void test_bookmark_sync_encrypted_roundtrip(void) {
    Fixture f;
    fixture_setup(&f);
    Client *all[] = {&f.alice, &f.bob, &f.carol};

    BookmarkTable bm = {0};
    ReminderTable rem = {0};
    BookmarkItem b1 = {
        .channel_id = f.channel_id,
        .message_id = 777u,
        .author_id = f.alice.user_id,
        .saved_at_ms = 1796800000100ll,
        .status = BOOKMARK_IN_PROGRESS,
    };
    snprintf(b1.preview, sizeof(b1.preview), "Secret saved message");
    CHECK(bookmarks_upsert(&bm, &b1));
    ReminderItem r1 = {
        .id = 123u,
        .channel_id = f.channel_id,
        .message_id = 777u,
        .fire_at_ms = 1796900000000ll,
        .created_at_ms = 1796800000100ll,
        .status = REMINDER_PENDING,
    };
    snprintf(r1.text, sizeof(r1.text), "Private reminder");
    CHECK(reminders_upsert(&rem, &r1));

    uint8_t plain[2048];
    size_t plain_len = 0;
    CHECK(personal_sync_encode(&bm, &rem, plain, sizeof(plain), &plain_len) == ERR_OK);

    E2eeIdentity id = {0};
    CHECK(e2ee_identity_generate(&id) == ERR_OK);
    uint8_t sealed[2048];
    size_t sealed_len = 0;
    CHECK(e2ee_personal_seal(&id, f.alice.user_id, 5u, bytes_make(plain, plain_len),
                             sealed, sizeof(sealed), &sealed_len) == ERR_OK);

    NetCommand sync_cmd = {0};
    CHECK(net_command_make_bookmark_sync(5u, bytes_make(sealed, sealed_len), &sync_cmd) == ERR_OK);
    send_cmd(&f.alice, &sync_cmd);
    pump(all, 3, 20);
    // Other users never receive Alice's personal sync blob.
    CHECK(f.bob.bsync_count == 0u && f.carol.bsync_count == 0u);

    // Second device / reconnect receives sealed blob on bootstrap and opens it.
    Client alice2;
    client_reconnect_as(&alice2, &f.alice, f.lh.port);
    Client *after[] = {&f.alice, &f.bob, &alice2};
    pump_until(after, 3, &alice2.bsync_count, 1u);
    CHECK(alice2.bsync_count == 1u && alice2.bsync_version == 5u);
    CHECK(alice2.bsync_blob_len == sealed_len);

    uint8_t opened[2048];
    size_t opened_len = 0;
    CHECK(e2ee_personal_open(&id, f.alice.user_id, alice2.bsync_version,
                             bytes_make(alice2.bsync_blob, alice2.bsync_blob_len),
                             opened, sizeof(opened), &opened_len) == ERR_OK);
    BookmarkTable bm_out = {0};
    ReminderTable rem_out = {0};
    CHECK(personal_sync_decode(bytes_make(opened, opened_len), &bm_out, &rem_out) == ERR_OK);
    CHECK(bm_out.count == 1u && bm_out.items[0].message_id == 777u);
    CHECK(strcmp(bm_out.items[0].preview, "Secret saved message") == 0);
    CHECK(rem_out.count == 1u && strcmp(rem_out.items[0].text, "Private reminder") == 0);

    crypto_wipe(&id, sizeof(id));
    client_stop(&alice2);
    fixture_teardown(&f);
}

static void test_e2ee_forward_across_channels(void) {
    Fixture f;
    fixture_setup(&f);
    Client *all[] = {&f.alice, &f.bob, &f.carol};

    // Create destination channel and invite Bob.
    NetCommand create2 = {.type = NET_CMD_CREATE_CHANNEL};
    snprintf(create2.data.create_channel.name, sizeof(create2.data.create_channel.name),
             "forward-dst");
    send_cmd(&f.alice, &create2);
    for (int i = 0; i < 800 && f.alice.channel2_id == 0; i++) {
        pump(all, 3, 1);
    }
    CHECK(f.alice.channel2_id != 0);
    NetCommand inv2 = {.type = NET_CMD_INVITE};
    inv2.data.invite.channel_id = f.alice.channel2_id;
    snprintf(inv2.data.invite.user_name, sizeof(inv2.data.invite.user_name), "bob");
    send_cmd(&f.alice, &inv2);
    for (int i = 0; i < 800 && f.bob.channel2_id == 0; i++) {
        pump(all, 3, 1);
    }
    CHECK(f.bob.channel2_id == f.alice.channel2_id);

    // Format forwarded message and seal with Sender Keys for forward-dst.
    E2eeIdentity alice_id = {0};
    CHECK(e2ee_identity_generate(&alice_id) == ERR_OK);
    SkChain alice_chain = {0};
    CHECK(sk_chain_generate(&alice_chain) == ERR_OK);
    SkReceiver bob_rx = {0};
    sk_receiver_init(&bob_rx, f.alice.channel2_id, f.alice.user_id, &alice_chain);

    char fwd_body[512];
    size_t fwd_len = prod_format_forward(str_from_cstr(CHANNEL_NAME), str_from_cstr("alice"),
                                         str_from_cstr("Launch at noon"), str_make("", 0),
                                         fwd_body, sizeof(fwd_body));
    uint8_t env[SK_MAX_ENVELOPE_BYTES];
    size_t env_len = 0;
    CHECK(sk_group_seal_v2(&alice_id, &alice_chain, f.alice.channel2_id, f.alice.user_id,
                           101u, test_wall_now_ms(), E2EE_MSG_POST, 0u,
                           bytes_make((const uint8_t *)fwd_body, fwd_len),
                           env, sizeof(env), &env_len) == ERR_OK);

    NetCommand send_fwd = {0};
    CHECK(net_command_make_send_e2ee(f.alice.channel2_id, 555u, bytes_make(env, env_len),
                                     &send_fwd) == ERR_OK);
    send_cmd(&f.alice, &send_fwd);
    pump_until(all, 3, &f.bob.e2ee_count, 1u);
    CHECK(f.bob.e2ee_count == 1u && f.bob.e2ee_channel_ids[0] == f.bob.channel2_id);

    uint8_t opened[1024];
    size_t opened_len = 0;
    CHECK(sk_group_open_v2(&alice_id.pub, &bob_rx, f.bob.channel2_id, f.alice.user_id,
                           E2EE_MSG_POST, 0u,
                           bytes_make(f.bob.e2ee_last_ct, f.bob.e2ee_last_ct_len),
                           test_wall_now_ms(), opened, sizeof(opened) - 1u,
                           &opened_len) == ERR_OK);
    opened[opened_len] = '\0';
    CHECK(strstr((const char *)opened, "Forwarded from alice") != NULL);
    CHECK(strstr((const char *)opened, "Launch at noon") != NULL);

    crypto_wipe(&alice_id, sizeof(alice_id));
    crypto_wipe(&alice_chain, sizeof(alice_chain));
    crypto_wipe(&bob_rx, sizeof(bob_rx));
    fixture_teardown(&f);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_pins_sync_and_reconnect);
    RUN_TEST(test_pin_cap);
    RUN_TEST(test_typing_fanout_rate_limit_and_ephemeral);
    RUN_TEST(test_read_cursor_sync);
    RUN_TEST(test_scheduled_e2ee_lifecycle_and_delivery);
    RUN_TEST(test_scheduled_dropped_on_leave_or_kick);
    RUN_TEST(test_bookmark_sync_encrypted_roundtrip);
    RUN_TEST(test_e2ee_forward_across_channels);
    return test_finish("part14");
}
