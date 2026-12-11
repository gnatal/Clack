// Part 12 integration test (protocol v11): multi-client E2EE threads,
// "Also send to #channel", author-only edit/delete enforcement on hub & client,
// hub redaction of deleted ciphertext on sync, FTS5 update/purge in encrypted
// local SQLite, offline outbox deterministic flush across reconnect, and
// zero-knowledge hub disk verification.

#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/bigbuf.h"
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "crypto/page_cipher.h"
#include "crypto/sender_keys.h"
#include "db/db.h"
#include "hub.h"
#include "net/transport.h"
#include "test_util.h"

#define TEST_PASSWORD    "part12-test-password"
#define CHANNEL_NAME     "threads-room"
#define CANARY_ORIG      "ORIGINAL_CANARY_ALPHA_9012"
#define CANARY_EDITED    "EDITED_CANARY_GAMMA_4455"
#define CANARY_THREAD    "THREAD_ONLY_REPLY_3311"
#define CANARY_BCAST     "BROADCAST_CANARY_BETA_8877"
#define CANARY_OFF_1     "OFFLINE_QUEUE_FIRST_1001"
#define CANARY_OFF_2     "OFFLINE_QUEUE_SECOND_1002"
#define CANARY_OFF_3     "OFFLINE_QUEUE_THIRD_1003"
#define MAX_EVENTS       64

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

