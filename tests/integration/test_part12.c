// Part 13 integration tests (protocol v12):
//   1. Two hubs speaking native TLS 1.3 under the pinned-identity handshake:
//      one on IPv4 127.0.0.1, one on IPv6 [::1]. Untrusted certificates and
//      plaintext clients are refused.
//   2. The admin listener: GET /healthz (JSON) and GET /metrics (Prometheus),
//      plus bounded handling of junk requests.
//   3. Invites: invite-only refusal, the bootstrap invite, a valid invite,
//      refusal after max uses and after revocation (operator tools while the
//      hub runs), and a live reload (SIGHUP path) closing registration.
//   4. --backup and --verify-backup through the clack_server binary, and a
//      tampered backup failing verification.
//   5. One client with two workspaces (an account on each hub): E2EE DMs on
//      both, independent unread counts, and no cross-workspace leakage: the
//      token, pinned hub key and E2EE keys of one workspace are useless on
//      the other, and neither hub stores any plaintext.

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "hub.h"
#include "net/transport.h"
#include "test_util.h"
#include "ui/workspace.h"

#define TEST_PASSWORD "part13-test-password"
#define WAIT_STEPS    800
#define WAIT_STEP_US  5000

// ===========================================================================
// Certificates (generated per run; never checked in)
// ===========================================================================

static bool write_self_signed(const char *cert_path, const char *key_path) {
    EVP_PKEY *pkey = NULL;
    EVP_PKEY_CTX *pctx = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
    if (pctx != NULL && EVP_PKEY_keygen_init(pctx) == 1 && EVP_PKEY_CTX_set_group_name(pctx, "P-256") == 1) {
        (void)EVP_PKEY_generate(pctx, &pkey);
    }
    EVP_PKEY_CTX_free(pctx);
    X509 *x = X509_new();
    bool is_ok = pkey != NULL && x != NULL;
    if (is_ok) {
        X509_set_version(x, 2);
        ASN1_INTEGER_set(X509_get_serialNumber(x), 1);
        X509_gmtime_adj(X509_getm_notBefore(x), -60);
        X509_gmtime_adj(X509_getm_notAfter(x), 3600);
        X509_set_pubkey(x, pkey);
        X509_NAME *name = X509_NAME_new();
        X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const unsigned char *)"localhost", -1, -1, 0);
        X509_set_subject_name(x, name);
        X509_set_issuer_name(x, name);
        X509_NAME_free(name);
        X509V3_CTX ctx;
        X509V3_set_ctx_nodb(&ctx);
        X509V3_set_ctx(&ctx, x, x, NULL, NULL, 0);
        const char *exts[][2] = {{"subjectAltName", "DNS:localhost,IP:127.0.0.1,IP:::1"},
                                 {"basicConstraints", "critical,CA:TRUE"}};
        for (size_t i = 0; i < 2 && is_ok; i++) {
            X509_EXTENSION *ext = X509V3_EXT_conf(NULL, &ctx, exts[i][0], exts[i][1]);
            is_ok = ext != NULL && X509_add_ext(x, ext, -1) == 1;
            X509_EXTENSION_free(ext);
        }
        is_ok = is_ok && X509_sign(x, pkey, EVP_sha256()) > 0;
    }
    FILE *cf = is_ok ? fopen(cert_path, "w") : NULL;
    FILE *kf = is_ok ? fopen(key_path, "w") : NULL;
    is_ok = cf != NULL && kf != NULL && PEM_write_X509(cf, x) == 1 &&
            PEM_write_PrivateKey(kf, pkey, NULL, NULL, 0, NULL, NULL) == 1;
    if (cf != NULL) {
        fclose(cf);
    }
    if (kf != NULL) {
        fclose(kf);
    }
    X509_free(x);
    EVP_PKEY_free(pkey);
    return is_ok;
}

// ===========================================================================
// Hubs
// ===========================================================================

typedef struct {
    Hub *hub;
    pthread_t thread;
    uint16_t port;
    uint16_t admin_port;
    char dir[64];
    char db_path[128];
    char seg_dir[128];
    char blob_dir[128];
} LiveHub;

static ProtoRegistration g_reload_registration = PROTO_REGISTRATION_OPEN;

// The hub's reload hook, as server/config.c provides it to clack_server.
static ErrCode test_reload(void *ctx, HubLiveSettings *out) {
    const HubLiveSettings *base = ctx;
    *out = *base;
    out->registration = g_reload_registration;
    return ERR_OK;
}

static void *hub_thread_fn(void *arg) {
    LiveHub *lh = arg;
    (void)hub_run(lh->hub);
    return NULL;
}

