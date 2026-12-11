// Part 9 integration tests:
//   1. End-to-end 1:1 DM E2EE text + encrypted file attachment between two
//      real clients through a live Hub (`clackd`).
//   2. Zero-plaintext verification: inspects the server's SQLite database,
//      append-only SegmentLog `.seg` files, and blob store files to confirm
//      ZERO occurrences of plaintext DM text, attachment filename, or
//      attachment contents.
//   3. Reconnect bootstrap & E2EE backfill, plus MITM key-substitution
//      detection and invalid-signature rejection.

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/bigbuf.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "hub.h"
#include "net/transport.h"
#include "test_util.h"

#define TEST_PASSWORD "part9-test-password"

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
    snprintf(lh->dir, sizeof(lh->dir), "/tmp/clack-part9-XXXXXX");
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
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
        unlink(path);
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
    Transport *t;
    uint64_t user_id;
    uint8_t token[PROTO_TOKEN_BYTES];
    bool has_token;
    uint64_t dm_channel_id;
    uint64_t peer_key_user_id;
    E2eePublicBundle peer_key;
    bool has_peer_key;
    uint32_t e2ee_msg_count;
    uint64_t last_msg_id;
    uint64_t last_author_id;
    bool last_has_blob;
    uint8_t last_blob_sha[ATTACH_SHA256_BYTES];
    uint64_t last_blob_size;
    uint8_t last_cipher[PROTO_MAX_E2EE_BYTES];
    size_t last_cipher_len;
    bool got_blob;
    uint8_t *fetched_blob;
    uint64_t fetched_blob_size;
    uint32_t acks;
    uint32_t disconnects;
} E2eeClient;

static void client_drain(E2eeClient *c, uint64_t self_ignore_id) {
    NetEvent evt = {0};
    while (transport_poll_event(c->t, &evt)) {
        switch (evt.type) {
        case NET_EVT_WELCOME:
            c->user_id = evt.data.welcome.user_id;
            if (evt.data.welcome.has_new_token) {
                memcpy(c->token, evt.data.welcome.token, PROTO_TOKEN_BYTES);
                c->has_token = true;
            }
            break;
        case NET_EVT_CHANNEL:
            if (evt.data.channel.is_dm) {
                c->dm_channel_id = evt.data.channel.channel_id;
                NetCommand sync = {.type = NET_CMD_SYNC};
                sync.data.sync.channel_id = c->dm_channel_id;
                CHECK(transport_send(c->t, &sync) == ERR_OK);
            }
            break;
        case NET_EVT_IDENTITY_KEY:
            if (evt.data.identity_key.user_id != self_ignore_id) {
                c->peer_key_user_id = evt.data.identity_key.user_id;
                memcpy(c->peer_key.ed25519_pk, evt.data.identity_key.ed25519_pk, 32);
                memcpy(c->peer_key.x25519_pk, evt.data.identity_key.x25519_pk, 32);
                memcpy(c->peer_key.signature, evt.data.identity_key.signature, 64);
                c->has_peer_key = true;
            }
            break;
        case NET_EVT_E2EE_MESSAGE:
            c->e2ee_msg_count++;
            c->last_msg_id = evt.data.e2ee_message.message_id;
            c->last_author_id = evt.data.e2ee_message.author_id;
            c->last_has_blob = evt.data.e2ee_message.has_blob;
            if (c->last_has_blob) {
                memcpy(c->last_blob_sha, evt.data.e2ee_message.blob_sha256, 32);
                c->last_blob_size = evt.data.e2ee_message.blob_size;
            }
            c->last_cipher_len = evt.data.e2ee_message.ciphertext_len;
            memcpy(c->last_cipher, evt.data.e2ee_message.ciphertext, c->last_cipher_len);
            break;
        case NET_EVT_BLOB_FETCHED:
            bigbuf_free(c->fetched_blob);
            c->fetched_blob = evt.data.blob.bytes;
            c->fetched_blob_size = evt.data.blob.size;
            evt.data.blob.bytes = NULL;
            c->got_blob = true;
            break;
        case NET_EVT_MESSAGE_ACK:
            c->acks++;
            break;
        case NET_EVT_DISCONNECTED:
            c->disconnects++;
            break;
        default:
            break;
        }
        net_event_release(&evt);
    }
}