static void live_hub_start_in(LiveHub *lh, bool create_dir) {
    if (create_dir) {
        memset(lh, 0, sizeof(*lh));
        snprintf(lh->dir, sizeof(lh->dir), "/tmp/clack-part11-XXXXXX");
        CHECK(mkdtemp(lh->dir) != NULL);
        snprintf(lh->db_path, sizeof(lh->db_path), "%s/server.db", lh->dir);
        snprintf(lh->seg_dir, sizeof(lh->seg_dir), "%s/server-segments", lh->dir);
        snprintf(lh->blob_dir, sizeof(lh->blob_dir), "%s/server-blobs", lh->dir);
    }
    HubConfig cfg = {0};
    cfg.port = 0;
    cfg.is_loopback_only = true;
    cfg.db_path = lh->db_path;
    cfg.blob_dir = lh->blob_dir;
    cfg.seg_dir = lh->seg_dir;
    cfg.live.user_rate = (RateLimit){.burst = 200u, .per_second = 200u};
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

static void live_hub_stop_only(LiveHub *lh) {
    hub_request_stop(lh->hub);
    pthread_join(lh->thread, NULL);
    hub_destroy(&lh->hub);
}

static void live_hub_cleanup(LiveHub *lh) {
    rm_tree_shallow(lh->seg_dir);
    rm_tree_shallow(lh->blob_dir);
    rm_tree_shallow(lh->dir);
}

typedef struct {
    uint64_t message_id;
    uint64_t author_id;
    ProtoMsgKind msg_kind;
    uint64_t parent_id;
    uint64_t target_message_id;
    bool broadcast_to_channel;
    bool has_blob;
    uint8_t blob_sha256[PROTO_SHA256_BYTES];
    uint64_t blob_size;
    int64_t sent_at_ms;
    uint8_t ct[PROTO_MAX_E2EE_BYTES];
    size_t ct_len;
} RecvMsg;

typedef struct {
    uint64_t sender_id;
    uint32_t epoch;
    uint8_t ct[PROTO_MAX_SENDER_KEY_BYTES];
    size_t ct_len;
} RecvKey;

typedef struct {
    const char *name;
    E2eeIdentity id;
    Transport *t;
    uint64_t user_id;
    uint8_t token[PROTO_TOKEN_BYTES];
    bool has_token;
    uint64_t channel_id;
    bool sync_done;
    E2eePublicBundle bundles[8];
    bool has_bundle[8];
    RecvKey keys[MAX_EVENTS];
    uint32_t key_count;
    RecvMsg msgs[MAX_EVENTS];
    uint32_t msg_count;
    uint32_t forbidden_count;
    uint32_t ack_count;
} Client;

static void client_handle(Client *c, const NetEvent *evt) {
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
            c->sync_done = false;
            NetCommand sync = {.type = NET_CMD_SYNC};
            sync.data.sync.channel_id = c->channel_id;
            CHECK(transport_send(c->t, &sync) == ERR_OK);
        }
        break;
    case NET_EVT_SYNC_DONE:
        if (evt->data.sync_done.channel_id == c->channel_id && !evt->data.sync_done.has_more) {
            c->sync_done = true;
        }
        break;
    case NET_EVT_IDENTITY_KEY: {
        uint64_t uid = evt->data.identity_key.user_id;
        if (uid < 8u) {
            memcpy(c->bundles[uid].ed25519_pk, evt->data.identity_key.ed25519_pk, 32);
            memcpy(c->bundles[uid].x25519_pk, evt->data.identity_key.x25519_pk, 32);
            memcpy(c->bundles[uid].signature, evt->data.identity_key.signature, 64);
            c->has_bundle[uid] = e2ee_bundle_verify(&c->bundles[uid]);
        }
        break;
    }
    case NET_EVT_SENDER_KEY:
        if (c->key_count < MAX_EVENTS) {
            RecvKey *k = &c->keys[c->key_count++];
            k->sender_id = evt->data.sender_key.sender_id;
            k->epoch = evt->data.sender_key.epoch;
            k->ct_len = evt->data.sender_key.ciphertext_len;
            memcpy(k->ct, evt->data.sender_key.ciphertext, k->ct_len);
        }
        break;
    case NET_EVT_E2EE_MESSAGE:
        if (c->msg_count < MAX_EVENTS) {
            RecvMsg *m = &c->msgs[c->msg_count++];
            m->message_id = evt->data.e2ee_message.message_id;
            m->author_id = evt->data.e2ee_message.author_id;
            m->msg_kind = evt->data.e2ee_message.msg_kind;
            m->parent_id = evt->data.e2ee_message.parent_id;
            m->target_message_id = evt->data.e2ee_message.target_message_id;
            m->broadcast_to_channel = evt->data.e2ee_message.broadcast_to_channel;
            m->has_blob = evt->data.e2ee_message.has_blob;
            if (m->has_blob) {
                memcpy(m->blob_sha256, evt->data.e2ee_message.blob_sha256, PROTO_SHA256_BYTES);
                m->blob_size = evt->data.e2ee_message.blob_size;
            }
            m->sent_at_ms = evt->data.e2ee_message.sent_at_ms;
            m->ct_len = evt->data.e2ee_message.ciphertext_len;
            memcpy(m->ct, evt->data.e2ee_message.ciphertext, m->ct_len);
        }
        break;
    case NET_EVT_MESSAGE_ACK:
        c->ack_count++;
        break;
    case NET_EVT_SERVER_ERROR:
        if (evt->data.server_error.code == ERR_FORBIDDEN) {
            c->forbidden_count++;
        }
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

static void client_publish(Client *c) {
    NetCommand pub = {.type = NET_CMD_PUBLISH_IDENTITY};
    memcpy(pub.data.publish_identity.ed25519_pk, c->id.pub.ed25519_pk, 32);
    memcpy(pub.data.publish_identity.x25519_pk, c->id.pub.x25519_pk, 32);
    memcpy(pub.data.publish_identity.signature, c->id.pub.signature, 64);
    CHECK(transport_send(c->t, &pub) == ERR_OK);
}

static void pump(Client **clients, size_t n, int steps) {
    for (int i = 0; i < steps; i++) {
        for (size_t k = 0; k < n; k++) {
            client_drain(clients[k]);
        }
        test_sleep_us(5000);
    }
}

static void send_sk(Client *from, Client *to, const SkChain *chain) {
    uint8_t sealed[SK_DIST_SEALED_BYTES];
    size_t len = 0;
    CHECK(sk_dist_seal(&from->id, from->user_id, &to->id.pub, to->user_id, from->channel_id,
                       chain, sealed, sizeof(sealed), &len) == ERR_OK);
    NetCommand cmd = {0};
    CHECK(net_command_make_send_sender_key(from->channel_id, to->user_id, chain->epoch,
                                           bytes_make(sealed, len), &cmd) == ERR_OK);
    CHECK(transport_send(from->t, &cmd) == ERR_OK);
}

static void send_v2(Client *from, SkChain *chain, uint64_t nonce, ProtoMsgKind kind,
                    uint64_t parent_id, uint64_t target_id, bool broadcast, const char *text) {
    uint8_t inner[E2EE_MAX_INNER_PAYLOAD];
    size_t inner_len = 0;
    E2eePayloadInput in = {
        .kind = (E2eeMsgKind)kind,
        .parent_id = parent_id,
        .broadcast_to_channel = broadcast,
        .target_message_id = target_id,
        .text = str_from_cstr(text),
    };
    CHECK(e2ee_payload_encode_v2(&in, inner, sizeof(inner), &inner_len) == ERR_OK);

    uint8_t env[SK_MAX_ENVELOPE_BYTES];
    size_t env_len = 0;
    CHECK(sk_group_seal_v2(&from->id, chain, from->channel_id, from->user_id, nonce, 1700000000000LL,
                           (E2eeMsgKind)kind, target_id, bytes_make(inner, inner_len),
                           env, sizeof(env), &env_len) == ERR_OK);
    NetCommand cmd = {0};
    CHECK(net_command_make_send_e2ee_ex(from->channel_id, nonce, kind, parent_id, target_id,
                                        broadcast, bytes_make(env, env_len), &cmd) == ERR_OK);
    CHECK(transport_send(from->t, &cmd) == ERR_OK);
}

static bool file_contains_str(const char *path, const char *needle) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        return false;
    }
    char *buf = malloc((size_t)sz);
    CHECK(buf != NULL);
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    size_t nlen = strlen(needle);
    bool found = false;
    for (size_t i = 0; i + nlen <= got; i++) {
        if (memcmp(buf + i, needle, nlen) == 0) {
            found = true;
            break;
        }
    }
    free(buf);
    return found;
}