static bool live_hub_create(LiveHub *lh, const char *bind, ProtoRegistration mode, const char *cert,
                            const char *key, const char *name, HubLiveSettings *live_out) {
    memset(lh, 0, sizeof(*lh));
    snprintf(lh->dir, sizeof(lh->dir), "/tmp/clack-part13-XXXXXX");
    CHECK(mkdtemp(lh->dir) != NULL);
    snprintf(lh->db_path, sizeof(lh->db_path), "%s/server.db", lh->dir);
    snprintf(lh->seg_dir, sizeof(lh->seg_dir), "%s/segments", lh->dir);
    snprintf(lh->blob_dir, sizeof(lh->blob_dir), "%s/blobs", lh->dir);
    HubConfig cfg = {0};
    cfg.bind_host = bind;
    cfg.has_admin_listener = true;
    cfg.admin_port = 0;
    cfg.workspace_name = name;
    cfg.db_path = lh->db_path;
    cfg.blob_dir = lh->blob_dir;
    cfg.seg_dir = lh->seg_dir;
    cfg.password_cost = AUTH_COST_MIN;
    cfg.live.user_rate = (RateLimit){.burst = 200u, .per_second = 200u};
    cfg.live.register_rate = (RateLimit){.burst = 100u, .per_second = 100u};
    cfg.live.registration = mode;
    cfg.live.allow_member_invites = true;
    snprintf(cfg.live.tls_cert_path, sizeof(cfg.live.tls_cert_path), "%s", cert);
    snprintf(cfg.live.tls_key_path, sizeof(cfg.live.tls_key_path), "%s", key);
    *live_out = cfg.live;
    cfg.reload_fn = test_reload;
    cfg.reload_ctx = live_out;
    ErrCode err = hub_create(&cfg, &lh->hub);
    if (err != ERR_OK) {
        fprintf(stderr, "    hub on %s: %s\n", bind, err_str(err));
        return false;
    }
    lh->port = hub_port(lh->hub);
    lh->admin_port = hub_admin_port(lh->hub);
    return true;
}

static void live_hub_run(LiveHub *lh) {
    CHECK(pthread_create(&lh->thread, NULL, hub_thread_fn, lh) == 0);
}

static void rm_tree(const char *dir) {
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
        struct stat st;
        if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
            rm_tree(path);
        } else {
            unlink(path);
        }
    }
    closedir(d);
    rmdir(dir);
}

static void live_hub_stop(LiveHub *lh) {
    if (lh->hub == NULL) {
        return;
    }
    hub_request_stop(lh->hub);
    pthread_join(lh->thread, NULL);
    hub_destroy(&lh->hub);
    rm_tree(lh->dir);
}

// ===========================================================================
// Clients
// ===========================================================================

typedef struct {
    Transport *t;
    uint64_t user_id;
    uint8_t token[PROTO_TOKEN_BYTES];
    bool has_token;
    bool has_identity;
    uint8_t hub_identity[AUTH_IDENTITY_PUBLIC_BYTES];
    char hub_fingerprint[AUTH_FINGERPRINT_CHARS];
    bool has_info;
    char ws_name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];
    ProtoRegistration registration;
    uint32_t features;
    ErrCode last_error;
    uint32_t errors;
    uint32_t disconnects;
    ErrCode last_disconnect;
    uint64_t dm_channel_id;
    bool has_peer_key;
    E2eePublicBundle peer_key;
    uint32_t e2ee_received;  // The workspace's unread count in this test.
    uint8_t last_cipher[PROTO_MAX_E2EE_BYTES];
    size_t last_cipher_len;
    uint64_t last_author_id;
    uint32_t acks;
    bool got_invite;
    char invite_code[PROTO_INVITE_CODE_CHARS + 1];
} Client;

static void client_on_secured(Client *c, const NetEvent *evt) {
    c->has_identity = true;
    memcpy(c->hub_identity, evt->data.secured.identity, sizeof(c->hub_identity));
    memcpy(c->hub_fingerprint, evt->data.secured.fingerprint, sizeof(c->hub_fingerprint));
}

