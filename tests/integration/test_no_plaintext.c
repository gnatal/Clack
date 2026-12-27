#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "core/bigbuf.h"
#include "crypto/bot_auth.h"
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "crypto/sender_keys.h"
#include "hub/hub.h"
#include "net/transport.h"
#include "test_util.h"

#define TEST_PASSWORD   "no-plain-test-password"
#define CANARY_TEXT     "FORBIDDEN_HUMAN_PLAINTEXT_88421"
#define CANARY_FILE     "forbidden_plain_file_77319.pdf"
#define MAX_PEERS       32u
#define MAX_RECEIVERS   32u
#define MAX_CHANNELS    16u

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

static void live_hub_start(LiveHub *lh, const char *tag) {
    memset(lh, 0, sizeof(*lh));
    snprintf(lh->dir, sizeof(lh->dir), "/tmp/clack-%s-XXXXXX", tag);
    CHECK(mkdtemp(lh->dir) != NULL);
    snprintf(lh->db_path, sizeof(lh->db_path), "%s/server.db", lh->dir);
    snprintf(lh->seg_dir, sizeof(lh->seg_dir), "%s/segments", lh->dir);
    snprintf(lh->blob_dir, sizeof(lh->blob_dir), "%s/blobs", lh->dir);
    HubConfig cfg = {0};
    cfg.is_loopback_only = true;
    cfg.db_path = lh->db_path;
    cfg.blob_dir = lh->blob_dir;
    cfg.seg_dir = lh->seg_dir;
    cfg.live.user_rate = (RateLimit){.burst = 1000u, .per_second = 1000u};
    cfg.live.register_rate = (RateLimit){.burst = 100u, .per_second = 100u};
    cfg.password_cost = AUTH_COST_MIN;
    CHECK(hub_create(&cfg, &lh->hub) == ERR_OK);
    lh->port = hub_port(lh->hub);
    CHECK(pthread_create(&lh->thread, NULL, hub_thread_fn, lh) == 0);
}

static void live_hub_stop(LiveHub *lh) {
    hub_request_stop(lh->hub);
    pthread_join(lh->thread, NULL);
    hub_destroy(&lh->hub);
    rm_tree_shallow(lh->seg_dir);
    rm_tree_shallow(lh->blob_dir);
    rm_tree_shallow(lh->dir);
}