static bool dir_contains_str(const char *dir, const char *needle) {
    DIR *d = opendir(dir);
    if (d == NULL) {
        return false;
    }
    struct dirent *ent = NULL;
    char path[512];
    bool found = false;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        int written = snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
        if (written < 0 || (size_t)written >= sizeof(path)) {
            continue;
        }
        if (file_contains_str(path, needle)) {
            found = true;
            break;
        }
    }
    closedir(d);
    return found;
}

static void count_search(const DbMessage *h, void *ud) {
    (void)h;
    (*(int *)ud)++;
}

typedef struct {
    int count;
    uint64_t ids[16];
    uint32_t reply_counts[16];
    bool deleted[16];
    char bodies[16][64];
} PageCapture;

static void cap_msg(const DbMessage *m, void *ud) {
    PageCapture *p = ud;
    if (p->count < 16) {
        p->ids[p->count] = m->id;
        p->reply_counts[p->count] = m->reply_count;
        p->deleted[p->count] = m->is_deleted;
        snprintf(p->bodies[p->count], sizeof(p->bodies[0]), "%.*s", (int)m->body.len, m->body.ptr);
    }
    p->count++;
}

typedef struct {
    int count;
    DbOutboxItem items[8];
    char bodies[8][64];
} OutboxCapture;

static void cap_outbox(const DbOutboxItem *it, void *ud) {
    OutboxCapture *o = ud;
    if (o->count < 8) {
        o->items[o->count] = *it;
        snprintf(o->bodies[o->count], sizeof(o->bodies[0]), "%.*s", (int)it->body.len, it->body.ptr);
        o->items[o->count].body = str_from_cstr(o->bodies[o->count]);
    }
    o->count++;
}

static DbCipher make_db_cipher(PageCipherKey *key, uint8_t fill) {
    uint8_t master[PAGE_CIPHER_KEY_BYTES];
    memset(master, fill, sizeof(master));
    CHECK(page_cipher_derive(master, key) == ERR_OK);
    DbCipher cipher = {.seal = page_cipher_seal, .open = page_cipher_open, .ctx = key};
    return cipher;
}