static void client_on_event(Client *c, NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_SECURED: client_on_secured(c, evt); break;
    case NET_EVT_WELCOME:
        c->user_id = evt->data.welcome.user_id;
        if (evt->data.welcome.has_new_token) {
            memcpy(c->token, evt->data.welcome.token, PROTO_TOKEN_BYTES);
            c->has_token = true;
        }
        break;
    case NET_EVT_WORKSPACE_INFO:
        c->has_info = true;
        memcpy(c->ws_name, evt->data.workspace_info.name, sizeof(c->ws_name));
        c->registration = evt->data.workspace_info.registration;
        c->features = evt->data.workspace_info.features;
        break;
    case NET_EVT_SERVER_ERROR:
        c->errors++;
        c->last_error = evt->data.server_error.code;
        break;
    case NET_EVT_DISCONNECTED:
        c->disconnects++;
        c->last_disconnect = evt->data.disconnected.reason;
        break;
    case NET_EVT_CHANNEL:
        if (evt->data.channel.is_dm) {
            c->dm_channel_id = evt->data.channel.channel_id;
            NetCommand sync = {.type = NET_CMD_SYNC};  // Live delivery follows a sync.
            sync.data.sync.channel_id = c->dm_channel_id;
            CHECK(transport_send(c->t, &sync) == ERR_OK);
        }
        break;
    case NET_EVT_IDENTITY_KEY:
        if (evt->data.identity_key.user_id != c->user_id) {
            memcpy(c->peer_key.ed25519_pk, evt->data.identity_key.ed25519_pk, 32);
            memcpy(c->peer_key.x25519_pk, evt->data.identity_key.x25519_pk, 32);
            memcpy(c->peer_key.signature, evt->data.identity_key.signature, 64);
            c->has_peer_key = true;
        }
        break;
    case NET_EVT_E2EE_MESSAGE:
        c->e2ee_received++;
        c->last_author_id = evt->data.e2ee_message.author_id;
        c->last_cipher_len = evt->data.e2ee_message.ciphertext_len;
        memcpy(c->last_cipher, evt->data.e2ee_message.ciphertext, c->last_cipher_len);
        break;
    case NET_EVT_MESSAGE_ACK: c->acks++; break;
    case NET_EVT_INVITE_LINK:
        if (evt->data.invite_link.has_code) {
            c->got_invite = true;
            memcpy(c->invite_code, evt->data.invite_link.code, PROTO_INVITE_CODE_CHARS);
        }
        break;
    default: break;
    }
}

static void client_drain(Client *c) {
    if (c->t == NULL) {
        return;
    }
    NetEvent evt = {0};
    while (transport_poll_event(c->t, &evt)) {
        client_on_event(c, &evt);
        net_event_release(&evt);
    }
}

typedef struct {
    const char *host;
    uint16_t port;
    bool use_tls;
    const char *ca_file;
    NetAuthMethod method;
    const char *invite;        // NULL = none.
    const uint8_t *token;      // NET_AUTH_TOKEN.
    const uint8_t *pinned;     // NULL = trust on first use.
} Dial;

static void client_connect(Client *c, const char *name, const Dial *d) {
    memset(c, 0, sizeof(*c));
    NetCredentials creds = {0};
    snprintf(creds.user_name, sizeof(creds.user_name), "%s", name);
    creds.method = d->method;
    if (d->method == NET_AUTH_TOKEN) {
        memcpy(creds.token, d->token, PROTO_TOKEN_BYTES);
    } else {
        snprintf(creds.password, sizeof(creds.password), "%s", TEST_PASSWORD);
        creds.password_len = strlen(TEST_PASSWORD);
    }
    if (d->invite != NULL) {
        creds.has_invite = true;
        memcpy(creds.invite_code, d->invite, PROTO_INVITE_CODE_CHARS);
    }
    if (d->pinned != NULL) {
        creds.has_pinned_identity = true;
        memcpy(creds.pinned_identity, d->pinned, AUTH_IDENTITY_PUBLIC_BYTES);
    }
    CHECK(transport_start(&creds, NULL, NULL, &c->t) == ERR_OK);
    net_credentials_wipe(&creds);
    NetCommand conn = {.type = NET_CMD_CONNECT};
    snprintf(conn.data.connect.host, sizeof(conn.data.connect.host), "%s", d->host);
    conn.data.connect.port = d->port;
    conn.data.connect.use_tls = d->use_tls;
    if (d->ca_file != NULL) {
        snprintf(conn.data.connect.tls_ca_file, sizeof(conn.data.connect.tls_ca_file), "%s", d->ca_file);
    }
    CHECK(transport_send(c->t, &conn) == ERR_OK);
}

typedef bool (*ClientCond)(const Client *c);

static bool wait_for(Client *c, ClientCond cond) {
    for (int i = 0; i < WAIT_STEPS; i++) {
        client_drain(c);
        if (cond(c)) {
            return true;
        }
        test_sleep_us(WAIT_STEP_US);
    }
    return false;
}

static bool is_welcomed(const Client *c) { return c->user_id != 0; }
static bool is_refused(const Client *c) { return c->errors > 0 || c->disconnects > 0; }
static bool has_dropped(const Client *c) { return c->disconnects > 0; }

// Registers `name`; returns the error the hub answered with (ERR_OK = in).
static ErrCode register_user(Client *c, const char *name, const Dial *base, const char *invite) {
    Dial d = *base;
    d.method = NET_AUTH_REGISTER;
    d.invite = invite;
    client_connect(c, name, &d);
    bool is_done = false;
    for (int i = 0; i < WAIT_STEPS && !is_done; i++) {
        client_drain(c);
        is_done = c->user_id != 0 || c->errors > 0;
        test_sleep_us(WAIT_STEP_US);
    }
    if (c->user_id != 0) {
        return ERR_OK;
    }
    return (c->errors > 0) ? c->last_error : ERR_TIMEOUT;
}