static bool file_contains(const char *path, const char *needle) {
    struct stat st = {0};
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        return false;
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    uint8_t *buf = malloc((size_t)st.st_size);
    CHECK(buf != NULL);
    size_t got = (buf != NULL) ? fread(buf, 1, (size_t)st.st_size, f) : 0u;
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

typedef struct {
    uint64_t user_id;
    E2eePublicBundle bundle;
} PeerBundle;

typedef struct {
    Transport *t;
    uint64_t user_id;
    uint64_t general_id;
    uint64_t team_id;
    uint64_t dm_id;
    uint64_t gdm_id;
    uint64_t lg_channels[MAX_CHANNELS];
    uint32_t lg_channel_count;
    uint32_t plain_messages;
    uint32_t plain_attachments;
    uint64_t last_plain_author;
    char last_plain_text[256];
    Attachment last_plain_att;
    uint32_t acks;
    uint32_t errors;
    ErrCode last_error;
    uint64_t last_error_ch;
    uint32_t uploads_done;
    uint32_t fetches_done;
    uint32_t fetches_failed;
    ErrCode last_fetch_error;
    uint32_t admin_results;
    ErrCode admin_error;
    uint64_t admin_target;
    char admin_text[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
    bool has_e2ee;
    E2eeIdentity id;
    PeerBundle peers[MAX_PEERS];
    uint32_t peer_count;
    SkReceiver rx[MAX_RECEIVERS];
    uint32_t rx_count;
    uint32_t e2ee_decrypted;
    uint32_t e2ee_failed;
} TestClient;

static const E2eePublicBundle *tc_find_peer(const TestClient *c, uint64_t user_id) {
    for (uint32_t i = 0; i < c->peer_count; i++) {
        if (c->peers[i].user_id == user_id) {
            return &c->peers[i].bundle;
        }
    }
    return NULL;
}

static void tc_on_identity(TestClient *c, const NetEvent *evt) {
    E2eePublicBundle bundle = {0};
    memcpy(bundle.ed25519_pk, evt->data.identity_key.ed25519_pk, E2EE_ED25519_PK_BYTES);
    memcpy(bundle.x25519_pk, evt->data.identity_key.x25519_pk, E2EE_X25519_PK_BYTES);
    memcpy(bundle.signature, evt->data.identity_key.signature, E2EE_SIG_BYTES);
    if (!e2ee_bundle_verify(&bundle)) {
        return;
    }
    for (uint32_t i = 0; i < c->peer_count; i++) {
        if (c->peers[i].user_id == evt->data.identity_key.user_id) {
            c->peers[i].bundle = bundle;
            return;
        }
    }
    if (c->peer_count < MAX_PEERS) {
        c->peers[c->peer_count++] = (PeerBundle){.user_id = evt->data.identity_key.user_id, .bundle = bundle};
    }
}

static void tc_on_sender_key(TestClient *c, const NetEvent *evt) {
    if (!c->has_e2ee || c->rx_count >= MAX_RECEIVERS) {
        return;
    }
    const E2eePublicBundle *sender = tc_find_peer(c, evt->data.sender_key.sender_id);
    CHECK(sender != NULL);
    SkChain chain = {0};
    ErrCode err = sk_dist_open(&c->id, c->user_id, sender, evt->data.sender_key.sender_id,
                               evt->data.sender_key.channel_id, evt->data.sender_key.epoch,
                               bytes_make(evt->data.sender_key.ciphertext, evt->data.sender_key.ciphertext_len),
                               &chain);
    CHECK(err == ERR_OK);
    sk_receiver_init(&c->rx[c->rx_count++], evt->data.sender_key.channel_id,
                     evt->data.sender_key.sender_id, &chain);
    sk_chain_wipe(&chain);
}

static void tc_on_e2ee_message(TestClient *c, const NetEvent *evt) {
    if (!c->has_e2ee) {
        return;
    }
    ByteSlice env = bytes_make(evt->data.e2ee_message.ciphertext, evt->data.e2ee_message.ciphertext_len);
    uint32_t epoch = 0;
    uint32_t iter = 0;
    const E2eePublicBundle *sender = tc_find_peer(c, evt->data.e2ee_message.author_id);
    if (sender == NULL || sk_group_peek(env, &epoch, &iter) != ERR_OK) {
        c->e2ee_failed++;
        return;
    }
    SkReceiver *found = NULL;
    for (uint32_t i = 0; i < c->rx_count; i++) {
        if (c->rx[i].channel_id == evt->data.e2ee_message.channel_id &&
            c->rx[i].sender_id == evt->data.e2ee_message.author_id && c->rx[i].chain.epoch == epoch) {
            found = &c->rx[i];
            break;
        }
    }
    uint8_t plain[2048];
    size_t plain_len = 0;
    E2eeDmPayload payload = {0};
    if (found == NULL ||
        sk_group_open_v2(sender, found, evt->data.e2ee_message.channel_id, evt->data.e2ee_message.author_id,
                         (E2eeMsgKind)evt->data.e2ee_message.msg_kind,
                         evt->data.e2ee_message.target_message_id, env, 1700000000000ll, plain,
                         sizeof(plain), &plain_len) != ERR_OK ||
        e2ee_dm_payload_decode(bytes_make(plain, plain_len), &payload) != ERR_OK ||
        payload.text.len < 13u || memcmp(payload.text.ptr, "load message ", 13u) != 0) {
        c->e2ee_failed++;
        return;
    }
    c->e2ee_decrypted++;
}

static void tc_on_channel(TestClient *c, const NetEvent *evt) {
    uint64_t id = evt->data.channel.channel_id;
    NetCommand sync = {.type = NET_CMD_SYNC};
    sync.data.sync.channel_id = id;
    CHECK(transport_send(c->t, &sync) == ERR_OK);
    if (evt->data.channel.is_dm) {
        c->dm_id = id;
    } else if (evt->data.channel.kind == PROTO_CHANNEL_GROUP_DM) {
        c->gdm_id = id;
    } else if (strcmp(evt->data.channel.name, "general") == 0) {
        c->general_id = id;
    } else if (strcmp(evt->data.channel.name, "team") == 0) {
        c->team_id = id;
    } else if (strncmp(evt->data.channel.name, "lgtest-", 7) == 0 && c->lg_channel_count < MAX_CHANNELS) {
        c->lg_channels[c->lg_channel_count++] = id;
    }
}

static void tc_handle(TestClient *c, NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_WELCOME:      c->user_id = evt->data.welcome.user_id; break;
    case NET_EVT_CHANNEL:      tc_on_channel(c, evt); break;
    case NET_EVT_IDENTITY_KEY: tc_on_identity(c, evt); break;
    case NET_EVT_SENDER_KEY:   tc_on_sender_key(c, evt); break;
    case NET_EVT_E2EE_MESSAGE: tc_on_e2ee_message(c, evt); break;
    case NET_EVT_MESSAGE:
        c->plain_messages++;
        c->last_plain_author = evt->data.message.author_id;
        snprintf(c->last_plain_text, sizeof(c->last_plain_text), "%s", evt->data.message.text);
        if (evt->data.message.has_attachment) {
            c->plain_attachments++;
            c->last_plain_att = evt->data.message.attachment;
        }
        break;
    case NET_EVT_MESSAGE_ACK: c->acks++; break;
    case NET_EVT_SERVER_ERROR:
        c->errors++;
        c->last_error = evt->data.server_error.code;
        c->last_error_ch = evt->data.server_error.channel_id;
        break;
    case NET_EVT_UPLOAD_DONE:   c->uploads_done++; break;
    case NET_EVT_BLOB_FETCHED:  c->fetches_done++; break;
    case NET_EVT_BLOB_FAILED:
        c->fetches_failed++;
        c->last_fetch_error = evt->data.transfer.reason;
        break;
    case NET_EVT_ADMIN_RESULT:
        c->admin_results++;
        c->admin_error = evt->data.admin_result.error;
        c->admin_target = evt->data.admin_result.target_id;
        snprintf(c->admin_text, sizeof(c->admin_text), "%s", evt->data.admin_result.text);
        break;
    default: break;
    }
}

static void tc_drain(TestClient *c) {
    NetEvent evt = {0};
    while (c->t != NULL && transport_poll_event(c->t, &evt)) {
        tc_handle(c, &evt);
        net_event_release(&evt);
    }
}

static void tc_pump_all(TestClient **cs, size_t n) {
    for (size_t i = 0; i < n; i++) {
        tc_drain(cs[i]);
    }
    test_sleep_us(3000);
}

#define PUMP_UNTIL(cs, n, cond)                                 \
    do {                                                        \
        for (int w_ = 0; w_ < 2000 && !(cond); w_++) {          \
            tc_pump_all((cs), (n));                             \
        }                                                       \
        CHECK(cond);                                            \
    } while (0)

static void tc_connect(TestClient *c, uint16_t port, const char *name, const char *bot_token) {
    memset(c, 0, sizeof(*c));
    NetCredentials creds = {0};
    snprintf(creds.user_name, sizeof(creds.user_name), "%s", name);
    if (bot_token != NULL) {
        creds.method = NET_AUTH_TOKEN;
        CHECK(bot_token_parse(str_from_cstr(bot_token), creds.token) == ERR_OK);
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

static void tc_stop(TestClient *c) {
    transport_stop(&c->t);
    for (uint32_t i = 0; i < c->rx_count; i++) {
        sk_receiver_wipe(&c->rx[i]);
    }
    if (c->has_e2ee) {
        e2ee_identity_wipe(&c->id);
    }
}

static void tc_expect_send_text_forbidden(TestClient **cs, size_t n, TestClient *sender, uint64_t ch_id) {
    uint32_t before = sender->errors;
    NetCommand cmd = {0};
    CHECK(net_command_make_send_text_nonce(ch_id, 42u, str_from_cstr(CANARY_TEXT), &cmd) == ERR_OK);
    CHECK(transport_send(sender->t, &cmd) == ERR_OK);
    PUMP_UNTIL(cs, n, sender->errors == before + 1u);
    CHECK(sender->last_error == ERR_FORBIDDEN && sender->last_error_ch == ch_id);
}

static void tc_send_plain_upload(TestClient *sender, uint64_t ch_id, const Attachment *att,
                                 const uint8_t *bytes) {
    uint8_t *copy = bigbuf_alloc((size_t)att->size);
    CHECK(copy != NULL);
    memcpy(copy, bytes, (size_t)att->size);
    NetCommand cmd = {0};
    CHECK(net_command_make_upload(ch_id, att, &copy, &cmd) == ERR_OK);
    CHECK(transport_send(sender->t, &cmd) == ERR_OK);
}

static void check_bot_still_posts(LiveHub *lh, TestClient *alice, TestClient *bob) {
    TestClient *two[2] = {alice, bob};
    NetCommand cmd = {0};
    CHECK(net_command_make_admin(PROTO_ADMIN_BOT_CREATE, 0, 0, (uint32_t)PROTO_SCOPE_MASK,
                                 str_from_cstr("helperbot"), &cmd) == ERR_OK);
    CHECK(transport_send(alice->t, &cmd) == ERR_OK);
    PUMP_UNTIL(two, 2, alice->admin_results == 1u);
    CHECK(alice->admin_error == ERR_OK);
    uint64_t bot_id = alice->admin_target;
    char token[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
    snprintf(token, sizeof(token), "%s", alice->admin_text);

    CHECK(net_command_make_admin(PROTO_ADMIN_BOT_CHANNEL, bot_id, alice->team_id, 1u, str_make("", 0),
                                 &cmd) == ERR_OK);
    CHECK(transport_send(alice->t, &cmd) == ERR_OK);
    PUMP_UNTIL(two, 2, alice->admin_results == 2u);
    CHECK(alice->admin_error == ERR_OK);

    TestClient bot = {0};
    tc_connect(&bot, lh->port, "helperbot", token);
    TestClient *three[3] = {alice, bob, &bot};
    PUMP_UNTIL(three, 3, bot.user_id == bot_id && bot.team_id == alice->team_id);

    CHECK(net_command_make_send_text(bot.team_id, str_from_cstr("bot hello"), &cmd) == ERR_OK);
    CHECK(transport_send(bot.t, &cmd) == ERR_OK);
    PUMP_UNTIL(three, 3, bob->plain_messages == 1u);
    CHECK(bob->last_plain_author == bot_id && strcmp(bob->last_plain_text, "bot hello") == 0);

    uint8_t bytes[128];
    crypto_random_bytes(bytes, sizeof(bytes));
    Attachment att = {.size = sizeof(bytes), .kind = ATTACH_KIND_FILE};
    crypto_sha256(bytes_make(bytes, sizeof(bytes)), att.sha256);
    CHECK(attachment_set_name(&att, str_from_cstr("bot-report.txt")));
    tc_send_plain_upload(&bot, bot.team_id, &att, bytes);
    PUMP_UNTIL(three, 3, bob->plain_attachments == 1u);
    CHECK(strcmp(bob->last_plain_att.name, "bot-report.txt") == 0);

    NetCommand fetch = {.type = NET_CMD_FETCH_BLOB};
    memcpy(fetch.data.fetch_blob.sha256, att.sha256, ATTACH_SHA256_BYTES);
    fetch.data.fetch_blob.size = att.size;
    CHECK(transport_send(bob->t, &fetch) == ERR_OK);
    PUMP_UNTIL(three, 3, bob->fetches_done == 1u);
    tc_stop(&bot);
}

static void check_plain_attachment_forbidden(LiveHub *lh, TestClient **all, TestClient *alice,
                                           TestClient *bob) {
    uint8_t blob[256];
    crypto_random_bytes(blob, sizeof(blob));
    Attachment att = {.size = sizeof(blob), .kind = ATTACH_KIND_FILE};
    crypto_sha256(bytes_make(blob, sizeof(blob)), att.sha256);
    CHECK(attachment_set_name(&att, str_from_cstr(CANARY_FILE)));
    uint32_t errs_before = alice->errors;
    tc_send_plain_upload(alice, alice->team_id, &att, blob);
    PUMP_UNTIL(all, 3, alice->errors == errs_before + 1u);
    CHECK(alice->last_error == ERR_FORBIDDEN && alice->last_error_ch == alice->team_id);

    NetCommand fetch = {.type = NET_CMD_FETCH_BLOB};
    memcpy(fetch.data.fetch_blob.sha256, att.sha256, ATTACH_SHA256_BYTES);
    fetch.data.fetch_blob.size = att.size;
    CHECK(transport_send(bob->t, &fetch) == ERR_OK);
    PUMP_UNTIL(all, 3, bob->fetches_failed == 1u);
    CHECK(bob->last_fetch_error == ERR_NO_SUCH_BLOB);
    CHECK(!dir_contains(lh->seg_dir, CANARY_FILE));
}

static void test_hub_refuses_people_plaintext(void) {
    LiveHub lh;
    live_hub_start(&lh, "noplain");
    TestClient alice = {0}, bob = {0}, carol = {0};
    TestClient *all[3] = {&alice, &bob, &carol};
    tc_connect(&alice, lh.port, "alice", NULL);
    PUMP_UNTIL(all, 1, alice.general_id != 0);
    tc_connect(&bob, lh.port, "bob", NULL);
    tc_connect(&carol, lh.port, "carol", NULL);
    PUMP_UNTIL(all, 3, bob.general_id != 0 && carol.general_id != 0);

    NetCommand create = {.type = NET_CMD_CREATE_CHANNEL};
    snprintf(create.data.create_channel.name, sizeof(create.data.create_channel.name), "team");
    CHECK(transport_send(alice.t, &create) == ERR_OK);
    PUMP_UNTIL(all, 3, alice.team_id != 0);
    NetCommand inv = {.type = NET_CMD_INVITE};
    inv.data.invite.channel_id = alice.team_id;
    snprintf(inv.data.invite.user_name, sizeof(inv.data.invite.user_name), "bob");
    CHECK(transport_send(alice.t, &inv) == ERR_OK);
    NetCommand dm = {.type = NET_CMD_OPEN_DM};
    dm.data.open_dm.user_id = bob.user_id;
    CHECK(transport_send(alice.t, &dm) == ERR_OK);
    uint64_t gdm_ids[2] = {bob.user_id, carol.user_id};
    NetCommand gdm = {0};
    CHECK(net_command_make_open_group_dm(gdm_ids, 2u, &gdm) == ERR_OK);
    CHECK(transport_send(alice.t, &gdm) == ERR_OK);
    PUMP_UNTIL(all, 3, bob.team_id != 0 && bob.dm_id != 0 && bob.gdm_id != 0 && carol.gdm_id != 0);

    tc_expect_send_text_forbidden(all, 3, &alice, alice.general_id);
    tc_expect_send_text_forbidden(all, 3, &alice, alice.team_id);
    tc_expect_send_text_forbidden(all, 3, &alice, alice.dm_id);
    tc_expect_send_text_forbidden(all, 3, &alice, alice.gdm_id);
    check_plain_attachment_forbidden(&lh, all, &alice, &bob);
    CHECK(alice.acks == 0u && alice.plain_messages == 0u && bob.plain_messages == 0u &&
          carol.plain_messages == 0u);
    CHECK(!dir_contains(lh.dir, CANARY_TEXT) && !dir_contains(lh.seg_dir, CANARY_TEXT));

    check_bot_still_posts(&lh, &alice, &bob);
    tc_stop(&alice);
    tc_stop(&bob);
    tc_stop(&carol);
    live_hub_stop(&lh);
}

static pid_t spawn_loadgen(uint16_t port) {
    char addr[64];
    snprintf(addr, sizeof(addr), "127.0.0.1:%u", (unsigned)port);
    pid_t pid = fork();
    if (pid == 0) {
        char *argv[] = {
            (char *)CLACK_LOADGEN_BIN,
            "--server", addr,
            "--bots", "3",
            "--channels", "2",
            "--interval-ms", "5",
            "--messages", "4",
            "--prefix", "lgtest",
            "--invite", "alice",
            NULL,
        };
        execv(CLACK_LOADGEN_BIN, argv);
        _exit(127);
    }
    return pid;
}

static void test_loadgen_sends_e2ee(void) {
    LiveHub lh;
    live_hub_start(&lh, "lge2ee");
    TestClient alice = {0};
    TestClient *one[1] = {&alice};
    tc_connect(&alice, lh.port, "alice", NULL);
    CHECK(e2ee_identity_generate(&alice.id) == ERR_OK);
    alice.has_e2ee = true;
    PUMP_UNTIL(one, 1, alice.user_id != 0 && alice.general_id != 0);

    NetCommand pub = {.type = NET_CMD_PUBLISH_IDENTITY};
    memcpy(pub.data.publish_identity.ed25519_pk, alice.id.pub.ed25519_pk, E2EE_ED25519_PK_BYTES);
    memcpy(pub.data.publish_identity.x25519_pk, alice.id.pub.x25519_pk, E2EE_X25519_PK_BYTES);
    memcpy(pub.data.publish_identity.signature, alice.id.pub.signature, E2EE_SIG_BYTES);
    CHECK(transport_send(alice.t, &pub) == ERR_OK);
    PUMP_UNTIL(one, 1, tc_find_peer(&alice, alice.user_id) != NULL);

    pid_t pid = spawn_loadgen(lh.port);
    CHECK(pid > 0);
    int status = 0;
    bool exited = false;
    for (int i = 0; i < 6000 && !exited; i++) {
        tc_pump_all(one, 1);
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            exited = true;
        }
    }
    CHECK(exited && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    PUMP_UNTIL(one, 1, alice.e2ee_decrypted >= 12u);
    CHECK(alice.lg_channel_count == 2u);
    CHECK(alice.plain_messages == 0u && alice.e2ee_failed == 0u && alice.e2ee_decrypted == 12u);
    CHECK(!dir_contains(lh.dir, "load message ") && !dir_contains(lh.seg_dir, "load message "));

    tc_stop(&alice);
    live_hub_stop(&lh);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_hub_refuses_people_plaintext);
    RUN_TEST(test_loadgen_sends_e2ee);
    return test_finish("no_plaintext");
}