static void test_part12_end_to_end(void) {
    LiveHub lh;
    live_hub_start_in(&lh, true);

    Client alice = {.name = "alice"};
    Client bob = {.name = "bob"};
    Client carol = {.name = "carol"};
    CHECK(e2ee_identity_generate(&alice.id) == ERR_OK);
    CHECK(e2ee_identity_generate(&bob.id) == ERR_OK);
    CHECK(e2ee_identity_generate(&carol.id) == ERR_OK);

    client_connect(&alice, lh.port, false);
    client_connect(&bob, lh.port, false);
    client_connect(&carol, lh.port, false);
    Client *all[] = {&alice, &bob, &carol};
    for (int i = 0; i < 400 && (alice.user_id == 0 || bob.user_id == 0 || carol.user_id == 0); i++) {
        pump(all, 3, 1);
    }
    CHECK(alice.user_id != 0 && bob.user_id != 0 && carol.user_id != 0);

    client_publish(&alice);
    client_publish(&bob);
    client_publish(&carol);

    NetCommand create = {.type = NET_CMD_CREATE_CHANNEL};
    snprintf(create.data.create_channel.name, sizeof(create.data.create_channel.name), "%s", CHANNEL_NAME);
    CHECK(transport_send(alice.t, &create) == ERR_OK);
    for (int i = 0; i < 400 && alice.channel_id == 0; i++) {
        pump(all, 3, 1);
    }
    CHECK(alice.channel_id != 0);

    // Invite Bob and Carol.
    const char *invitees[2] = {"bob", "carol"};
    for (size_t i = 0; i < 2; i++) {
        NetCommand inv = {.type = NET_CMD_INVITE};
        inv.data.invite.channel_id = alice.channel_id;
        snprintf(inv.data.invite.user_name, sizeof(inv.data.invite.user_name), "%s", invitees[i]);
        CHECK(transport_send(alice.t, &inv) == ERR_OK);
    }
    for (int i = 0; i < 400 && (bob.channel_id == 0 || carol.channel_id == 0); i++) {
        pump(all, 3, 1);
    }
    CHECK(bob.channel_id == alice.channel_id && carol.channel_id == alice.channel_id);

    // Distribute Sender Keys (Alice -> Bob & Carol, Bob -> Alice & Carol).
    SkChain alice_chain, bob_chain;
    CHECK(sk_chain_generate(&alice_chain) == ERR_OK);
    CHECK(sk_chain_generate(&bob_chain) == ERR_OK);
    send_sk(&alice, &bob, &alice_chain);
    send_sk(&alice, &carol, &alice_chain);
    send_sk(&bob, &alice, &bob_chain);
    send_sk(&bob, &carol, &bob_chain);
    for (int i = 0; i < 400 && (bob.key_count < 1 || alice.key_count < 1); i++) {
        pump(all, 3, 1);
    }
    CHECK(bob.key_count >= 1 && alice.key_count >= 1);

    // Bob installs Alice's receiver chain; Alice installs Bob's.
    SkChain alice_copy = {0};
    CHECK(sk_dist_open(&bob.id, bob.user_id, &alice.id.pub, alice.user_id, bob.channel_id,
                       bob.keys[0].epoch, bytes_make(bob.keys[0].ct, bob.keys[0].ct_len),
                       &alice_copy) == ERR_OK);
    SkReceiver bob_rx_alice;
    sk_receiver_init(&bob_rx_alice, bob.channel_id, alice.user_id, &alice_copy);

    SkChain bob_copy = {0};
    CHECK(sk_dist_open(&alice.id, alice.user_id, &bob.id.pub, bob.user_id, alice.channel_id,
                       alice.keys[0].epoch, bytes_make(alice.keys[0].ct, alice.keys[0].ct_len),
                       &bob_copy) == ERR_OK);
    SkReceiver alice_rx_bob;
    sk_receiver_init(&alice_rx_bob, alice.channel_id, bob.user_id, &bob_copy);

    // Disconnect Carol now so later we test Carol reconnecting & syncing AFTER deletion!
    transport_stop(&carol.t);

    // 1. Alice posts root message R, Bob replies in thread (hidden), Alice replies with broadcast=true.
    send_v2(&alice, &alice_chain, 1001u, PROTO_MSG_POST, 0, 0, false, CANARY_ORIG);
    for (int i = 0; i < 400 && bob.msg_count < 1; i++) {
        pump(all, 2, 1);
    }
    CHECK(bob.msg_count == 1);
    uint64_t root_id = bob.msgs[0].message_id;
    CHECK(root_id != 0 && bob.msgs[0].msg_kind == PROTO_MSG_POST && bob.msgs[0].parent_id == 0);

    send_v2(&bob, &bob_chain, 2001u, PROTO_MSG_POST, root_id, 0, false, CANARY_THREAD);
    send_v2(&alice, &alice_chain, 1002u, PROTO_MSG_POST, root_id, 0, true, CANARY_BCAST);
    for (int i = 0; i < 400 && bob.msg_count < 3; i++) {
        pump(all, 2, 1);
    }
    CHECK(bob.msg_count == 3);
    uint64_t bcast_id = 0;
    for (uint32_t i = 0; i < bob.msg_count; i++) {
        if (bob.msgs[i].broadcast_to_channel) {
            bcast_id = bob.msgs[i].message_id;
        }
    }
    CHECK(bcast_id != 0);

    // 2. Author-only enforcement on HUB: Bob tries to edit & delete Alice's root message -> ERR_FORBIDDEN!
    uint32_t before_forb = bob.forbidden_count;
    send_v2(&bob, &bob_chain, 2002u, PROTO_MSG_EDIT, 0, root_id, false, "FORGED_EDIT");
    send_v2(&bob, &bob_chain, 2003u, PROTO_MSG_DELETE, 0, root_id, false, "");
    for (int i = 0; i < 400 && bob.forbidden_count < before_forb + 2u; i++) {
        pump(all, 2, 1);
    }
    CHECK(bob.forbidden_count == before_forb + 2u);

    // 3. Alice edits her own root message & deletes her broadcast reply.
    send_v2(&alice, &alice_chain, 1003u, PROTO_MSG_EDIT, 0, root_id, false, CANARY_EDITED);
    send_v2(&alice, &alice_chain, 1004u, PROTO_MSG_DELETE, 0, bcast_id, false, "");
    for (int i = 0; i < 400 && bob.msg_count < 5; i++) {
        pump(all, 2, 1);
    }
    CHECK(bob.msg_count == 5);

    // Bob opens every event from Alice/Bob and folds into an ENCRYPTED local SQLite DB.
    char bob_db_path[320];
    snprintf(bob_db_path, sizeof(bob_db_path), "%s/bob_local.db", lh.dir);
    PageCipherKey bob_key = {0};
    DbCipher bob_cipher = make_db_cipher(&bob_key, 0xA5u);
    DbContext *bob_db = NULL;
    CHECK(db_open_encrypted(bob_db_path, &bob_cipher, &bob_db) == ERR_OK);
    CHECK(db_upsert_user(bob_db, alice.user_id, str_from_cstr("alice")) == ERR_OK);
    CHECK(db_upsert_user(bob_db, bob.user_id, str_from_cstr("bob")) == ERR_OK);
    CHECK(db_upsert_channel(bob_db, bob.channel_id, str_from_cstr(CHANNEL_NAME)) == ERR_OK);

    // Need a receiver for Bob's own message too.
    SkReceiver bob_rx_self;
    sk_receiver_init(&bob_rx_self, bob.channel_id, bob.user_id, &bob_copy);

    for (uint32_t i = 0; i < bob.msg_count; i++) {
        const RecvMsg *m = &bob.msgs[i];
        uint8_t plain[E2EE_MAX_INNER_PAYLOAD];
        size_t plen = 0;
        const E2eePublicBundle *pub = (m->author_id == alice.user_id) ? &alice.id.pub : &bob.id.pub;
        SkReceiver *rx = (m->author_id == alice.user_id) ? &bob_rx_alice : &bob_rx_self;
        CHECK(sk_group_open_v2(pub, rx, bob.channel_id, m->author_id, (E2eeMsgKind)m->msg_kind,
                               m->target_message_id, bytes_make(m->ct, m->ct_len),
                               1700000000000LL, plain, sizeof(plain), &plen) == ERR_OK);
        E2eeDmPayload dec = {0};
        CHECK(e2ee_dm_payload_decode(bytes_make(plain, plen), &dec) == ERR_OK);
        CHECK((ProtoMsgKind)dec.kind == m->msg_kind);
        if (m->msg_kind == PROTO_MSG_POST) {
            DbMessage row = {
                .id = m->message_id,
                .channel_id = bob.channel_id,
                .author_id = m->author_id,
                .body = dec.text,
                .sent_at_ms = m->sent_at_ms,
                .parent_id = dec.parent_id,
                .broadcast_to_channel = dec.broadcast_to_channel,
            };
            CHECK(db_insert_message(bob_db, &row, 0, NULL) == ERR_OK);
        } else if (m->msg_kind == PROTO_MSG_EDIT) {
            bool updated = false;
            CHECK(db_edit_message(bob_db, dec.target_message_id, m->author_id, dec.text,
                                  m->sent_at_ms, &updated) == ERR_OK && updated);
        } else if (m->msg_kind == PROTO_MSG_DELETE) {
            bool updated = false;
            CHECK(db_delete_message(bob_db, dec.target_message_id, m->author_id, &updated) == ERR_OK && updated);
        }
    }

    // Verify FTS5 in Bob's encrypted SQLite: old pre-edit word & deleted word MUST have 0 hits; edited word has 1 hit!
    int hits = 0;
    CHECK(db_search_messages(bob_db, str_from_cstr(CANARY_ORIG), 10, count_search, &hits) == ERR_OK && hits == 0);
    CHECK(db_search_messages(bob_db, str_from_cstr(CANARY_BCAST), 10, count_search, &hits) == ERR_OK && hits == 0);
    CHECK(db_search_messages(bob_db, str_from_cstr(CANARY_EDITED), 10, count_search, &hits) == ERR_OK && hits == 1);

    PageCapture page = {0};
    CHECK(db_load_page(bob_db, bob.channel_id, DB_PAGE_LATEST, 0, 10, cap_msg, &page) == ERR_OK);
    CHECK(page.count == 2);
    CHECK(page.ids[0] == root_id && page.reply_counts[0] == 1u);  // 2 replies - 1 deleted = 1.
    CHECK(strcmp(page.bodies[0], CANARY_EDITED) == 0);
    CHECK(page.ids[1] == bcast_id && page.deleted[1] && page.bodies[1][0] == '\0');

    // 4. Reconnect Carol and sync from scratch: Hub MUST NOT serve deleted message `bcast_id`'s ciphertext!
    carol.msg_count = 0;
    carol.sync_done = false;
    client_connect(&carol, lh.port, true);
    for (int i = 0; i < 500 && !carol.sync_done; i++) {
        pump(all, 3, 1);
    }
    CHECK(carol.sync_done);
    bool carol_saw_deleted_post = false;
    bool carol_saw_delete_tombstone = false;
    for (uint32_t i = 0; i < carol.msg_count; i++) {
        if (carol.msgs[i].message_id == bcast_id && carol.msgs[i].msg_kind == PROTO_MSG_POST) {
            carol_saw_deleted_post = true;
        }
        if (carol.msgs[i].msg_kind == PROTO_MSG_DELETE && carol.msgs[i].target_message_id == bcast_id) {
            carol_saw_delete_tombstone = true;
        }
    }
    CHECK(!carol_saw_deleted_post);
    CHECK(carol_saw_delete_tombstone);

    // 5. Offline queue flush across hub restart (deterministic FIFO order).
    char alice_db_path[320];
    snprintf(alice_db_path, sizeof(alice_db_path), "%s/alice_local.db", lh.dir);
    PageCipherKey alice_key = {0};
    DbCipher alice_cipher = make_db_cipher(&alice_key, 0x5Au);
    DbContext *alice_db = NULL;
    CHECK(db_open_encrypted(alice_db_path, &alice_cipher, &alice_db) == ERR_OK);

    transport_stop(&alice.t);
    transport_stop(&bob.t);
    transport_stop(&carol.t);
    live_hub_stop_only(&lh);

    // While hub is offline, Alice queues 3 messages in pending_outbox.
    const char *queued_texts[3] = {CANARY_OFF_1, CANARY_OFF_2, CANARY_OFF_3};
    for (int i = 0; i < 3; i++) {
        DbOutboxItem oi = {
            .channel_id = alice.channel_id,
            .msg_kind = (uint8_t)PROTO_MSG_POST,
            .client_nonce = 9001u + (uint64_t)i,
            .body = str_from_cstr(queued_texts[i]),
            .created_at_ms = 1700000001000LL + i * 1000,
        };
        CHECK(db_outbox_enqueue(alice_db, &oi, NULL) == ERR_OK);
    }

    // Restart hub on the same persisted directory and reconnect Alice & Bob.
    live_hub_start_in(&lh, false);
    bob.msg_count = 0;
    bob.sync_done = false;
    alice.sync_done = false;
    client_connect(&alice, lh.port, true);
    client_connect(&bob, lh.port, true);
    for (int i = 0; i < 500 && (!alice.sync_done || !bob.sync_done); i++) {
        pump(all, 2, 1);
    }
    CHECK(alice.sync_done && bob.sync_done);

    // Flush Alice's pending_outbox in FIFO order.
    uint32_t bob_before_flush = bob.msg_count;
    OutboxCapture oc = {0};
    CHECK(db_outbox_load(alice_db, cap_outbox, &oc) == ERR_OK && oc.count == 3);
    for (int i = 0; i < oc.count; i++) {
        send_v2(&alice, &alice_chain, oc.items[i].client_nonce, (ProtoMsgKind)oc.items[i].msg_kind,
                oc.items[i].parent_id, oc.items[i].target_message_id,
                oc.items[i].broadcast_to_channel, oc.bodies[i]);
        CHECK(db_outbox_remove(alice_db, oc.items[i].client_nonce) == ERR_OK);
    }
    for (int i = 0; i < 500 && bob.msg_count < bob_before_flush + 3u; i++) {
        pump(all, 2, 1);
    }
    CHECK(bob.msg_count == bob_before_flush + 3u);
    for (int i = 0; i < 3; i++) {
        const RecvMsg *m = &bob.msgs[bob_before_flush + (uint32_t)i];
        uint8_t plain[E2EE_MAX_INNER_PAYLOAD];
        size_t plen = 0;
        CHECK(sk_group_open_v2(&alice.id.pub, &bob_rx_alice, bob.channel_id, alice.user_id,
                               E2EE_MSG_POST, 0, bytes_make(m->ct, m->ct_len),
                               1700000005000LL, plain, sizeof(plain), &plen) == ERR_OK);
        E2eeDmPayload dec = {0};
        CHECK(e2ee_dm_payload_decode(bytes_make(plain, plen), &dec) == ERR_OK);
        CHECK(str_equals(dec.text, str_from_cstr(queued_texts[i])));
    }

    // 6. Zero-knowledge hub disk check: NO canary plaintext anywhere in server.db or segment logs.
    transport_stop(&alice.t);
    transport_stop(&bob.t);
    live_hub_stop_only(&lh);

    const char *canaries[] = {CANARY_ORIG, CANARY_EDITED, CANARY_THREAD, CANARY_BCAST,
                              CANARY_OFF_1, CANARY_OFF_2, CANARY_OFF_3};
    for (size_t i = 0; i < sizeof(canaries) / sizeof(canaries[0]); i++) {
        CHECK(!file_contains_str(lh.db_path, canaries[i]));
        CHECK(!dir_contains_str(lh.seg_dir, canaries[i]));
    }

    db_close(&bob_db);
    db_close(&alice_db);
    sk_chain_wipe(&alice_chain);
    sk_chain_wipe(&bob_chain);
    sk_chain_wipe(&alice_copy);
    sk_chain_wipe(&bob_copy);
    sk_receiver_wipe(&bob_rx_alice);
    sk_receiver_wipe(&alice_rx_bob);
    sk_receiver_wipe(&bob_rx_self);
    e2ee_identity_wipe(&alice.id);
    e2ee_identity_wipe(&bob.id);
    e2ee_identity_wipe(&carol.id);
    live_hub_cleanup(&lh);
}