static void client_stop(Client *c) {
    transport_stop(&c->t);
}

// ===========================================================================
// Admin HTTP
// ===========================================================================

static size_t http_request(uint16_t port, const char *request, char *out, size_t cap) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    size_t used = 0;
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
        size_t len = strlen(request);
        CHECK(send(fd, request, len, 0) == (ssize_t)len);
        for (;;) {
            ssize_t n = recv(fd, out + used, cap - 1u - used, 0);
            if (n <= 0) {
                break;
            }
            used += (size_t)n;
        }
    }
    out[used] = '\0';
    close(fd);
    return used;
}

static void test_admin_endpoints(const LiveHub *lh) {
    static char resp[32768];
    CHECK(lh->admin_port != 0);
    http_request(lh->admin_port, "GET /healthz HTTP/1.1\r\nHost: x\r\n\r\n", resp, sizeof(resp));
    CHECK(strncmp(resp, "HTTP/1.1 200", 12) == 0);
    CHECK(strstr(resp, "application/json") != NULL && strstr(resp, "\"status\":\"ok\"") != NULL);
    http_request(lh->admin_port, "GET /metrics HTTP/1.1\r\nHost: x\r\n\r\n", resp, sizeof(resp));
    CHECK(strncmp(resp, "HTTP/1.1 200", 12) == 0);
    const char *expected[] = {"clack_connections_active ", "clack_fanout_latency_seconds_bucket{le=",
                              "clack_segment_bytes ",      "clack_blob_bytes ",
                              "clack_messages_total ",     "clack_tls_enabled 1"};
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        CHECK(strstr(resp, expected[i]) != NULL);
    }
    http_request(lh->admin_port, "GET /secret HTTP/1.1\r\n\r\n", resp, sizeof(resp));
    CHECK(strncmp(resp, "HTTP/1.1 404", 12) == 0);
    http_request(lh->admin_port, "POST /metrics HTTP/1.1\r\n\r\n", resp, sizeof(resp));
    CHECK(strncmp(resp, "HTTP/1.1 405", 12) == 0);
    // An oversized header block is cut off, not buffered.
    static char big[8192];
    memset(big, 'a', sizeof(big) - 1);
    memcpy(big, "GET /healthz HTTP/1.1\r\nX: ", 26);
    big[sizeof(big) - 1] = '\0';
    http_request(lh->admin_port, big, resp, sizeof(resp));
    CHECK(strncmp(resp, "HTTP/1.1 431", 12) == 0 || resp[0] == '\0');
}

static bool metrics_contain(const LiveHub *lh, const char *needle) {
    static char resp[32768];
    for (int i = 0; i < 100; i++) {
        http_request(lh->admin_port, "GET /metrics HTTP/1.1\r\n\r\n", resp, sizeof(resp));
        if (strstr(resp, needle) != NULL) {
            return true;
        }
        test_sleep_us(20000);
    }
    return false;
}

// ===========================================================================
// E2EE DM between two clients of one workspace
// ===========================================================================

static bool both_have_dm(const Client *c) { return c->dm_channel_id != 0 && c->has_peer_key; }

static void publish_identity(Client *c, const E2eeIdentity *id) {
    NetCommand pub = {.type = NET_CMD_PUBLISH_IDENTITY};
    memcpy(pub.data.publish_identity.ed25519_pk, id->pub.ed25519_pk, 32);
    memcpy(pub.data.publish_identity.x25519_pk, id->pub.x25519_pk, 32);
    memcpy(pub.data.publish_identity.signature, id->pub.signature, 64);
    CHECK(transport_send(c->t, &pub) == ERR_OK);
}

