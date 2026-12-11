// Part 10 integration test: group channel E2EE with Sender Keys through a
// live hub, with three real transports (alice, bob, carol).
//
//   1. Alice distributes her Sender Key to bob and carol (pairwise sealed,
//      relayed and stored by the hub) and sends a group message both read.
//   2. Alice (the creator) removes carol. Everyone gets MEMBER_LEFT; the hub
//      drops any later key addressed to carol and stops fanning out to her.
//   3. Alice rotates to a new epoch for bob only. Bob reads the next message;
//      carol's old chain cannot decrypt it even given the ciphertext.
//   4. Bootstrap order: a reconnecting member receives stored Sender Keys
//      before any channel history; the removed member receives none.
//   5. Permissions: only the creator can remove; anyone can leave.
//   6. Zero plaintext on the hub's disk (database and segment log).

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

#define TEST_PASSWORD "part10-test-password"
#define CHANNEL_NAME  "secret-plans"
#define CANARY_ONE    "GROUP_CANARY_BEFORE_KICK_5512"
#define CANARY_TWO    "GROUP_CANARY_AFTER_KICK_7731"
#define MAX_KEYS      16
#define MAX_MSGS      16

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
    snprintf(lh->dir, sizeof(lh->dir), "/tmp/clack-part10-XXXXXX");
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
    cfg.live.user_rate = (RateLimit){.burst = 100u, .per_second = 100u};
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

// ---------------------------------------------------------------------------
// A scripted client: records what the hub sends it.
// ---------------------------------------------------------------------------

typedef struct {
    uint64_t channel_id;
    uint64_t sender_id;
    uint32_t epoch;
    uint8_t ct[PROTO_MAX_SENDER_KEY_BYTES];
    size_t ct_len;
    uint32_t seq;  // Arrival order among all recorded events.
} KeyEvent;

typedef struct {
    uint64_t message_id;
    uint64_t author_id;
    uint8_t ct[PROTO_MAX_E2EE_BYTES];
    size_t ct_len;
    uint32_t seq;
} MsgEvent;

typedef struct {
    const char *name;
    E2eeIdentity id;
    Transport *t;
    uint64_t user_id;
    uint8_t token[PROTO_TOKEN_BYTES];
    bool has_token;
    uint64_t channel_id;
    E2eePublicBundle bundles[8];  // Indexed by user id (small in tests).
    bool has_bundle[8];
    KeyEvent keys[MAX_KEYS];
    uint32_t key_count;
    MsgEvent msgs[MAX_MSGS];
    uint32_t msg_count;
    uint32_t member_left_count;
    uint64_t last_left_user;
    uint64_t last_left_by;
    uint32_t forbidden_count;
    uint32_t seq;
} GroupClient;

static void on_channel(GroupClient *c, const NetEvent *evt) {
    if (evt->data.channel.is_dm || strcmp(evt->data.channel.name, CHANNEL_NAME) != 0) {
        return;
    }
    // v15: the hub re-announces a channel when its member epoch changes;
    // history is fetched once (a real client syncs from its cursor).
    if (c->channel_id == evt->data.channel.channel_id) {
        return;
    }
    c->channel_id = evt->data.channel.channel_id;
    NetCommand sync = {.type = NET_CMD_SYNC};
    sync.data.sync.channel_id = c->channel_id;
    CHECK(transport_send(c->t, &sync) == ERR_OK);
}

static void on_sender_key(GroupClient *c, const NetEvent *evt) {
    if (c->key_count >= MAX_KEYS) {
        return;
    }
    KeyEvent *k = &c->keys[c->key_count++];
    k->channel_id = evt->data.sender_key.channel_id;
    k->sender_id = evt->data.sender_key.sender_id;
    k->epoch = evt->data.sender_key.epoch;
    k->ct_len = evt->data.sender_key.ciphertext_len;
    memcpy(k->ct, evt->data.sender_key.ciphertext, k->ct_len);
    k->seq = ++c->seq;
}