static void upload_v2(Client *from, SkChain *chain, uint64_t parent_id, bool broadcast,
                      const char *text, const char *filename, uint8_t fill_byte, Attachment *out_att) {
    uint8_t plain[96];
    memset(plain, fill_byte, sizeof(plain));
    size_t cipher_cap = e2ee_file_encrypted_size(sizeof(plain));
    uint8_t *cipher = bigbuf_alloc(cipher_cap);
    CHECK(cipher != NULL);
    Attachment att = {0};
    crypto_sha256(bytes_make(plain, sizeof(plain)), att.sha256);
    att.size = sizeof(plain);
    att.kind = ATTACH_KIND_IMAGE;
    att.width = 64u;
    att.height = 64u;
    CHECK(attachment_set_name(&att, str_from_cstr(filename)));
    size_t cipher_len = 0;
    CHECK(e2ee_file_encrypt(bytes_make(plain, sizeof(plain)), att.e2ee.file_key, att.e2ee.file_header,
                            cipher, cipher_cap, &cipher_len) == ERR_OK);
    att.e2ee.is_encrypted = true;
    att.e2ee.cipher_size = cipher_len;
    crypto_sha256(bytes_make(cipher, cipher_len), att.e2ee.cipher_sha256);

    uint8_t inner[E2EE_MAX_INNER_PAYLOAD];
    size_t inner_len = 0;
    E2eePayloadInput in = {
        .kind = E2EE_MSG_POST,
        .parent_id = parent_id,
        .broadcast_to_channel = broadcast,
        .text = str_from_cstr(text),
        .attachment = &att,
    };
    CHECK(e2ee_payload_encode_v2(&in, inner, sizeof(inner), &inner_len) == ERR_OK);
    uint8_t env[SK_MAX_ENVELOPE_BYTES];
    size_t env_len = 0;
    CHECK(sk_group_seal_v2(&from->id, chain, from->channel_id, from->user_id, 1u, 1700000000000LL,
                           E2EE_MSG_POST, 0u, bytes_make(inner, inner_len),
                           env, sizeof(env), &env_len) == ERR_OK);
    NetCommand cmd = {0};
    CHECK(net_command_make_e2ee_upload_ex(from->channel_id, parent_id, broadcast,
                                          att.e2ee.cipher_sha256, att.e2ee.cipher_size,
                                          bytes_make(env, env_len), &cipher, &cmd) == ERR_OK);
    CHECK(transport_send(from->t, &cmd) == ERR_OK);
    if (out_att != NULL) {
        *out_att = att;
    }
}