// `from` sends `count` sealed DMs to `to`; `to` decrypts the last one.
static void e2ee_exchange(Client *from, const E2eeIdentity *from_id, Client *to, const E2eeIdentity *to_id,
                          const char *secret, uint32_t count) {
    publish_identity(from, from_id);
    publish_identity(to, to_id);
    NetCommand dm = {.type = NET_CMD_OPEN_DM};
    dm.data.open_dm.user_id = to->user_id;
    CHECK(transport_send(from->t, &dm) == ERR_OK);
    CHECK(wait_for(from, both_have_dm) && wait_for(to, both_have_dm));
    CHECK(from->dm_channel_id == to->dm_channel_id);
    for (int i = 0; i < 10; i++) {  // Let both syncs of the new DM finish.
        client_drain(from);
        client_drain(to);
        test_sleep_us(WAIT_STEP_US);
    }
    uint8_t key[E2EE_KEY_BYTES];
    CHECK(e2ee_derive_dm_key(from_id, from->user_id, &from->peer_key, to->user_id, from->dm_channel_id, key) ==
          ERR_OK);
    for (uint32_t i = 0; i < count; i++) {
        uint8_t inner[E2EE_MAX_INNER_PAYLOAD];
        uint8_t env[E2EE_MAX_ENVELOPE_BYTES];
        size_t inner_len = 0;
        size_t env_len = 0;
        CHECK(e2ee_dm_payload_encode(str_from_cstr(secret), NULL, inner, sizeof(inner), &inner_len) == ERR_OK);
        CHECK(e2ee_dm_seal(from_id, key, from->dm_channel_id, from->user_id, 5000u + i, 1700000000000ll,
                           bytes_make(inner, inner_len), env, sizeof(env), &env_len) == ERR_OK);
        NetCommand send = {0};
        CHECK(net_command_make_send_e2ee(from->dm_channel_id, 5000u + i, bytes_make(env, env_len), &send) ==
              ERR_OK);
        CHECK(transport_send(from->t, &send) == ERR_OK);
    }
    for (int i = 0; i < WAIT_STEPS && to->e2ee_received < count; i++) {
        client_drain(from);
        client_drain(to);
        test_sleep_us(WAIT_STEP_US);
    }
    CHECK(to->e2ee_received == count);
    uint8_t to_key[E2EE_KEY_BYTES];
    CHECK(e2ee_derive_dm_key(to_id, to->user_id, &to->peer_key, from->user_id, to->dm_channel_id, to_key) ==
          ERR_OK);
    uint8_t opened[E2EE_MAX_INNER_PAYLOAD];
    size_t opened_len = 0;
    CHECK(e2ee_dm_open(&to->peer_key, to_key, to->dm_channel_id, to->last_author_id,
                       bytes_make(to->last_cipher, to->last_cipher_len), opened, sizeof(opened), &opened_len,
                       NULL, NULL) == ERR_OK);
    E2eeDmPayload payload = {0};
    CHECK(e2ee_dm_payload_decode(bytes_make(opened, opened_len), &payload) == ERR_OK);
    CHECK(str_equals(payload.text, str_from_cstr(secret)));
    crypto_wipe(key, sizeof(key));
    crypto_wipe(to_key, sizeof(to_key));
}

static bool file_has(const char *path, const char *needle) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    static char buf[4 << 20];
    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    size_t len = strlen(needle);
    for (size_t i = 0; i + len <= n; i++) {
        if (memcmp(buf + i, needle, len) == 0) {
            return true;
        }
    }
    return false;
}

static bool tree_has(const char *dir, const char *needle) {
    DIR *d = opendir(dir);
    if (d == NULL) {
        return false;
    }
    bool found = false;
    struct dirent *ent = NULL;
    char path[512];
    while (!found && (ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
        struct stat st;
        if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
            found = tree_has(path, needle);
        } else {
            found = file_has(path, needle);
        }
    }
    closedir(d);
    return found;
}

// ===========================================================================
// Backup through the binary
// ===========================================================================

static int run_server(char *const argv[]) {
    pid_t pid = fork();
    if (pid == 0) {
        int devnull = open("/dev/null", 0);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
        }
        execv(CLACK_SERVER_BIN, argv);
        _exit(127);
    }
    int status = 0;
    if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status)) {
        return -1;
    }
    return WEXITSTATUS(status);
}

static void test_backup(const LiveHub *lh) {
    char out[160];
    snprintf(out, sizeof(out), "%s-backup", lh->dir);
    char *backup[] = {"clack_server", "--db", (char *)lh->db_path, "--blob-dir", (char *)lh->blob_dir,
                      "--seg-dir", (char *)lh->seg_dir, "--backup", out, NULL};
    CHECK(run_server(backup) == 0);  // While the hub runs.
    char *verify[] = {"clack_server", "--verify-backup", out, NULL};
    CHECK(run_server(verify) == 0);
    HubBackupReport report = {0};
    CHECK(hub_verify_backup(out, &report) == ERR_OK);
    CHECK(report.db_bytes > 0 && report.segment_files > 0);
    // Refuses to write into a non-empty directory.
    CHECK(run_server(backup) != 0);
    // Tampering with any file fails verification.
    DIR *d = NULL;
    char seg_dir[200];
    snprintf(seg_dir, sizeof(seg_dir), "%s/segments", out);
    d = opendir(seg_dir);
    struct dirent *ent = NULL;
    char victim[400] = {0};
    while (d != NULL && (ent = readdir(d)) != NULL) {
        if (ent->d_name[0] != '.') {
            int written = snprintf(victim, sizeof(victim), "%s/%s", seg_dir, ent->d_name);
            CHECK(written > 0 && (size_t)written < sizeof(victim));
        }
    }
    if (d != NULL) {
        closedir(d);
    }
    FILE *f = fopen(victim, "r+b");
    CHECK(f != NULL);
    if (f != NULL) {
        fputc('X', f);
        fclose(f);
    }
    CHECK(run_server(verify) != 0);
    CHECK(hub_verify_backup(out, &report) != ERR_OK);
    rm_tree(out);
}