static void on_message(GroupClient *c, const NetEvent *evt) {
    if (c->msg_count >= MAX_MSGS) {
        return;
    }
    MsgEvent *m = &c->msgs[c->msg_count++];
    m->message_id = evt->data.e2ee_message.message_id;
    m->author_id = evt->data.e2ee_message.author_id;
    m->ct_len = evt->data.e2ee_message.ciphertext_len;
    memcpy(m->ct, evt->data.e2ee_message.ciphertext, m->ct_len);
    m->seq = ++c->seq;
}

static void on_identity(GroupClient *c, const NetEvent *evt) {
    uint64_t uid = evt->data.identity_key.user_id;
    if (uid >= 8) {
        return;
    }
    memcpy(c->bundles[uid].ed25519_pk, evt->data.identity_key.ed25519_pk, 32);
    memcpy(c->bundles[uid].x25519_pk, evt->data.identity_key.x25519_pk, 32);
    memcpy(c->bundles[uid].signature, evt->data.identity_key.signature, 64);
    c->has_bundle[uid] = e2ee_bundle_verify(&c->bundles[uid]);
}

static void client_handle(GroupClient *c, NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_WELCOME:
        c->user_id = evt->data.welcome.user_id;
        if (evt->data.welcome.has_new_token) {
            memcpy(c->token, evt->data.welcome.token, PROTO_TOKEN_BYTES);
            c->has_token = true;
        }
        break;
    case NET_EVT_CHANNEL:      on_channel(c, evt); break;
    case NET_EVT_IDENTITY_KEY: on_identity(c, evt); break;
    case NET_EVT_SENDER_KEY:   on_sender_key(c, evt); break;
    case NET_EVT_E2EE_MESSAGE: on_message(c, evt); break;
    case NET_EVT_MEMBER_LEFT:
        c->member_left_count++;
        c->last_left_user = evt->data.member_left.user_id;
        c->last_left_by = evt->data.member_left.by_user_id;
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

static void client_drain(GroupClient *c) {
    NetEvent evt = {0};
    while (transport_poll_event(c->t, &evt)) {
        client_handle(c, &evt);
        net_event_release(&evt);
    }
}

static void client_connect(GroupClient *c, uint16_t port, bool use_token) {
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

static void client_publish(GroupClient *c) {
    NetCommand pub = {.type = NET_CMD_PUBLISH_IDENTITY};
    memcpy(pub.data.publish_identity.ed25519_pk, c->id.pub.ed25519_pk, 32);
    memcpy(pub.data.publish_identity.x25519_pk, c->id.pub.x25519_pk, 32);
    memcpy(pub.data.publish_identity.signature, c->id.pub.signature, 64);
    CHECK(transport_send(c->t, &pub) == ERR_OK);
}

static void pump(GroupClient **clients, size_t count, int max_iterations) {
    for (int i = 0; i < max_iterations; i++) {
        for (size_t k = 0; k < count; k++) {
            if (clients[k] != NULL && clients[k]->t != NULL) {
                client_drain(clients[k]);
            }
        }
        test_sleep_us(5000);
    }
}

// Pumps until `done` or a 4 s timeout.
#define PUMP_UNTIL(clients, count, done)                 \
    do {                                                 \
        for (int pump_i = 0; pump_i < 800 && !(done); pump_i++) { \
            pump((clients), (count), 1);                 \
        }                                                \
    } while (0)

// ---------------------------------------------------------------------------
// Group crypto helpers (what app_group.c does, without the UI)
// ---------------------------------------------------------------------------

static void send_key(GroupClient *from, const SkChain *chain, uint64_t to_id) {
    uint8_t sealed[SK_DIST_SEALED_BYTES];
    size_t len = 0;
    CHECK(from->has_bundle[to_id]);
    CHECK(sk_dist_seal(&from->id, from->user_id, &from->bundles[to_id], to_id, from->channel_id, chain, sealed,
                       sizeof(sealed), &len) == ERR_OK);
    NetCommand cmd = {0};
    CHECK(net_command_make_send_sender_key(from->channel_id, to_id, chain->epoch, bytes_make(sealed, len), &cmd) ==
          ERR_OK);
    CHECK(transport_send(from->t, &cmd) == ERR_OK);
}

static void send_group_text(GroupClient *from, SkChain *chain, const char *text, uint64_t nonce) {
    uint8_t inner[E2EE_MAX_INNER_PAYLOAD];
    uint8_t env[SK_MAX_ENVELOPE_BYTES];
    size_t inner_len = 0;
    size_t env_len = 0;
    CHECK(e2ee_dm_payload_encode(str_from_cstr(text), NULL, inner, sizeof(inner), &inner_len) == ERR_OK);
    CHECK(sk_group_seal(&from->id, chain, from->channel_id, from->user_id, nonce, 1700000000000ll,
                        bytes_make(inner, inner_len), env, sizeof(env), &env_len) == ERR_OK);
    NetCommand cmd = {0};
    CHECK(net_command_make_send_e2ee(from->channel_id, nonce, bytes_make(env, env_len), &cmd) == ERR_OK);
    CHECK(transport_send(from->t, &cmd) == ERR_OK);
}

// Installs the newest key `reader` holds from `sender` for `epoch`.
static bool install_key(GroupClient *reader, uint64_t sender_id, uint32_t epoch, SkReceiver *out_rx) {
    for (uint32_t i = reader->key_count; i-- > 0;) {
        const KeyEvent *k = &reader->keys[i];
        if (k->sender_id != sender_id || k->epoch != epoch) {
            continue;
        }
        SkChain chain = {0};
        ErrCode err = sk_dist_open(&reader->id, reader->user_id, &reader->bundles[sender_id], sender_id,
                                   k->channel_id, k->epoch, bytes_make(k->ct, k->ct_len), &chain);
        if (err == ERR_OK) {
            sk_receiver_init(out_rx, k->channel_id, sender_id, &chain);
        }
        sk_chain_wipe(&chain);
        return err == ERR_OK;
    }
    return false;
}

static bool read_text(const GroupClient *reader, SkReceiver *rx, uint64_t sender_id, const uint8_t *ct, size_t ct_len,
                      const char *expect) {
    uint8_t plain[E2EE_MAX_INNER_PAYLOAD];
    size_t plain_len = 0;
    ErrCode err = sk_group_open(&reader->bundles[sender_id], rx, reader->channel_id, sender_id, bytes_make(ct, ct_len),
                                1700000000000ll, plain, sizeof(plain), &plain_len);
    E2eeDmPayload payload = {0};
    if (err == ERR_OK) {
        err = e2ee_dm_payload_decode(bytes_make(plain, plain_len), &payload);
    }
    return err == ERR_OK && str_equals(payload.text, str_from_cstr(expect));
}

static bool has_key_for_epoch(const GroupClient *c, uint32_t epoch) {
    for (uint32_t i = 0; i < c->key_count; i++) {
        if (c->keys[i].epoch == epoch) {
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Zero-plaintext check on the hub's files
// ---------------------------------------------------------------------------

static bool file_contains(const char *path, const char *needle) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    static uint8_t buf[1u << 22];
    size_t got = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    size_t len = strlen(needle);
    for (size_t i = 0; i + len <= got; i++) {
        if (memcmp(buf + i, needle, len) == 0) {
            return true;
        }
    }
    return false;
}

static bool dir_contains(const char *dir, const char *needle) {
    DIR *d = opendir(dir);
    if (d == NULL) {
        return false;
    }
    struct dirent *ent = NULL;
    char path[512];
    bool found = false;
    while (!found && (ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
            snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
            found = file_contains(path, needle);
        }
    }
    closedir(d);
    return found;
}

// ---------------------------------------------------------------------------

static void setup_group(LiveHub *lh, GroupClient *alice, GroupClient *bob, GroupClient *carol) {
    GroupClient *all[3] = {alice, bob, carol};
    for (size_t i = 0; i < 3; i++) {
        CHECK(e2ee_identity_generate(&all[i]->id) == ERR_OK);
        client_connect(all[i], lh->port, false);
    }
    PUMP_UNTIL(all, 3, alice->user_id != 0 && bob->user_id != 0 && carol->user_id != 0);
    CHECK(alice->user_id < 8 && bob->user_id < 8 && carol->user_id < 8);
    for (size_t i = 0; i < 3; i++) {
        client_publish(all[i]);
    }
    PUMP_UNTIL(all, 3,
               alice->has_bundle[bob->user_id] && alice->has_bundle[carol->user_id] &&
                   bob->has_bundle[alice->user_id] && carol->has_bundle[alice->user_id]);

    NetCommand create = {.type = NET_CMD_CREATE_CHANNEL};
    snprintf(create.data.create_channel.name, sizeof(create.data.create_channel.name), "%s", CHANNEL_NAME);
    CHECK(transport_send(alice->t, &create) == ERR_OK);
    PUMP_UNTIL(all, 3, alice->channel_id != 0);
    const char *invitees[2] = {"bob", "carol"};
    for (size_t i = 0; i < 2; i++) {
        NetCommand invite = {.type = NET_CMD_INVITE};
        invite.data.invite.channel_id = alice->channel_id;
        snprintf(invite.data.invite.user_name, sizeof(invite.data.invite.user_name), "%s", invitees[i]);
        CHECK(transport_send(alice->t, &invite) == ERR_OK);
    }
    PUMP_UNTIL(all, 3, bob->channel_id != 0 && carol->channel_id != 0);
    CHECK(bob->channel_id == alice->channel_id && carol->channel_id == alice->channel_id);
    pump(all, 3, 20);  // Let the SYNCs finish.
}

static void test_group_e2ee_kick_and_rotation(void) {
    LiveHub lh;
    live_hub_start(&lh);
    GroupClient alice = {.name = "alice"};
    GroupClient bob = {.name = "bob"};
    GroupClient carol = {.name = "carol"};
    GroupClient *all[3] = {&alice, &bob, &carol};
    setup_group(&lh, &alice, &bob, &carol);

    // 1. Epoch 1 to both members, then one message both read.
    SkChain epoch1;
    CHECK(sk_chain_generate(&epoch1) == ERR_OK);
    send_key(&alice, &epoch1, bob.user_id);
    send_key(&alice, &epoch1, carol.user_id);
    send_group_text(&alice, &epoch1, CANARY_ONE, 101);
    PUMP_UNTIL(all, 3, bob.msg_count >= 1 && carol.msg_count >= 1 && alice.msg_count >= 1);
    SkReceiver bob_rx1;
    SkReceiver carol_rx1;
    CHECK(install_key(&bob, alice.user_id, epoch1.epoch, &bob_rx1));
    CHECK(install_key(&carol, alice.user_id, epoch1.epoch, &carol_rx1));
    CHECK(bob.keys[0].seq < bob.msgs[0].seq);  // Key relayed before the message.
    CHECK(read_text(&bob, &bob_rx1, alice.user_id, bob.msgs[0].ct, bob.msgs[0].ct_len, CANARY_ONE));
    CHECK(read_text(&carol, &carol_rx1, alice.user_id, carol.msgs[0].ct, carol.msgs[0].ct_len, CANARY_ONE));

    // 2. Bob (not the creator) cannot remove anyone; alice removes carol.
    uint32_t forbidden_before = bob.forbidden_count;
    NetCommand bad_kick = {.type = NET_CMD_KICK};
    bad_kick.data.kick.channel_id = bob.channel_id;
    bad_kick.data.kick.user_id = carol.user_id;
    CHECK(transport_send(bob.t, &bad_kick) == ERR_OK);
    PUMP_UNTIL(all, 3, bob.forbidden_count > forbidden_before);
    CHECK(bob.forbidden_count > forbidden_before && carol.member_left_count == 0);

    NetCommand kick = {.type = NET_CMD_KICK};
    kick.data.kick.channel_id = alice.channel_id;
    kick.data.kick.user_id = carol.user_id;
    CHECK(transport_send(alice.t, &kick) == ERR_OK);
    PUMP_UNTIL(all, 3, alice.member_left_count > 0 && bob.member_left_count > 0 && carol.member_left_count > 0);
    CHECK(bob.last_left_user == carol.user_id && bob.last_left_by == alice.user_id);
    CHECK(carol.last_left_user == carol.user_id);

    // 3. Rotation: alice retires epoch 1 and hands epoch 2 to bob. A key
    //    addressed to carol now is dropped by the hub.
    sk_chain_wipe(&epoch1);
    SkChain epoch2;
    CHECK(sk_chain_generate(&epoch2) == ERR_OK);
    send_key(&alice, &epoch2, bob.user_id);
    send_key(&alice, &epoch2, carol.user_id);
    uint32_t carol_msgs = carol.msg_count;
    send_group_text(&alice, &epoch2, CANARY_TWO, 102);
    PUMP_UNTIL(all, 3, bob.msg_count >= 2);
    pump(all, 3, 40);
    CHECK(!has_key_for_epoch(&carol, epoch2.epoch));
    CHECK(carol.msg_count == carol_msgs);  // No fan-out to a removed member.
    SkReceiver bob_rx2;
    CHECK(install_key(&bob, alice.user_id, epoch2.epoch, &bob_rx2));
    CHECK(read_text(&bob, &bob_rx2, alice.user_id, bob.msgs[1].ct, bob.msgs[1].ct_len, CANARY_TWO));
    // Even holding the ciphertext, carol's old chain is useless.
    CHECK(!read_text(&carol, &carol_rx1, alice.user_id, bob.msgs[1].ct, bob.msgs[1].ct_len, CANARY_TWO));

    // 4. Carol can no longer post there.
    uint32_t carol_forbidden = carol.forbidden_count;
    send_group_text(&carol, &epoch2, "intruder", 103);
    PUMP_UNTIL(all, 3, carol.forbidden_count > carol_forbidden);
    CHECK(carol.forbidden_count > carol_forbidden);

    // 5. Reconnect: bob's stored keys arrive before history; carol's are gone.
    transport_stop(&bob.t);
    transport_stop(&carol.t);
    GroupClient bob2 = {.name = "bob", .id = bob.id};
    memcpy(bob2.token, bob.token, sizeof(bob2.token));
    GroupClient carol2 = {.name = "carol", .id = carol.id};
    memcpy(carol2.token, carol.token, sizeof(carol2.token));
    GroupClient *again[3] = {&alice, &bob2, &carol2};
    client_connect(&bob2, lh.port, true);
    client_connect(&carol2, lh.port, true);
    PUMP_UNTIL(again, 3, bob2.msg_count >= 2 && carol2.user_id != 0);
    pump(again, 3, 40);
    CHECK(bob2.key_count >= 2 && has_key_for_epoch(&bob2, epoch2.epoch));
    CHECK(bob2.key_count > 0 && bob2.msg_count > 0 && bob2.keys[bob2.key_count - 1u].seq < bob2.msgs[0].seq);
    CHECK(carol2.key_count == 0 && carol2.msg_count == 0);

    // 6. Leaving needs no permission.
    NetCommand leave = {.type = NET_CMD_LEAVE_CHANNEL};
    leave.data.leave_channel.channel_id = bob2.channel_id;
    uint32_t alice_left = alice.member_left_count;
    CHECK(transport_send(bob2.t, &leave) == ERR_OK);
    PUMP_UNTIL(again, 3, alice.member_left_count > alice_left);
    CHECK(alice.last_left_user == bob2.user_id && alice.last_left_by == 0);

    // 7. The hub never stored a readable byte of either message.
    char seg_dir[320];
    snprintf(seg_dir, sizeof(seg_dir), "%s", lh.seg_dir);
    CHECK(!file_contains(lh.db_path, CANARY_ONE) && !file_contains(lh.db_path, CANARY_TWO));
    CHECK(!dir_contains(seg_dir, CANARY_ONE) && !dir_contains(seg_dir, CANARY_TWO));

    sk_receiver_wipe(&bob_rx1);
    sk_receiver_wipe(&carol_rx1);
    sk_receiver_wipe(&bob_rx2);
    sk_chain_wipe(&epoch2);
    transport_stop(&alice.t);
    transport_stop(&bob2.t);
    transport_stop(&carol2.t);
    e2ee_identity_wipe(&alice.id);
    e2ee_identity_wipe(&bob.id);
    e2ee_identity_wipe(&carol.id);
    live_hub_stop(&lh);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_group_e2ee_kick_and_rotation);
    return test_finish("test_part10");
}