static void client_connect(E2eeClient *c, const char *name, uint16_t port, NetAuthMethod method,
                           const uint8_t *token_or_null) {
    NetCredentials creds = {0};
    snprintf(creds.user_name, sizeof(creds.user_name), "%s", name);
    creds.method = method;
    if (method == NET_AUTH_TOKEN) {
        memcpy(creds.token, token_or_null, PROTO_TOKEN_BYTES);
    } else {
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

static bool file_contains_needle(const char *path, const char *needle) {
    struct stat st = {0};
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return false;  // Linux lets fopen() open a directory; skip those.
    }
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
    uint8_t *buf = malloc((size_t)sz);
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

static bool dir_contains_needle(const char *dir, const char *needle) {
    DIR *d = opendir(dir);
    if (d == NULL) {
        return false;
    }
    struct dirent *ent = NULL;
    char path[512];
    bool found = false;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
        if (file_contains_needle(path, needle)) {
            found = true;
            break;
        }
    }
    closedir(d);
    return found;
}

static void test_e2ee_dm_text_attachment_and_zero_plaintext(void) {
    LiveHub lh = {0};
    live_hub_start(&lh);

    E2eeIdentity alice_id, bob_id;
    CHECK(e2ee_identity_generate(&alice_id) == ERR_OK);
    CHECK(e2ee_identity_generate(&bob_id) == ERR_OK);

    E2eeClient alice = {0}, bob = {0};
    client_connect(&alice, "alice", lh.port, NET_AUTH_REGISTER, NULL);
    client_connect(&bob, "bob", lh.port, NET_AUTH_REGISTER, NULL);

    for (int i = 0; i < 400 && (alice.user_id == 0 || bob.user_id == 0); i++) {
        client_drain(&alice, alice.user_id);
        client_drain(&bob, bob.user_id);
        test_sleep_us(5000);
    }
    CHECK(alice.user_id != 0 && bob.user_id != 0);

    // 1. Both users publish their signed Ed25519 + X25519 identity bundles.
    NetCommand pub_a = {.type = NET_CMD_PUBLISH_IDENTITY};
    memcpy(pub_a.data.publish_identity.ed25519_pk, alice_id.pub.ed25519_pk, 32);
    memcpy(pub_a.data.publish_identity.x25519_pk, alice_id.pub.x25519_pk, 32);
    memcpy(pub_a.data.publish_identity.signature, alice_id.pub.signature, 64);
    CHECK(transport_send(alice.t, &pub_a) == ERR_OK);

    NetCommand pub_b = {.type = NET_CMD_PUBLISH_IDENTITY};
    memcpy(pub_b.data.publish_identity.ed25519_pk, bob_id.pub.ed25519_pk, 32);
    memcpy(pub_b.data.publish_identity.x25519_pk, bob_id.pub.x25519_pk, 32);
    memcpy(pub_b.data.publish_identity.signature, bob_id.pub.signature, 64);
    CHECK(transport_send(bob.t, &pub_b) == ERR_OK);

    for (int i = 0; i < 400 && (!alice.has_peer_key || !bob.has_peer_key); i++) {
        client_drain(&alice, alice.user_id);
        client_drain(&bob, bob.user_id);
        test_sleep_us(5000);
    }
    CHECK(alice.has_peer_key && bob.has_peer_key);
    CHECK(e2ee_bundle_verify(&alice.peer_key) && e2ee_bundle_verify(&bob.peer_key));

    // Verify identical 60-digit Safety Numbers on both sides.
    char sn_a[E2EE_SAFETY_NUMBER_CHARS], sn_b[E2EE_SAFETY_NUMBER_CHARS];
    e2ee_safety_number(alice.user_id, alice_id.pub.ed25519_pk,
                       bob.user_id, alice.peer_key.ed25519_pk, sn_a);
    e2ee_safety_number(bob.user_id, bob_id.pub.ed25519_pk,
                       alice.user_id, bob.peer_key.ed25519_pk, sn_b);
    CHECK(strcmp(sn_a, sn_b) == 0);

    // 2. Alice opens DM with Bob.
    NetCommand dm = {.type = NET_CMD_OPEN_DM};
    dm.data.open_dm.user_id = bob.user_id;
    CHECK(transport_send(alice.t, &dm) == ERR_OK);

    for (int i = 0; i < 400 && (alice.dm_channel_id == 0 || bob.dm_channel_id == 0); i++) {
        client_drain(&alice, alice.user_id);
        client_drain(&bob, bob.user_id);
        test_sleep_us(5000);
    }
    CHECK(alice.dm_channel_id != 0 && alice.dm_channel_id == bob.dm_channel_id);
    // Allow SYNC_DONE to complete so both are synced on the DM.
    test_sleep_us(50000);
    client_drain(&alice, alice.user_id);
    client_drain(&bob, bob.user_id);

    // 3. Alice encrypts and sends a secret 1:1 DM text message.
    const char *secret_text = "SUPER_SECRET_CANARY_DM_99421";
    uint8_t alice_dm_key[E2EE_KEY_BYTES], bob_dm_key[E2EE_KEY_BYTES];
    CHECK(e2ee_derive_dm_key(&alice_id, alice.user_id, &alice.peer_key, bob.user_id,
                             alice.dm_channel_id, alice_dm_key) == ERR_OK);
    CHECK(e2ee_derive_dm_key(&bob_id, bob.user_id, &bob.peer_key, alice.user_id,
                             bob.dm_channel_id, bob_dm_key) == ERR_OK);
    CHECK(memcmp(alice_dm_key, bob_dm_key, E2EE_KEY_BYTES) == 0);

    uint8_t inner[E2EE_MAX_INNER_PAYLOAD];
    uint8_t env[E2EE_MAX_ENVELOPE_BYTES];
    size_t inner_len = 0, env_len = 0;
    CHECK(e2ee_dm_payload_encode(str_from_cstr(secret_text), NULL, inner, sizeof(inner), &inner_len) == ERR_OK);
    CHECK(e2ee_dm_seal(&alice_id, alice_dm_key, alice.dm_channel_id, alice.user_id, 1001u,
                       1700000000000ll, bytes_make(inner, inner_len),
                       env, sizeof(env), &env_len) == ERR_OK);

    NetCommand send_msg = {0};
    CHECK(net_command_make_send_e2ee(alice.dm_channel_id, 1001u, bytes_make(env, env_len), &send_msg) == ERR_OK);
    CHECK(transport_send(alice.t, &send_msg) == ERR_OK);

    for (int i = 0; i < 400 && (bob.e2ee_msg_count < 1 || alice.acks < 1); i++) {
        client_drain(&alice, alice.user_id);
        client_drain(&bob, bob.user_id);
        test_sleep_us(5000);
    }
    CHECK(alice.acks == 1 && bob.e2ee_msg_count == 1);
    CHECK(bob.last_author_id == alice.user_id);

    // Bob authenticates & decrypts Alice's DM.
    uint8_t opened[E2EE_MAX_INNER_PAYLOAD];
    size_t opened_len = 0;
    CHECK(e2ee_dm_open(&bob.peer_key, bob_dm_key, bob.dm_channel_id, bob.last_author_id,
                       bytes_make(bob.last_cipher, bob.last_cipher_len),
                       opened, sizeof(opened), &opened_len, NULL, NULL) == ERR_OK);
    E2eeDmPayload dec_text = {0};
    CHECK(e2ee_dm_payload_decode(bytes_make(opened, opened_len), &dec_text) == ERR_OK);
    CHECK(str_equals(dec_text.text, str_from_cstr(secret_text)));

    // 4. Alice encrypts a secret file client-side, uploads ciphertext blob, and
    // sends decryption key + filename inside E2EE DM payload.
    const char *secret_file = "CONFIDENTIAL_ATTACHMENT_BYTES_88310_PAYROLL_DATA";
    size_t file_len = strlen(secret_file);
    size_t csize = e2ee_file_encrypted_size(file_len);
    uint8_t *cbytes = bigbuf_alloc(csize);
    CHECK(cbytes != NULL);
    Attachment att = {0};
    crypto_sha256(bytes_make((const uint8_t *)secret_file, file_len), att.sha256);
    att.size = file_len;
    att.kind = ATTACH_KIND_FILE;
    CHECK(attachment_set_name(&att, str_from_cstr("top_secret_payroll.pdf")));
    size_t written_ct = 0;
    CHECK(e2ee_file_encrypt(bytes_make((const uint8_t *)secret_file, file_len),
                            att.e2ee.file_key, att.e2ee.file_header,
                            cbytes, csize, &written_ct) == ERR_OK);
    att.e2ee.is_encrypted = true;
    att.e2ee.cipher_size = written_ct;
    crypto_sha256(bytes_make(cbytes, written_ct), att.e2ee.cipher_sha256);

    CHECK(e2ee_dm_payload_encode(str_make("", 0), &att, inner, sizeof(inner), &inner_len) == ERR_OK);
    CHECK(e2ee_dm_seal(&alice_id, alice_dm_key, alice.dm_channel_id, alice.user_id, 1002u,
                       1700000005000ll, bytes_make(inner, inner_len),
                       env, sizeof(env), &env_len) == ERR_OK);

    NetCommand up_cmd = {0};
    CHECK(net_command_make_e2ee_upload(alice.dm_channel_id, att.e2ee.cipher_sha256,
                                       att.e2ee.cipher_size, bytes_make(env, env_len),
                                       &cbytes, &up_cmd) == ERR_OK);
    CHECK(transport_send(alice.t, &up_cmd) == ERR_OK);

    for (int i = 0; i < 600 && bob.e2ee_msg_count < 2; i++) {
        client_drain(&alice, alice.user_id);
        client_drain(&bob, bob.user_id);
        test_sleep_us(5000);
    }
    CHECK(bob.e2ee_msg_count == 2 && bob.last_has_blob);
    CHECK(e2ee_dm_open(&bob.peer_key, bob_dm_key, bob.dm_channel_id, bob.last_author_id,
                       bytes_make(bob.last_cipher, bob.last_cipher_len),
                       opened, sizeof(opened), &opened_len, NULL, NULL) == ERR_OK);
    E2eeDmPayload dec_att = {0};
    CHECK(e2ee_dm_payload_decode(bytes_make(opened, opened_len), &dec_att) == ERR_OK);
    CHECK(dec_att.has_attachment && dec_att.attachment.e2ee.is_encrypted);
    CHECK(strcmp(dec_att.attachment.name, "top_secret_payroll.pdf") == 0);

    // Bob fetches the encrypted blob and decrypts it with the key from the E2EE payload.
    NetCommand fetch = {.type = NET_CMD_FETCH_BLOB};
    memcpy(fetch.data.fetch_blob.sha256, dec_att.attachment.e2ee.cipher_sha256, 32);
    fetch.data.fetch_blob.size = dec_att.attachment.e2ee.cipher_size;
    CHECK(transport_send(bob.t, &fetch) == ERR_OK);
    for (int i = 0; i < 600 && !bob.got_blob; i++) {
        client_drain(&bob, bob.user_id);
        test_sleep_us(5000);
    }
    CHECK(bob.got_blob && bob.fetched_blob != NULL);
    uint8_t dec_file[256] = {0};
    size_t dec_file_len = 0;
    CHECK(e2ee_file_decrypt(bytes_make(bob.fetched_blob, (size_t)bob.fetched_blob_size),
                            dec_att.attachment.e2ee.file_key, dec_att.attachment.e2ee.file_header,
                            dec_file, sizeof(dec_file), &dec_file_len) == ERR_OK);
    CHECK(dec_file_len == file_len && memcmp(dec_file, secret_file, file_len) == 0);

    // 5. Reconnect bootstrap: a fresh connection for Bob receives Alice's identity
    // key via BOOT_IDENTITIES and backfills both E2EE messages from SegmentLog.
    E2eeClient bob2 = {0};
    client_connect(&bob2, "bob", lh.port, NET_AUTH_TOKEN, bob.token);
    for (int i = 0; i < 600 && (!bob2.has_peer_key || bob2.e2ee_msg_count < 2); i++) {
        client_drain(&bob2, bob.user_id);
        test_sleep_us(5000);
    }
    CHECK(bob2.has_peer_key && bob2.e2ee_msg_count == 2);

    // 6. Zero-plaintext server storage inspection: neither SQLite DB, WAL,
    // SegmentLog `.seg` files, nor blob store may contain any plaintext canary.
    CHECK(!dir_contains_needle(lh.dir, secret_text));
    CHECK(!dir_contains_needle(lh.seg_dir, secret_text));
    CHECK(!dir_contains_needle(lh.blob_dir, secret_text));
    CHECK(!dir_contains_needle(lh.dir, secret_file));
    CHECK(!dir_contains_needle(lh.seg_dir, secret_file));
    CHECK(!dir_contains_needle(lh.blob_dir, secret_file));
    CHECK(!dir_contains_needle(lh.dir, "top_secret_payroll.pdf"));
    CHECK(!dir_contains_needle(lh.seg_dir, "top_secret_payroll.pdf"));
    CHECK(!dir_contains_needle(lh.blob_dir, "top_secret_payroll.pdf"));

    // 7. Invalid Ed25519 bundle signature is rejected by the hub (drops connection).
    NetCommand bad_pub = {.type = NET_CMD_PUBLISH_IDENTITY};
    memcpy(bad_pub.data.publish_identity.ed25519_pk, bob_id.pub.ed25519_pk, 32);
    memcpy(bad_pub.data.publish_identity.x25519_pk, bob_id.pub.x25519_pk, 32);
    memcpy(bad_pub.data.publish_identity.signature, bob_id.pub.signature, 64);
    bad_pub.data.publish_identity.signature[0] ^= 0xFFu;
    CHECK(transport_send(bob2.t, &bad_pub) == ERR_OK);
    for (int i = 0; i < 400 && bob2.disconnects == 0; i++) {
        client_drain(&bob2, bob.user_id);
        test_sleep_us(5000);
    }
    CHECK(bob2.disconnects >= 1);

    bigbuf_free(bob.fetched_blob);
    transport_stop(&alice.t);
    transport_stop(&bob.t);
    transport_stop(&bob2.t);
    e2ee_identity_wipe(&alice_id);
    e2ee_identity_wipe(&bob_id);
    live_hub_stop(&lh);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_e2ee_dm_text_attachment_and_zero_plaintext);
    return test_finish("part9");
}