// ===========================================================================
// The scenario
// ===========================================================================

static bool is_ipv6_loopback_available(void) {
    int fd = socket(AF_INET6, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }
    struct sockaddr_in6 addr = {0};
    addr.sin6_family = AF_INET6;
    addr.sin6_addr = in6addr_loopback;
    bool is_ok = bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0;
    close(fd);
    return is_ok;
}

static void test_tls_refusals(const Dial *good) {
    // A plaintext client against a TLS hub: never gets in.
    Client plain = {0};
    Dial d = *good;
    d.method = NET_AUTH_LOGIN;
    d.use_tls = false;
    client_connect(&plain, "nobody", &d);
    CHECK(wait_for(&plain, has_dropped) && plain.user_id == 0 && !plain.has_identity);
    client_stop(&plain);
    // A TLS client that does not trust this certificate (system roots only).
    Client untrusted = {0};
    d.use_tls = true;
    d.ca_file = NULL;
    client_connect(&untrusted, "nobody", &d);
    CHECK(wait_for(&untrusted, is_refused) && untrusted.user_id == 0 && !untrusted.has_identity);
    client_stop(&untrusted);
}

static void test_invites(LiveHub *a, const Dial *dial_a, char bootstrap[PROTO_INVITE_CODE_CHARS + 1]) {
    // No invite on an invite-only hub: refused, and told why.
    Client c = {0};
    CHECK(register_user(&c, "mallory", dial_a, NULL) == ERR_INVALID_INVITE);
    CHECK(c.has_info && c.registration == PROTO_REGISTRATION_INVITE_ONLY);
    CHECK(strcmp(c.ws_name, "Acme Corp") == 0);
    client_stop(&c);
    // A made-up code.
    CHECK(register_user(&c, "mallory", dial_a, "ABCDEFGHJKMNPQRSTVWX") == ERR_INVALID_INVITE);
    client_stop(&c);
    // The bootstrap invite works once.
    CHECK(register_user(&c, "alice", dial_a, bootstrap) == ERR_OK);
    client_stop(&c);
    CHECK(register_user(&c, "mallory", dial_a, bootstrap) == ERR_INVALID_INVITE);
    client_stop(&c);
    // An operator invite with two uses, created while the hub runs.
    char code[PROTO_INVITE_CODE_CHARS + 1];
    uint64_t id = 0;
    CHECK(hub_create_invite(a->db_path, 86400000ull, 2, code, &id) == ERR_OK);
    CHECK(register_user(&c, "bob", dial_a, code) == ERR_OK);
    client_stop(&c);
    CHECK(register_user(&c, "carol", dial_a, code) == ERR_OK);
    client_stop(&c);
    CHECK(register_user(&c, "dave", dial_a, code) == ERR_INVALID_INVITE);  // Used up.
    client_stop(&c);
    // A revoked invite.
    CHECK(hub_create_invite(a->db_path, 0, 0, code, &id) == ERR_OK);
    CHECK(hub_revoke_invite(a->db_path, str_make(code, PROTO_INVITE_CODE_CHARS)) == ERR_OK);
    CHECK(register_user(&c, "erin", dial_a, code) == ERR_INVALID_INVITE);
    client_stop(&c);
    CHECK(metrics_contain(a, "clack_invites_redeemed_total 3"));
}

static void test_member_invite_and_reload(LiveHub *a, const Dial *dial_a, const Client *bob_session) {
    // bob creates an invite link in-app; frank joins with it.
    Client bob = {0};
    Dial d = *dial_a;
    d.method = NET_AUTH_TOKEN;
    d.token = bob_session->token;
    client_connect(&bob, "bob", &d);
    CHECK(wait_for(&bob, is_welcomed) && (bob.features & (uint32_t)PROTO_FEATURE_INVITES) != 0);
    CHECK((bob.features & (uint32_t)PROTO_FEATURE_TLS) != 0);
    NetCommand create = {.type = NET_CMD_INVITE_LINK_CREATE};
    create.data.invite_link_create.expires_in_ms = 7ull * 86400000ull;
    create.data.invite_link_create.max_uses = 1;
    CHECK(transport_send(bob.t, &create) == ERR_OK);
    bool has_code = false;
    for (int i = 0; i < WAIT_STEPS && !has_code; i++) {
        client_drain(&bob);
        has_code = bob.got_invite;
        test_sleep_us(WAIT_STEP_US);
    }
    CHECK(has_code);
    Client frank = {0};
    CHECK(register_user(&frank, "frank", dial_a, bob.invite_code) == ERR_OK);
    client_stop(&frank);
    // SIGHUP path: registration closes without a restart.
    g_reload_registration = PROTO_REGISTRATION_CLOSED;
    hub_request_reload(a->hub);
    CHECK(metrics_contain(a, "clack_config_reloads_total 1"));
    Client late = {0};
    CHECK(register_user(&late, "grace", dial_a, NULL) == ERR_REGISTRATION_CLOSED);
    client_stop(&late);
    client_stop(&bob);
}