static void test_part12_text_media_and_threads(void) {
    LiveHub lh = {0};
    live_hub_start_in(&lh, true);

    Client alice = {.name = "alice"};
    Client bob = {.name = "bob"};
    CHECK(e2ee_identity_generate(&alice.id) == ERR_OK);
    CHECK(e2ee_identity_generate(&bob.id) == ERR_OK);
    client_connect(&alice, lh.port, false);
    client_connect(&bob, lh.port, false);
    Client *all[2] = {&alice, &bob};
    for (int i = 0; i < 400 && (alice.user_id == 0 || bob.user_id == 0); i++) {
        pump(all, 2, 1);
    }
    CHECK(alice.user_id != 0 && bob.user_id != 0);
    client_publish(&alice);
    client_publish(&bob);
    for (int i = 0; i < 400 && (!alice.has_bundle[bob.user_id] || !bob.has_bundle[alice.user_id]); i++) {
        pump(all, 2, 1);
    }
    CHECK(alice.has_bundle[bob.user_id] && bob.has_bundle[alice.user_id]);

    NetCommand create = {.type = NET_CMD_CREATE_CHANNEL};
    snprintf(create.data.create_channel.name, sizeof(create.data.create_channel.name), "%s", CHANNEL_NAME);
    CHECK(transport_send(alice.t, &create) == ERR_OK);
    for (int i = 0; i < 400 && alice.channel_id == 0; i++) {
        pump(all, 2, 1);
    }
    CHECK(alice.channel_id != 0);

    NetCommand inv = {.type = NET_CMD_INVITE};
    inv.data.invite.channel_id = alice.channel_id;
    snprintf(inv.data.invite.user_name, sizeof(inv.data.invite.user_name), "bob");
    CHECK(transport_send(alice.t, &inv) == ERR_OK);
    for (int i = 0; i < 400 && bob.channel_id == 0; i++) {
        pump(all, 2, 1);
    }
    CHECK(bob.channel_id == alice.channel_id);

    SkChain alice_chain = {0};
    CHECK(sk_chain_generate(&alice_chain) == ERR_OK);
    send_sk(&alice, &bob, &alice_chain);
    for (int i = 0; i < 400 && bob.key_count < 1; i++) {
        pump(all, 2, 1);
    }
    CHECK(bob.key_count >= 1);
    SkChain alice_copy = {0};
    CHECK(sk_dist_open(&bob.id, bob.user_id, &alice.id.pub, alice.user_id, bob.channel_id,
                       bob.keys[0].epoch, bytes_make(bob.keys[0].ct, bob.keys[0].ct_len),
                       &alice_copy) == ERR_OK);
    SkReceiver bob_rx_alice = {0};
    sk_receiver_init(&bob_rx_alice, bob.channel_id, alice.user_id, &alice_copy);

    // 1. Multi-image batch + text: img1 carries caption, img2 has empty text, FIFO order.
    Attachment att1 = {0}, att2 = {0}, att_thread = {0};
    upload_v2(&alice, &alice_chain, 0u, false, "Batch caption!", "one.png", 0x11u, &att1);
    upload_v2(&alice, &alice_chain, 0u, false, "", "two.png", 0x22u, &att2);
    for (int i = 0; i < 800 && bob.msg_count < 2u; i++) {
        pump(all, 2, 1);
    }
    CHECK(bob.msg_count == 2u);
    uint64_t root_id = bob.msgs[0].message_id;
    CHECK(root_id != 0 && bob.msgs[0].has_blob && bob.msgs[1].has_blob);
    CHECK(attachment_sha_equal(bob.msgs[0].blob_sha256, att1.e2ee.cipher_sha256));
    CHECK(attachment_sha_equal(bob.msgs[1].blob_sha256, att2.e2ee.cipher_sha256));

    // 2. Thread reply with text + attachment + broadcast=true.
    upload_v2(&alice, &alice_chain, root_id, true, "Thread reply w/ image", "reply.png", 0x33u, &att_thread);
    for (int i = 0; i < 800 && bob.msg_count < 3u; i++) {
        pump(all, 2, 1);
    }
    CHECK(bob.msg_count == 3u);
    CHECK(bob.msgs[2].parent_id == root_id && bob.msgs[2].broadcast_to_channel && bob.msgs[2].has_blob);
    CHECK(attachment_sha_equal(bob.msgs[2].blob_sha256, att_thread.e2ee.cipher_sha256));

    const char *exp_texts[3] = {"Batch caption!", "", "Thread reply w/ image"};
    const Attachment *exp_atts[3] = {&att1, &att2, &att_thread};
    const uint64_t exp_parents[3] = {0u, 0u, root_id};
    const bool exp_bcast[3] = {false, false, true};
    for (size_t i = 0; i < 3; i++) {
        const RecvMsg *m = &bob.msgs[i];
        uint8_t plain[E2EE_MAX_INNER_PAYLOAD];
        size_t plen = 0;
        CHECK(sk_group_open_v2(&alice.id.pub, &bob_rx_alice, bob.channel_id, alice.user_id,
                               E2EE_MSG_POST, 0u, bytes_make(m->ct, m->ct_len),
                               1700000005000LL, plain, sizeof(plain), &plen) == ERR_OK);
        E2eeDmPayload dec = {0};
        CHECK(e2ee_dm_payload_decode(bytes_make(plain, plen), &dec) == ERR_OK);
        CHECK(dec.parent_id == exp_parents[i] && dec.broadcast_to_channel == exp_bcast[i]);
        CHECK(str_equals(dec.text, str_from_cstr(exp_texts[i])));
        CHECK(dec.has_attachment && strcmp(dec.attachment.name, exp_atts[i]->name) == 0);
        CHECK(attachment_sha_equal(dec.attachment.sha256, exp_atts[i]->sha256));
    }

    transport_stop(&alice.t);
    transport_stop(&bob.t);
    live_hub_stop_only(&lh);
    sk_chain_wipe(&alice_chain);
    sk_chain_wipe(&alice_copy);
    sk_receiver_wipe(&bob_rx_alice);
    e2ee_identity_wipe(&alice.id);
    e2ee_identity_wipe(&bob.id);
    live_hub_cleanup(&lh);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_part12_end_to_end);
    RUN_TEST(test_part12_text_media_and_threads);
    return test_finish("part11");
}
