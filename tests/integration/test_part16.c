// Part 16 integration test (protocol v15) against live hubs.
//
//   * Public channels are listed and self-joinable (private ones are not),
//     and a Sender Key reaches someone who joined on their own.
//   * An archived channel is read-only until its creator unarchives it.
//   * A group DM of three becomes a private channel, keeping its id.
//   * A guest sees only its channel and the people in it, and may not
//     browse, join or create.
//   * Two hubs federate one shared channel: people, Sender Keys and posts
//     cross the signed link, and the ciphertext binds the shared crypto_id
//     and global ids so it opens on the other hub.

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

#define TEST_PASSWORD "part16-test-password"
#define MAX_IDS       16u  // User ids stay small in these tests.
#define MAX_CHANNELS  16u
#define MAX_KEYS      16u
#define MAX_MSGS      16u
#define TEST_NOW_MS   1700000000000ll

// ===========================================================================
// Live hubs
// ===========================================================================

typedef struct {
    Hub *hub;
    pthread_t thread;
    bool is_running;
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

static void live_hub_dirs(LiveHub *lh) {
    memset(lh, 0, sizeof(*lh));
    snprintf(lh->dir, sizeof(lh->dir), "/tmp/clack-part16-XXXXXX");
    CHECK(mkdtemp(lh->dir) != NULL);
    snprintf(lh->db_path, sizeof(lh->db_path), "%s/server.db", lh->dir);
    snprintf(lh->seg_dir, sizeof(lh->seg_dir), "%s/server-segments", lh->dir);
    snprintf(lh->blob_dir, sizeof(lh->blob_dir), "%s/server-blobs", lh->dir);
}

static HubConfig live_hub_config(const LiveHub *lh) {
    HubConfig cfg = {0};
    cfg.port = 0;
    cfg.is_loopback_only = true;
    cfg.db_path = lh->db_path;
    cfg.blob_dir = lh->blob_dir;
    cfg.seg_dir = lh->seg_dir;
    cfg.live.user_rate = (RateLimit){.burst = 400u, .per_second = 400u};
    cfg.password_cost = AUTH_COST_MIN;
    cfg.live.allow_member_invites = true;  // Guest invites.
    return cfg;
}

static void live_hub_run(LiveHub *lh, const HubConfig *cfg) {
    CHECK(hub_create(cfg, &lh->hub) == ERR_OK);
    lh->port = hub_port(lh->hub);
    CHECK(pthread_create(&lh->thread, NULL, hub_thread_fn, lh) == 0);
    lh->is_running = true;
}

// Creates the hub once (no thread) just to mint its identity key.
static void live_hub_identity(LiveHub *lh, uint8_t out[AUTH_IDENTITY_PUBLIC_BYTES]) {
    HubConfig cfg = live_hub_config(lh);
    Hub *hub = NULL;
    CHECK(hub_create(&cfg, &hub) == ERR_OK);
    hub_identity_public(hub, out);
    hub_destroy(&hub);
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
    if (lh->is_running) {
        hub_request_stop(lh->hub);
        pthread_join(lh->thread, NULL);
        hub_destroy(&lh->hub);
    }
    rm_tree_shallow(lh->seg_dir);
    rm_tree_shallow(lh->blob_dir);
    rm_tree_shallow(lh->dir);
}

// ===========================================================================
// Clients
// ===========================================================================

typedef struct {
    uint64_t channel_id;
    ProtoChannelKind kind;
    char name[PROTO_MAX_NAME_BYTES + 1];
    ProtoVisibility visibility;
    uint8_t flags;
    uint64_t crypto_id;
} ChannelRecord;

typedef struct {
    uint64_t channel_id;
    uint64_t sender_id;
    uint32_t epoch;
    uint8_t ct[PROTO_MAX_SENDER_KEY_BYTES];
    size_t ct_len;
} KeyRecord;

typedef struct {
    uint64_t channel_id;
    uint64_t author_id;
    uint8_t ct[PROTO_MAX_E2EE_BYTES];
    size_t ct_len;
} MsgRecord;

typedef struct {
    const char *name;
    E2eeIdentity id;
    Transport *t;
    uint64_t user_id;
    uint8_t account_flags;
    uint32_t welcome_count;
    // Indexed by user id.
    bool is_known[MAX_IDS];
    bool is_guest[MAX_IDS];
    bool is_remote[MAX_IDS];
    uint64_t global_ids[MAX_IDS];
    char names[MAX_IDS][PROTO_MAX_NAME_BYTES + 1];
    E2eePublicBundle bundles[MAX_IDS];
    bool has_bundle[MAX_IDS];
    ChannelRecord channels[MAX_CHANNELS];  // Latest announcement per id.
    uint32_t channel_count;
    uint32_t channel_events;
    char directory[MAX_CHANNELS][PROTO_MAX_NAME_BYTES + 1];
    uint64_t directory_ids[MAX_CHANNELS];
    uint32_t directory_count;
    uint32_t list_done_count;
    uint32_t member_count;
    KeyRecord keys[MAX_KEYS];
    uint32_t key_count;
    MsgRecord msgs[MAX_MSGS];
    uint32_t msg_count;
    bool has_invite_code;
    char invite_code[PROTO_INVITE_CODE_CHARS + 1];
    uint32_t forbidden_count;
    uint32_t archived_count;
} Client;

static ChannelRecord *client_channel(Client *c, uint64_t channel_id) {
    for (uint32_t i = 0; i < c->channel_count; i++) {
        if (c->channels[i].channel_id == channel_id) {
            return &c->channels[i];
        }
    }
    return NULL;
}

static const ChannelRecord *client_channel_named(Client *c, const char *name) {
    for (uint32_t i = 0; i < c->channel_count; i++) {
        if (strcmp(c->channels[i].name, name) == 0) {
            return &c->channels[i];
        }
    }
    return NULL;
}

static const ChannelRecord *client_channel_of_kind(Client *c, ProtoChannelKind kind) {
    for (uint32_t i = 0; i < c->channel_count; i++) {
        if (c->channels[i].kind == kind) {
            return &c->channels[i];
        }
    }
    return NULL;
}

static void on_channel(Client *c, const NetEvent *evt) {
    c->channel_events++;
    ChannelRecord *rec = client_channel(c, evt->data.channel.channel_id);
    if (rec == NULL) {
        CHECK(c->channel_count < MAX_CHANNELS);
        rec = &c->channels[c->channel_count++];
        // Live posts reach connections that have synced the channel.
        NetCommand sync = {.type = NET_CMD_SYNC};
        sync.data.sync.channel_id = evt->data.channel.channel_id;
        CHECK(transport_send(c->t, &sync) == ERR_OK);
    }
    rec->channel_id = evt->data.channel.channel_id;
    rec->kind = evt->data.channel.kind;
    snprintf(rec->name, sizeof(rec->name), "%s", evt->data.channel.name);
    rec->visibility = evt->data.channel.visibility;
    rec->flags = evt->data.channel.flags;
    rec->crypto_id = evt->data.channel.crypto_id;
}

static void on_user(Client *c, const NetEvent *evt) {
    uint64_t uid = evt->data.user.user_id;
    if (uid >= MAX_IDS) {
        return;
    }
    c->is_known[uid] = true;
    c->is_guest[uid] = evt->data.user.is_guest;
    c->is_remote[uid] = evt->data.user.is_remote;
    c->global_ids[uid] = evt->data.user.global_id;
    snprintf(c->names[uid], sizeof(c->names[uid]), "%s", evt->data.user.name);
}

static void on_identity(Client *c, const NetEvent *evt) {
    uint64_t uid = evt->data.identity_key.user_id;
    if (uid >= MAX_IDS) {
        return;
    }
    memcpy(c->bundles[uid].ed25519_pk, evt->data.identity_key.ed25519_pk, 32);
    memcpy(c->bundles[uid].x25519_pk, evt->data.identity_key.x25519_pk, 32);
    memcpy(c->bundles[uid].signature, evt->data.identity_key.signature, 64);
    c->has_bundle[uid] = e2ee_bundle_verify(&c->bundles[uid]);
}

static void on_directory(Client *c, const NetEvent *evt) {
    if (c->directory_count < MAX_CHANNELS) {
        snprintf(c->directory[c->directory_count], sizeof(c->directory[0]), "%s",
                 evt->data.channel_directory.name);
        c->directory_ids[c->directory_count] = evt->data.channel_directory.channel_id;
        c->directory_count++;
    }
}

static void on_sender_key(Client *c, const NetEvent *evt) {
    if (c->key_count < MAX_KEYS) {
        KeyRecord *k = &c->keys[c->key_count++];
        k->channel_id = evt->data.sender_key.channel_id;
        k->sender_id = evt->data.sender_key.sender_id;
        k->epoch = evt->data.sender_key.epoch;
        k->ct_len = evt->data.sender_key.ciphertext_len;
        memcpy(k->ct, evt->data.sender_key.ciphertext, k->ct_len);
    }
}

static void on_message(Client *c, const NetEvent *evt) {
    if (c->msg_count < MAX_MSGS) {
        MsgRecord *m = &c->msgs[c->msg_count++];
        m->channel_id = evt->data.e2ee_message.channel_id;
        m->author_id = evt->data.e2ee_message.author_id;
        m->ct_len = evt->data.e2ee_message.ciphertext_len;
        memcpy(m->ct, evt->data.e2ee_message.ciphertext, m->ct_len);
    }
}

static void on_error(Client *c, const NetEvent *evt) {
    if (evt->data.server_error.code == ERR_FORBIDDEN) {
        c->forbidden_count++;
    } else if (evt->data.server_error.code == ERR_ARCHIVED) {
        c->archived_count++;
    }
}

static void on_invite(Client *c, const NetEvent *evt) {
    if (evt->data.invite_link.has_code) {
        memcpy(c->invite_code, evt->data.invite_link.code, sizeof(c->invite_code));
        c->has_invite_code = true;
    }
}

static void client_handle(Client *c, const NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_WELCOME:
        c->welcome_count++;
        c->user_id = evt->data.welcome.user_id;
        c->account_flags = evt->data.welcome.account_flags;
        break;
    case NET_EVT_USER:              on_user(c, evt); break;
    case NET_EVT_CHANNEL:           on_channel(c, evt); break;
    case NET_EVT_MEMBER:            c->member_count++; break;
    case NET_EVT_IDENTITY_KEY:      on_identity(c, evt); break;
    case NET_EVT_CHANNEL_DIRECTORY: on_directory(c, evt); break;
    case NET_EVT_CHANNEL_LIST_DONE: c->list_done_count++; break;
    case NET_EVT_SENDER_KEY:        on_sender_key(c, evt); break;
    case NET_EVT_E2EE_MESSAGE:      on_message(c, evt); break;
    case NET_EVT_SERVER_ERROR:      on_error(c, evt); break;
    case NET_EVT_INVITE_LINK:       on_invite(c, evt); break;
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

static void pump(Client **clients, size_t count, int iterations) {
    for (int i = 0; i < iterations; i++) {
        for (size_t k = 0; k < count; k++) {
            client_drain(clients[k]);
        }
        test_sleep_us(5000);
    }
}

// Pumps until `done` or a ~6 s timeout.
#define PUMP_UNTIL(clients, count, done)                              \
    do {                                                              \
        for (int pump_i = 0; pump_i < 1200 && !(done); pump_i++) {    \
            pump((clients), (count), 1);                              \
        }                                                             \
    } while (0)

static void send_cmd(Client *c, NetCommand *cmd) {
    CHECK(transport_send(c->t, cmd) == ERR_OK);
}

static void client_connect(Client *c, uint16_t port, const char *invite_code) {
    NetCredentials creds = {0};
    snprintf(creds.user_name, sizeof(creds.user_name), "%s", c->name);
    creds.method = NET_AUTH_REGISTER;
    snprintf(creds.password, sizeof(creds.password), "%s", TEST_PASSWORD);
    creds.password_len = strlen(TEST_PASSWORD);
    if (invite_code != NULL) {
        creds.has_invite = true;
        memcpy(creds.invite_code, invite_code, PROTO_INVITE_CODE_CHARS);
    }
    CHECK(transport_start(&creds, NULL, NULL, &c->t) == ERR_OK);
    net_credentials_wipe(&creds);
    NetCommand conn = {.type = NET_CMD_CONNECT};
    snprintf(conn.data.connect.host, sizeof(conn.data.connect.host), "127.0.0.1");
    conn.data.connect.port = port;
    send_cmd(c, &conn);
}

static void client_publish(Client *c) {
    NetCommand pub = {.type = NET_CMD_PUBLISH_IDENTITY};
    memcpy(pub.data.publish_identity.ed25519_pk, c->id.pub.ed25519_pk, 32);
    memcpy(pub.data.publish_identity.x25519_pk, c->id.pub.x25519_pk, 32);
    memcpy(pub.data.publish_identity.signature, c->id.pub.signature, 64);
    send_cmd(c, &pub);
}

// Registers, publishes an identity and waits for the welcome.
static void client_start(Client *c, const char *name, uint16_t port, const char *invite_code) {
    memset(c, 0, sizeof(*c));
    c->name = name;
    CHECK(e2ee_identity_generate(&c->id) == ERR_OK);
    client_connect(c, port, invite_code);
    Client *one[1] = {c};
    PUMP_UNTIL(one, 1, c->welcome_count > 0);
    CHECK(c->welcome_count == 1 && c->user_id != 0 && c->user_id < MAX_IDS);
    client_publish(c);
}

static void client_stop(Client *c) {
    if (c->t != NULL) {
        transport_stop(&c->t);
    }
    e2ee_identity_wipe(&c->id);
}

static void create_channel(Client *c, const char *name, ProtoVisibility visibility) {
    NetCommand cmd = {.type = NET_CMD_CREATE_CHANNEL};
    snprintf(cmd.data.create_channel.name, sizeof(cmd.data.create_channel.name), "%s", name);
    cmd.data.create_channel.visibility = visibility;
    send_cmd(c, &cmd);
}

static void list_public(Client *c) {
    c->directory_count = 0;
    NetCommand cmd = {.type = NET_CMD_CHANNEL_LIST_PUBLIC};
    send_cmd(c, &cmd);
}

static void join_channel(Client *c, uint64_t channel_id) {
    NetCommand cmd = {.type = NET_CMD_CHANNEL_JOIN};
    cmd.data.channel_join.channel_id = channel_id;
    send_cmd(c, &cmd);
}

static void update_channel(Client *c, uint64_t channel_id, ProtoChannelUpdateOp op) {
    NetCommand cmd = {0};
    CHECK(net_command_make_channel_update(channel_id, op, str_from_cstr(""), PROTO_VISIBILITY_PUBLIC, &cmd) ==
          ERR_OK);
    send_cmd(c, &cmd);
}

static uint64_t directory_id(const Client *c, const char *name) {
    for (uint32_t i = 0; i < c->directory_count; i++) {
        if (strcmp(c->directory[i], name) == 0) {
            return c->directory_ids[i];
        }
    }
    return 0;
}

static uint64_t user_named(const Client *c, const char *name) {
    for (uint64_t uid = 1; uid < MAX_IDS; uid++) {
        if (c->is_known[uid] && strcmp(c->names[uid], name) == 0) {
            return uid;
        }
    }
    return 0;
}

// ===========================================================================
// Group crypto (what app_group.c does, with explicit bindings)
// ===========================================================================

typedef struct {
    uint64_t channel;  // Local id: what the hub routes by.
    uint64_t bind_channel;
    uint64_t bind_self;
} Binding;

static void send_key(Client *from, const Binding *b, const SkChain *chain, uint64_t to_id, uint64_t bind_to) {
    uint8_t sealed[SK_DIST_SEALED_BYTES];
    size_t len = 0;
    CHECK(from->has_bundle[to_id]);
    CHECK(sk_dist_seal(&from->id, b->bind_self, &from->bundles[to_id], bind_to, b->bind_channel, chain, sealed,
                       sizeof(sealed), &len) == ERR_OK);
    NetCommand cmd = {0};
    CHECK(net_command_make_send_sender_key(b->channel, to_id, chain->epoch, bytes_make(sealed, len), &cmd) ==
          ERR_OK);
    send_cmd(from, &cmd);
}

static void send_text(Client *from, const Binding *b, SkChain *chain, const char *text, uint64_t nonce) {
    uint8_t inner[E2EE_MAX_INNER_PAYLOAD];
    uint8_t env[SK_MAX_ENVELOPE_BYTES];
    size_t inner_len = 0;
    size_t env_len = 0;
    CHECK(e2ee_dm_payload_encode(str_from_cstr(text), NULL, inner, sizeof(inner), &inner_len) == ERR_OK);
    CHECK(sk_group_seal(&from->id, chain, b->bind_channel, b->bind_self, nonce, TEST_NOW_MS,
                        bytes_make(inner, inner_len), env, sizeof(env), &env_len) == ERR_OK);
    NetCommand cmd = {0};
    CHECK(net_command_make_send_e2ee(b->channel, nonce, bytes_make(env, env_len), &cmd) == ERR_OK);
    send_cmd(from, &cmd);
}

// Opens the newest key from `sender_id` as `reader`.
static bool install_key(const Client *reader, const Binding *b, uint64_t sender_id, uint64_t bind_sender,
                        SkReceiver *out_rx) {
    for (uint32_t i = reader->key_count; i-- > 0;) {
        const KeyRecord *k = &reader->keys[i];
        if (k->sender_id != sender_id || k->channel_id != b->channel) {
            continue;
        }
        SkChain chain = {0};
        ErrCode err = sk_dist_open(&reader->id, b->bind_self, &reader->bundles[sender_id], bind_sender,
                                   b->bind_channel, k->epoch, bytes_make(k->ct, k->ct_len), &chain);
        if (err == ERR_OK) {
            sk_receiver_init(out_rx, b->bind_channel, bind_sender, &chain);
        }
        sk_chain_wipe(&chain);
        return err == ERR_OK;
    }
    return false;
}

static bool read_text(const Client *reader, const Binding *b, SkReceiver *rx, const MsgRecord *m,
                      uint64_t bind_author, const char *expect) {
    uint8_t plain[E2EE_MAX_INNER_PAYLOAD];
    size_t plain_len = 0;
    ErrCode err = sk_group_open(&reader->bundles[m->author_id], rx, b->bind_channel, bind_author,
                                bytes_make(m->ct, m->ct_len), TEST_NOW_MS, plain, sizeof(plain), &plain_len);
    E2eeDmPayload payload = {0};
    if (err == ERR_OK) {
        err = e2ee_dm_payload_decode(bytes_make(plain, plain_len), &payload);
    }
    return err == ERR_OK && str_equals(payload.text, str_from_cstr(expect));
}

static Binding local_binding(const Client *c, uint64_t channel_id) {
    return (Binding){.channel = channel_id, .bind_channel = channel_id, .bind_self = c->user_id};
}

// ===========================================================================
// One hub: alice, bob, carol
// ===========================================================================

typedef struct {
    LiveHub lh;
    Client alice;
    Client bob;
    Client carol;
} Fixture;

static void fixture_start(Fixture *f) {
    memset(f, 0, sizeof(*f));
    live_hub_dirs(&f->lh);
    HubConfig cfg = live_hub_config(&f->lh);
    live_hub_run(&f->lh, &cfg);
    client_start(&f->alice, "alice", f->lh.port, NULL);
    client_start(&f->bob, "bob", f->lh.port, NULL);
    client_start(&f->carol, "carol", f->lh.port, NULL);
    Client *all[3] = {&f->alice, &f->bob, &f->carol};
    uint64_t a = f->alice.user_id;
    uint64_t b = f->bob.user_id;
    uint64_t c = f->carol.user_id;
    PUMP_UNTIL(all, 3,
               f->alice.has_bundle[b] && f->alice.has_bundle[c] && f->bob.has_bundle[a] && f->carol.has_bundle[a]);
    CHECK(f->alice.has_bundle[b] && f->bob.has_bundle[a]);
}

static void fixture_stop(Fixture *f) {
    client_stop(&f->alice);
    client_stop(&f->bob);
    client_stop(&f->carol);
    live_hub_stop(&f->lh);
}

// Discovery, self-join and a Sender Key to the newcomer. Leaves bob in
// #lobby (public) and alice alone in #secret (private).
static void check_discovery_and_join(Fixture *f) {
    Client *all[3] = {&f->alice, &f->bob, &f->carol};
    create_channel(&f->alice, "lobby", PROTO_VISIBILITY_PUBLIC);
    create_channel(&f->alice, "secret", PROTO_VISIBILITY_PRIVATE);
    PUMP_UNTIL(all, 3, client_channel_named(&f->alice, "lobby") && client_channel_named(&f->alice, "secret"));
    const ChannelRecord *secret = client_channel_named(&f->alice, "secret");
    CHECK(secret != NULL && secret->visibility == PROTO_VISIBILITY_PRIVATE);
    uint64_t secret_id = secret->channel_id;

    list_public(&f->bob);
    PUMP_UNTIL(all, 3, f->bob.list_done_count > 0);
    uint64_t lobby_id = directory_id(&f->bob, "lobby");
    CHECK(lobby_id != 0);
    CHECK(directory_id(&f->bob, "secret") == 0);  // Private channels are never listed.

    join_channel(&f->bob, secret_id);  // Not listed, and not joinable either.
    PUMP_UNTIL(all, 3, f->bob.forbidden_count > 0);
    CHECK(f->bob.forbidden_count == 1 && client_channel(&f->bob, secret_id) == NULL);

    uint32_t members_before = f->alice.member_count;
    join_channel(&f->bob, lobby_id);
    PUMP_UNTIL(all, 3, client_channel(&f->bob, lobby_id) != NULL && f->alice.member_count > members_before);
    CHECK(client_channel(&f->bob, lobby_id) != NULL);
    CHECK(f->alice.member_count > members_before);  // Alice learns bob joined.
    CHECK(client_channel(&f->carol, lobby_id) == NULL);  // Carol never joined.

    // Alice hands the newcomer her Sender Key; bob opens it and reads her post.
    Binding alice_b = local_binding(&f->alice, lobby_id);
    Binding bob_b = local_binding(&f->bob, lobby_id);
    SkChain chain = {0};
    CHECK(sk_chain_generate(&chain) == ERR_OK);
    send_key(&f->alice, &alice_b, &chain, f->bob.user_id, f->bob.user_id);
    send_text(&f->alice, &alice_b, &chain, "welcome to the lobby", 1);
    PUMP_UNTIL(all, 3, f->bob.key_count > 0 && f->bob.msg_count > 0);
    SkReceiver rx = {0};
    CHECK(install_key(&f->bob, &bob_b, f->alice.user_id, f->alice.user_id, &rx));
    CHECK(f->bob.msg_count == 1 && read_text(&f->bob, &bob_b, &rx, &f->bob.msgs[0], f->alice.user_id,
                                             "welcome to the lobby"));
    sk_receiver_wipe(&rx);
    sk_chain_wipe(&chain);
}

static void check_guest_isolation(Fixture *f, uint64_t lobby_id) {
    Client *all[3] = {&f->alice, &f->bob, &f->carol};
    NetCommand invite = {0};
    CHECK(net_command_make_guest_invite(7ull * 24u * 3600u * 1000u, 1, PROTO_GUEST_SINGLE, &lobby_id, 1, &invite) ==
          ERR_OK);
    send_cmd(&f->alice, &invite);
    PUMP_UNTIL(all, 3, f->alice.has_invite_code);
    CHECK(f->alice.has_invite_code);

    Client guest;
    client_start(&guest, "visitor", f->lh.port, f->alice.invite_code);
    Client *with_guest[4] = {&f->alice, &f->bob, &f->carol, &guest};
    PUMP_UNTIL(with_guest, 4, client_channel(&guest, lobby_id) != NULL && f->carol.is_known[guest.user_id]);
    CHECK((guest.account_flags & PROTO_ACCOUNT_GUEST) != 0);
    CHECK(guest.channel_count == 1 && client_channel(&guest, lobby_id) != NULL);
    // It sees the lobby's people, and nobody else.
    CHECK(guest.is_known[f->alice.user_id] && guest.is_known[f->bob.user_id]);
    CHECK(!guest.is_known[f->carol.user_id] && !guest.has_bundle[f->carol.user_id]);
    // Members see the guest, marked as one.
    CHECK(f->carol.is_known[guest.user_id] && f->carol.is_guest[guest.user_id]);

    list_public(&guest);
    create_channel(&guest, "guest-made", PROTO_VISIBILITY_PUBLIC);
    const ChannelRecord *secret = client_channel_named(&f->alice, "secret");
    CHECK(secret != NULL);
    join_channel(&guest, secret->channel_id);
    PUMP_UNTIL(with_guest, 4, guest.forbidden_count >= 3);
    CHECK(guest.forbidden_count == 3 && guest.directory_count == 0 && guest.channel_count == 1);
    client_stop(&guest);
}

static void check_archive(Fixture *f, uint64_t lobby_id) {
    Client *all[3] = {&f->alice, &f->bob, &f->carol};
    update_channel(&f->bob, lobby_id, PROTO_CHUPD_ARCHIVE);  // Not the creator.
    PUMP_UNTIL(all, 3, f->bob.forbidden_count > 1);
    CHECK(f->bob.forbidden_count == 2);

    update_channel(&f->alice, lobby_id, PROTO_CHUPD_ARCHIVE);
    PUMP_UNTIL(all, 3, (client_channel(&f->bob, lobby_id)->flags & PROTO_CHANNEL_ARCHIVED) != 0);
    CHECK((client_channel(&f->bob, lobby_id)->flags & PROTO_CHANNEL_ARCHIVED) != 0);

    Binding bob_b = local_binding(&f->bob, lobby_id);
    SkChain chain = {0};
    CHECK(sk_chain_generate(&chain) == ERR_OK);
    uint32_t alice_msgs = f->alice.msg_count;
    send_text(&f->bob, &bob_b, &chain, "posted while archived", 2);
    PUMP_UNTIL(all, 3, f->bob.archived_count > 0);
    CHECK(f->bob.archived_count == 1);
    pump(all, 3, 20);
    CHECK(f->alice.msg_count == alice_msgs);  // Nothing was stored or relayed.

    update_channel(&f->alice, lobby_id, PROTO_CHUPD_UNARCHIVE);
    PUMP_UNTIL(all, 3, (client_channel(&f->bob, lobby_id)->flags & PROTO_CHANNEL_ARCHIVED) == 0);
    send_text(&f->bob, &bob_b, &chain, "posted after unarchive", 3);
    PUMP_UNTIL(all, 3, f->alice.msg_count > alice_msgs);
    CHECK(f->alice.msg_count == alice_msgs + 1u && f->bob.archived_count == 1);
    sk_chain_wipe(&chain);
}

static void check_group_dm(Fixture *f) {
    Client *all[3] = {&f->alice, &f->bob, &f->carol};
    uint64_t others[2] = {f->bob.user_id, f->carol.user_id};
    NetCommand open = {0};
    CHECK(net_command_make_open_group_dm(others, 2, &open) == ERR_OK);
    send_cmd(&f->alice, &open);
    PUMP_UNTIL(all, 3,
               client_channel_of_kind(&f->bob, PROTO_CHANNEL_GROUP_DM) &&
                   client_channel_of_kind(&f->carol, PROTO_CHANNEL_GROUP_DM) &&
                   client_channel_of_kind(&f->alice, PROTO_CHANNEL_GROUP_DM));
    const ChannelRecord *gdm = client_channel_of_kind(&f->alice, PROTO_CHANNEL_GROUP_DM);
    CHECK(gdm != NULL && gdm->name[0] == '\0' && gdm->visibility == PROTO_VISIBILITY_PRIVATE);
    uint64_t gdm_id = gdm->channel_id;
    CHECK(client_channel(&f->bob, gdm_id) != NULL && client_channel(&f->carol, gdm_id) != NULL);

    NetCommand convert = {.type = NET_CMD_CONVERT_GROUP_DM};
    convert.data.convert_group_dm.channel_id = gdm_id;
    snprintf(convert.data.convert_group_dm.name, sizeof(convert.data.convert_group_dm.name), "team");
    send_cmd(&f->carol, &convert);  // Any member may convert.
    PUMP_UNTIL(all, 3,
               client_channel(&f->alice, gdm_id)->kind == PROTO_CHANNEL_NAMED &&
                   client_channel(&f->bob, gdm_id)->kind == PROTO_CHANNEL_NAMED);
    const ChannelRecord *team = client_channel(&f->bob, gdm_id);
    CHECK(team->kind == PROTO_CHANNEL_NAMED && strcmp(team->name, "team") == 0);
    CHECK(team->visibility == PROTO_VISIBILITY_PRIVATE);  // Same people, same id, still private.
}

static void test_single_hub(void) {
    Fixture f;
    fixture_start(&f);
    check_discovery_and_join(&f);
    const ChannelRecord *lobby = client_channel_named(&f.alice, "lobby");
    CHECK(lobby != NULL);
    uint64_t lobby_id = lobby->channel_id;
    check_guest_isolation(&f, lobby_id);
    check_archive(&f, lobby_id);
    check_group_dm(&f);
    fixture_stop(&f);
}

// ===========================================================================
// Two hubs: alice on A, bob on B, sharing #shared
// ===========================================================================

#define SHARED_NAME "shared"

static void fed_peer(HubConfig *cfg, const char *own_label, const char *peer_label, const uint8_t identity[32],
                     uint16_t dial_port) {
    snprintf(cfg->fed_label, sizeof(cfg->fed_label), "%s", own_label);
    HubFedPeer *peer = &cfg->fed_peers[0];
    snprintf(peer->label, sizeof(peer->label), "%s", peer_label);
    snprintf(peer->channel, sizeof(peer->channel), "%s", SHARED_NAME);
    memcpy(peer->identity, identity, AUTH_IDENTITY_PUBLIC_BYTES);
    if (dial_port != 0) {
        snprintf(peer->host, sizeof(peer->host), "127.0.0.1");
        peer->port = dial_port;
    }
    cfg->fed_peer_count = 1;
}

// Lists the public channels and joins #shared; returns its local id.
static uint64_t join_shared(Client *c, Client **all, size_t n) {
    list_public(c);
    PUMP_UNTIL(all, n, c->list_done_count > 0);
    uint64_t id = directory_id(c, SHARED_NAME);
    CHECK(id != 0);
    join_channel(c, id);
    PUMP_UNTIL(all, n, client_channel(c, id) != NULL);
    CHECK(client_channel(c, id) != NULL);
    return id;
}

static void test_two_hub_federation(void) {
    LiveHub hub_a;
    LiveHub hub_b;
    live_hub_dirs(&hub_a);
    live_hub_dirs(&hub_b);
    uint8_t key_a[AUTH_IDENTITY_PUBLIC_BYTES];
    uint8_t key_b[AUTH_IDENTITY_PUBLIC_BYTES];
    live_hub_identity(&hub_a, key_a);
    live_hub_identity(&hub_b, key_b);
    // B accepts; A dials B once B's port is known.
    HubConfig cfg_b = live_hub_config(&hub_b);
    fed_peer(&cfg_b, "b", "a", key_a, 0);
    live_hub_run(&hub_b, &cfg_b);
    HubConfig cfg_a = live_hub_config(&hub_a);
    fed_peer(&cfg_a, "a", "b", key_b, hub_b.port);
    live_hub_run(&hub_a, &cfg_a);

    Client alice;
    Client bob;
    client_start(&alice, "alice", hub_a.port, NULL);
    client_start(&bob, "bob", hub_b.port, NULL);
    Client *all[2] = {&alice, &bob};
    uint64_t shared_a = join_shared(&alice, all, 2);
    uint64_t shared_b = join_shared(&bob, all, 2);

    // Each side learns the other's person, identity and global id.
    PUMP_UNTIL(all, 2, user_named(&alice, "bob@b") != 0 && user_named(&bob, "alice@a") != 0);
    uint64_t bob_on_a = user_named(&alice, "bob@b");
    uint64_t alice_on_b = user_named(&bob, "alice@a");
    CHECK(bob_on_a != 0 && alice_on_b != 0);
    PUMP_UNTIL(all, 2, alice.has_bundle[bob_on_a] && bob.has_bundle[alice_on_b]);
    CHECK(alice.has_bundle[bob_on_a] && bob.has_bundle[alice_on_b]);
    CHECK(alice.is_remote[bob_on_a] && bob.is_remote[alice_on_b] && !alice.is_remote[alice.user_id]);
    uint64_t alice_global = alice.global_ids[alice.user_id];
    uint64_t bob_global = bob.global_ids[bob.user_id];
    CHECK(alice_global != 0 && bob_global != 0 && alice_global != bob_global);
    CHECK(alice.global_ids[bob_on_a] == bob_global && bob.global_ids[alice_on_b] == alice_global);

    // Both hubs call the channel by the same crypto id.
    const ChannelRecord *ch_a = client_channel(&alice, shared_a);
    const ChannelRecord *ch_b = client_channel(&bob, shared_b);
    CHECK((ch_a->flags & PROTO_CHANNEL_SHARED) != 0 && (ch_b->flags & PROTO_CHANNEL_SHARED) != 0);
    CHECK(ch_a->crypto_id != 0 && ch_a->crypto_id == ch_b->crypto_id);

    Binding alice_b = {.channel = shared_a, .bind_channel = ch_a->crypto_id, .bind_self = alice_global};
    Binding bob_b = {.channel = shared_b, .bind_channel = ch_b->crypto_id, .bind_self = bob_global};
    SkChain chain = {0};
    CHECK(sk_chain_generate(&chain) == ERR_OK);
    send_key(&alice, &alice_b, &chain, bob_on_a, bob_global);
    send_text(&alice, &alice_b, &chain, "hello across hubs", 1);
    PUMP_UNTIL(all, 2, bob.key_count > 0 && bob.msg_count > 0);
    CHECK(bob.key_count == 1 && bob.keys[0].sender_id == alice_on_b);
    SkReceiver rx = {0};
    CHECK(install_key(&bob, &bob_b, alice_on_b, alice_global, &rx));
    CHECK(bob.msg_count == 1 && bob.msgs[0].author_id == alice_on_b && bob.msgs[0].channel_id == shared_b);
    CHECK(read_text(&bob, &bob_b, &rx, &bob.msgs[0], alice_global, "hello across hubs"));
    // Bound to the local ids instead, the same ciphertext does not open.
    SkReceiver wrong = {0};
    CHECK(!install_key(&bob, &(Binding){.channel = shared_b, .bind_channel = shared_b, .bind_self = bob.user_id},
                       alice_on_b, alice_on_b, &wrong));

    // And back: bob's post reaches alice, from bob's shadow on A, once.
    SkChain bob_chain = {0};
    CHECK(sk_chain_generate(&bob_chain) == ERR_OK);
    uint32_t alice_before = alice.msg_count;  // Her own post echoes to her.
    send_text(&bob, &bob_b, &bob_chain, "and back again", 1);
    PUMP_UNTIL(all, 2, alice.msg_count > alice_before);
    pump(all, 2, 40);
    CHECK(alice.msg_count == alice_before + 1u && alice.msgs[alice_before].author_id == bob_on_a);
    CHECK(bob.msg_count == 2);  // His own echo; alice's post did not bounce back.

    sk_receiver_wipe(&rx);
    sk_chain_wipe(&chain);
    sk_chain_wipe(&bob_chain);
    client_stop(&alice);
    client_stop(&bob);
    live_hub_stop(&hub_a);
    live_hub_stop(&hub_b);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_single_hub);
    RUN_TEST(test_two_hub_federation);
    return test_finish("test_part16");
}