typedef struct {
    Client alice;
    Client peer;
    E2eeIdentity alice_id;  // One per workspace: never shared.
    E2eeIdentity peer_id;
} WorkspaceSide;

static void sign_in(Client *c, const char *name, const Dial *base) {
    Dial d = *base;
    d.method = NET_AUTH_LOGIN;
    client_connect(c, name, &d);
    CHECK(wait_for(c, is_welcomed));
}

static void test_dual_workspace(LiveHub *a, const Dial *dial_a, LiveHub *b, const Dial *dial_b) {
    WorkspaceSide wa = {0};
    WorkspaceSide wb = {0};
    // Workspace A (IPv4, invite-only): alice & bob exist already.
    sign_in(&wa.alice, "alice", dial_a);
    sign_in(&wa.peer, "bob", dial_a);
    // Workspace B (IPv6, open): the same person, a separate account.
    CHECK(register_user(&wb.alice, "alice", dial_b, NULL) == ERR_OK);
    CHECK(register_user(&wb.peer, "zoe", dial_b, NULL) == ERR_OK);
    CHECK(wb.alice.has_info && strcmp(wb.alice.ws_name, "Side Project") == 0);
    CHECK(e2ee_identity_generate(&wa.alice_id) == ERR_OK && e2ee_identity_generate(&wa.peer_id) == ERR_OK);
    CHECK(e2ee_identity_generate(&wb.alice_id) == ERR_OK && e2ee_identity_generate(&wb.peer_id) == ERR_OK);
    CHECK(memcmp(wa.alice_id.pub.ed25519_pk, wb.alice_id.pub.ed25519_pk, 32) != 0);

    e2ee_exchange(&wa.peer, &wa.peer_id, &wa.alice, &wa.alice_id, "CANARY_WORKSPACE_A_77120", 1);
    e2ee_exchange(&wb.peer, &wb.peer_id, &wb.alice, &wb.alice_id, "CANARY_WORKSPACE_B_99431", 2);
    // Independent unread counts: each workspace saw only its own messages.
    client_drain(&wa.alice);
    client_drain(&wb.alice);
    CHECK(wa.alice.e2ee_received == 1 && wb.alice.e2ee_received == 2);

    // Distinct hub identities: one (identity, user) pair per workspace entry.
    char hex_a[WORKSPACE_IDENTITY_HEX + 1];
    char hex_b[WORKSPACE_IDENTITY_HEX + 1];
    CHECK(workspace_identity_from_fingerprint(wa.alice.hub_fingerprint, hex_a));
    CHECK(workspace_identity_from_fingerprint(wb.alice.hub_fingerprint, hex_b));
    CHECK(strcmp(hex_a, hex_b) != 0);
    WorkspaceList list = {0};
    WorkspaceEntry ea = {.port = dial_a->port, .use_tls = true, .user_id = wa.alice.user_id};
    WorkspaceEntry eb = {.port = dial_b->port, .use_tls = true, .user_id = wb.alice.user_id};
    snprintf(ea.user_name, sizeof(ea.user_name), "alice");
    snprintf(eb.user_name, sizeof(eb.user_name), "alice");
    snprintf(ea.host, sizeof(ea.host), "%s", dial_a->host);
    snprintf(eb.host, sizeof(eb.host), "%s", dial_b->host);
    memcpy(ea.identity_hex, hex_a, sizeof(hex_a));
    memcpy(eb.identity_hex, hex_b, sizeof(hex_b));
    CHECK(workspace_list_upsert(&list, &ea, NULL) == ERR_OK && workspace_list_upsert(&list, &eb, NULL) == ERR_OK);
    char text[WORKSPACE_FILE_MAX_BYTES];
    size_t len = 0;
    CHECK(workspace_list_format(&list, text, sizeof(text), &len) == ERR_OK);
    CHECK(strstr(text, TEST_PASSWORD) == NULL);  // No credential in the saved list.

    // No leakage: A's session token is refused by B...
    Client cross = {0};
    Dial d = *dial_b;
    d.method = NET_AUTH_TOKEN;
    d.token = wa.alice.token;
    client_connect(&cross, "alice", &d);
    CHECK(wait_for(&cross, is_refused) && cross.user_id == 0);
    client_stop(&cross);
    // ...and B's hub key is not A's: a client pinned to A never talks to B.
    d = *dial_b;
    d.method = NET_AUTH_TOKEN;
    d.token = wb.alice.token;
    d.pinned = wa.alice.hub_identity;
    client_connect(&cross, "alice", &d);
    CHECK(wait_for(&cross, has_dropped) && cross.user_id == 0 && cross.last_disconnect == ERR_IDENTITY_CHANGED);
    client_stop(&cross);
    // A's DM key cannot open B's ciphertext.
    uint8_t wrong_key[E2EE_KEY_BYTES];
    CHECK(e2ee_derive_dm_key(&wa.alice_id, wa.alice.user_id, &wa.alice.peer_key, wa.peer.user_id,
                             wa.alice.dm_channel_id, wrong_key) == ERR_OK);
    uint8_t opened[E2EE_MAX_INNER_PAYLOAD];
    size_t opened_len = 0;
    CHECK(e2ee_dm_open(&wb.alice.peer_key, wrong_key, wb.alice.dm_channel_id, wb.alice.last_author_id,
                       bytes_make(wb.alice.last_cipher, wb.alice.last_cipher_len), opened, sizeof(opened),
                       &opened_len, NULL, NULL) != ERR_OK);
    crypto_wipe(wrong_key, sizeof(wrong_key));

    // Zero knowledge on both hubs, and no message of one on the other.
    CHECK(!tree_has(a->dir, "CANARY_WORKSPACE_A_77120") && !tree_has(b->dir, "CANARY_WORKSPACE_B_99431"));
    CHECK(!tree_has(a->dir, "CANARY_WORKSPACE_B_99431") && !tree_has(b->dir, "CANARY_WORKSPACE_A_77120"));

    WorkspaceSide *sides[] = {&wa, &wb};
    for (size_t i = 0; i < 2; i++) {
        client_stop(&sides[i]->alice);
        client_stop(&sides[i]->peer);
        e2ee_identity_wipe(&sides[i]->alice_id);
        e2ee_identity_wipe(&sides[i]->peer_id);
    }
}

static void test_part13(void) {
    char cert_dir[] = "/tmp/clack-part13-tls-XXXXXX";
    CHECK(mkdtemp(cert_dir) != NULL);
    char cert[96];
    char key[96];
    snprintf(cert, sizeof(cert), "%s/cert.pem", cert_dir);
    snprintf(key, sizeof(key), "%s/key.pem", cert_dir);
    CHECK(write_self_signed(cert, key));

    LiveHub a = {0};
    LiveHub b = {0};
    HubLiveSettings live_a = {0};
    HubLiveSettings live_b = {0};
    CHECK(live_hub_create(&a, "127.0.0.1", PROTO_REGISTRATION_INVITE_ONLY, cert, key, "Acme Corp", &live_a));
    bool has_v6 = is_ipv6_loopback_available();
    if (!has_v6) {
        fprintf(stderr, "    (no IPv6 loopback here: the second hub uses 127.0.0.1)\n");
    }
    CHECK(live_hub_create(&b, has_v6 ? "::1" : "127.0.0.1", PROTO_REGISTRATION_OPEN, cert, key, "Side Project",
                          &live_b));
    if (a.hub == NULL || b.hub == NULL) {
        return;
    }
    CHECK(hub_uses_tls(a.hub) && hub_uses_tls(b.hub));
    // First start of an invite-only hub with no accounts: one bootstrap code, once.
    char bootstrap[PROTO_INVITE_CODE_CHARS + 1];
    char again[PROTO_INVITE_CODE_CHARS + 1];
    bool is_created = false;
    CHECK(hub_bootstrap_invite(a.hub, bootstrap, &is_created) == ERR_OK && is_created);
    CHECK(hub_bootstrap_invite(a.hub, again, &is_created) == ERR_OK && !is_created);
    CHECK(hub_bootstrap_invite(b.hub, again, &is_created) == ERR_OK && !is_created);  // Open hub: none.
    live_hub_run(&a);
    live_hub_run(&b);

    Dial dial_a = {.host = "127.0.0.1", .port = a.port, .use_tls = true, .ca_file = cert};
    Dial dial_b = {.host = has_v6 ? "::1" : "127.0.0.1", .port = b.port, .use_tls = true, .ca_file = cert};

    test_admin_endpoints(&a);
    test_tls_refusals(&dial_a);
    CHECK(metrics_contain(&a, "clack_tls_handshake_failures_total "));
    test_invites(&a, &dial_a, bootstrap);
    Client bob_session = {0};
    sign_in(&bob_session, "bob", &dial_a);
    client_stop(&bob_session);
    test_dual_workspace(&a, &dial_a, &b, &dial_b);
    test_member_invite_and_reload(&a, &dial_a, &bob_session);
    test_backup(&a);

    live_hub_stop(&a);
    live_hub_stop(&b);
    rm_tree(cert_dir);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    log_set_level(LOG_LEVEL_WARN);
    RUN_TEST(test_part13);
    return test_finish("part12");
}
