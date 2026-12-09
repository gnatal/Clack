// Part 8 Integration, Load/Concurrency, Crash Recovery & Quota Tests:
//   1. TCP_NODELAY verified on client and server sockets.
//   2. Per-user byte quota enforced BEFORE disk append (messages + blobs) and
//      preserved across server restarts via boot segment scan.
//   3. Real SIGKILL crash recovery mid-burst on the clack_server binary with
//      CRC32 tail-corruption truncation and 100% history preservation.
//   4. 250 concurrent encrypted clients across 20 active channels measuring
//      end-to-end fan-out latency (target: p99 < 5 ms) and deterministic order.

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "crypto/crypto.h"
#include "hub.h"
#include "net/link.h"
#include "net/protocol.h"
#include "test_util.h"

#define TEST_PASSWORD     "part8-test-password"
#define LOAD_CLIENTS      250u
#define LOAD_CHANNELS     20u
#define LOAD_ROUNDS       20u
#define CHANNELS_PER_USER 2u

// ===========================================================================
// Utilities
// ===========================================================================

static int64_t now_ns(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

static void sleep_ms(long ms) {
    struct timespec ts = {.tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

static void raise_nofile_limit(void) {
    struct rlimit rl = {0};
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur < 4096u) {
        rlim_t target = 4096u;
        if (rl.rlim_max != RLIM_INFINITY && target > rl.rlim_max) {
            target = rl.rlim_max;
        }
        rl.rlim_cur = target;
        (void)setrlimit(RLIMIT_NOFILE, &rl);
    }
}

static bool make_temp_dir(char out[256], const char *tag) {
    const char *tmp = getenv("TMPDIR");
    int n = snprintf(out, 256, "%s/clack-p8-%s-XXXXXX",
                     (tmp != NULL && tmp[0] != '\0') ? tmp : "/tmp", tag);
    return n > 0 && (size_t)n < 256 && mkdtemp(out) != NULL;
}

static void remove_temp_dir(const char *dir) {
    char cmd[320];
    int n = snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    if (n > 0 && (size_t)n < sizeof(cmd) && strstr(dir, "clack-p8-") != NULL) {
        int ignored = system(cmd);
        (void)ignored;
    }
}

static uint64_t dir_total_bytes(const char *dir_path) {
    DIR *dir = opendir(dir_path);
    if (dir == NULL) {
        return 0u;
    }
    uint64_t total = 0;
    struct dirent *ent = NULL;
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        char full[512];
        int n = snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
        struct stat st = {0};
        if (n > 0 && (size_t)n < sizeof(full) && stat(full, &st) == 0 && S_ISREG(st.st_mode) &&
            st.st_size > 0) {
            total += (uint64_t)st.st_size;
        }
    }
    closedir(dir);
    return total;
}

static uint16_t pick_free_port(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return 0;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    socklen_t len = sizeof(addr);
    uint16_t port = 0;
    if (bind(fd, (struct sockaddr *)&addr, len) == 0 &&
        getsockname(fd, (struct sockaddr *)&addr, &len) == 0) {
        port = ntohs(addr.sin_port);
    }
    close(fd);
    return port;
}

// Connects a non-blocking TCP socket to 127.0.0.1:port with TCP_NODELAY.
static int dial_loopback_nonblocking(uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    if (link_configure_socket(fd) != ERR_OK) {
        close(fd);
        return -1;
    }
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 && errno != EINPROGRESS) {
        close(fd);
        return -1;
    }
    return fd;
}

// Blocking connect helper (then configured non-blocking + TCP_NODELAY) for simple tests.
static int dial_loopback_blocking(uint16_t port, int timeout_ms) {
    int fd = dial_loopback_nonblocking(port);
    if (fd < 0) {
        return -1;
    }
    struct pollfd pfd = {.fd = fd, .events = POLLOUT};
    int rc = poll(&pfd, 1, timeout_ms);
    if (rc <= 0) {
        close(fd);
        return -1;
    }
    int so_err = 0;
    socklen_t so_len = sizeof(so_err);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &so_len) < 0 || so_err != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

// ===========================================================================
// In-process Hub runner
// ===========================================================================

typedef struct {
    Hub *hub;
    pthread_t thread;
    uint16_t port;
    char root_dir[256];
    char db_path[320];
    char blob_dir[320];
    char seg_dir[320];
} HubRunner;

static void *hub_thread_entry(void *arg) {
    hub_run(arg);
    return NULL;
}

static bool runner_init_dirs(HubRunner *r, const char *tag) {
    if (!make_temp_dir(r->root_dir, tag)) {
        return false;
    }
    snprintf(r->db_path, sizeof(r->db_path), "%s/hub.db", r->root_dir);
    snprintf(r->blob_dir, sizeof(r->blob_dir), "%s/blobs", r->root_dir);
    snprintf(r->seg_dir, sizeof(r->seg_dir), "%s/segments", r->root_dir);
    return true;
}

static bool runner_start(HubRunner *r, uint64_t user_byte_quota, uint64_t max_seg_bytes) {
    HubConfig cfg = {0};
    cfg.port = 0;
    cfg.is_loopback_only = true;
    cfg.db_path = r->db_path;
    cfg.blob_dir = r->blob_dir;
    cfg.seg_dir = r->seg_dir;
    cfg.max_segment_bytes = max_seg_bytes;
    cfg.user_byte_quota = user_byte_quota;
    cfg.live.user_rate = (RateLimit){.burst = 100000u, .per_second = 100000u};
    cfg.live.register_rate = (RateLimit){.burst = 10000u, .per_second = 10000u};
    cfg.password_cost = AUTH_COST_MIN;
    if (hub_create(&cfg, &r->hub) != ERR_OK) {
        return false;
    }
    r->port = hub_port(r->hub);
    return pthread_create(&r->thread, NULL, hub_thread_entry, r->hub) == 0;
}

static void runner_stop(HubRunner *r) {
    if (r->hub != NULL) {
        hub_request_stop(r->hub);
        pthread_join(r->thread, NULL);
        hub_destroy(&r->hub);
    }
}

// ===========================================================================
// Lightweight single-link client helper (for quota, nodelay, SIGKILL tests)
// ===========================================================================

typedef struct {
    Link *link;
    char name[PROTO_MAX_NAME_BYTES + 1];
    ProtoAuthPurpose purpose;
    ProtoAuthMethod auth_method;
    uint8_t token[PROTO_TOKEN_BYTES];
    bool has_token;
    bool is_secured;
    bool is_welcomed;
    bool is_closed;
    uint64_t user_id;
    uint64_t general_id;
    bool general_synced;
    uint32_t error_count;
    ProtoError last_error;
    uint32_t blob_error_count;
    ProtoError last_blob_error;
    // Track ACKed & synced messages (for SIGKILL test).
    uint64_t acked_ids[512];
    uint64_t acked_nonces[512];
    size_t acked_count;
    uint64_t synced_ids[512];
    char synced_texts[512][64];
    size_t synced_count;
} MiniClient;

static ErrCode mini_on_secured(void *ctx, const LinkPeer *peer) {
    (void)peer;
    MiniClient *c = ctx;
    c->is_secured = true;
    Packet auth = {0};
    auth.type = PACKET_AUTH;
    auth.data.auth.name = str_from_cstr(c->name);
    auth.data.auth.purpose = c->purpose;
    auth.data.auth.method = c->auth_method;
    if (c->auth_method == PROTO_AUTH_TOKEN) {
        memcpy(auth.data.auth.token, c->token, PROTO_TOKEN_BYTES);
    } else {
        auth.data.auth.password = str_from_cstr(TEST_PASSWORD);
    }
    return link_send_packet(c->link, &auth);
}

static ErrCode mini_on_packet(void *ctx, const Packet *p) {
    MiniClient *c = ctx;
    switch (p->type) {
    case PACKET_WELCOME:
        c->is_welcomed = true;
        c->user_id = p->data.welcome.user_id;
        if (p->data.welcome.has_token) {
            memcpy(c->token, p->data.welcome.token, PROTO_TOKEN_BYTES);
            c->has_token = true;
        }
        break;
    case PACKET_CHANNEL:
        if (p->data.channel.kind == PROTO_CHANNEL_NAMED &&
            str_equals(p->data.channel.name, str_from_cstr("general"))) {
            c->general_id = p->data.channel.channel_id;
            Packet sync = {0};
            sync.type = PACKET_SYNC;
            sync.data.sync.channel_id = c->general_id;
            sync.data.sync.after_id = 0;
            return link_send_packet(c->link, &sync);
        }
        break;
    case PACKET_SYNC_DONE:
        if (p->data.sync_done.channel_id == c->general_id) {
            if (p->data.sync_done.has_more) {
                Packet sync = {0};
                sync.type = PACKET_SYNC;
                sync.data.sync.channel_id = c->general_id;
                sync.data.sync.after_id = p->data.sync_done.up_to_id;
                sync.data.sync.after_reaction_seq = p->data.sync_done.up_to_reaction_seq;
                return link_send_packet(c->link, &sync);
            }
            c->general_synced = true;
        }
        break;
    case PACKET_MESSAGE:
        if (p->data.message.channel_id == c->general_id && c->synced_count < 512u) {
            size_t idx = c->synced_count++;
            c->synced_ids[idx] = p->data.message.message_id;
            size_t copy = p->data.message.text.len;
            if (copy >= sizeof(c->synced_texts[idx])) {
                copy = sizeof(c->synced_texts[idx]) - 1u;
            }
            memcpy(c->synced_texts[idx], p->data.message.text.ptr, copy);
            c->synced_texts[idx][copy] = '\0';
        }
        break;
    case PACKET_MESSAGE_ACK:
        if (c->acked_count < 512u) {
            c->acked_ids[c->acked_count] = p->data.message_ack.message_id;
            c->acked_nonces[c->acked_count] = p->data.message_ack.client_nonce;
            c->acked_count++;
        }
        break;
    case PACKET_ERROR:
        c->error_count++;
        c->last_error = p->data.error.code;
        break;
    case PACKET_BLOB_ERROR:
        c->blob_error_count++;
        c->last_blob_error = p->data.blob_error.code;
        break;
    default:
        break;
    }
    return ERR_OK;
}

static bool mini_connect(MiniClient *c, uint16_t port, const char *name, ProtoAuthPurpose purpose,
                         ProtoAuthMethod method, const uint8_t *token_or_null) {
    memset(c, 0, sizeof(*c));
    snprintf(c->name, sizeof(c->name), "%s", name);
    c->purpose = purpose;
    c->auth_method = method;
    if (token_or_null != NULL) {
        memcpy(c->token, token_or_null, PROTO_TOKEN_BYTES);
        c->has_token = true;
    }
    int fd = dial_loopback_blocking(port, 5000);
    if (fd < 0) {
        return false;
    }
    if (link_create(fd, CRYPTO_ROLE_CLIENT, PROTO_DIR_TO_CLIENT, NULL, 256u * 1024u,
                    link_now_ms(), &c->link) != ERR_OK) {
        close(fd);
        return false;
    }
    return true;
}

static void mini_pump_once(MiniClient *c, int timeout_ms) {
    if (c->link == NULL || c->is_closed) {
        return;
    }
    if (link_has_pending_tx(c->link)) {
        if (link_flush(c->link) != ERR_OK) {
            c->is_closed = true;
            return;
        }
    }
    struct pollfd pfd = {
        .fd = link_fd(c->link),
        .events = (short)(POLLIN | (link_has_pending_tx(c->link) ? POLLOUT : 0)),
    };
    if (poll(&pfd, 1, timeout_ms) <= 0) {
        return;
    }
    if ((pfd.revents & POLLOUT) != 0 && link_flush(c->link) != ERR_OK) {
        c->is_closed = true;
        return;
    }
    if ((pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        LinkHandlers h = {.on_secured = mini_on_secured, .on_packet = mini_on_packet, .ctx = c};
        if (link_read(c->link, &h) != ERR_OK) {
            c->is_closed = true;
            return;
        }
    }
    if (link_has_pending_tx(c->link) && link_flush(c->link) != ERR_OK) {
        c->is_closed = true;
    }
}

static bool mini_wait_ready(MiniClient *c, int timeout_ms) {
    int64_t deadline = now_ns() + (int64_t)timeout_ms * 1000000LL;
    while (now_ns() < deadline && !c->is_closed) {
        if (c->is_welcomed && (c->purpose == PROTO_AUTH_DATA || c->general_synced)) {
            return true;
        }
        mini_pump_once(c, 5);
    }
    return c->is_welcomed && (c->purpose == PROTO_AUTH_DATA || c->general_synced);
}

static void mini_close(MiniClient *c) {
    link_destroy(&c->link);
}

// ===========================================================================
// Test 1: TCP_NODELAY on client and server sockets
// ===========================================================================

static void test_tcp_nodelay_enabled(void) {
    HubRunner r = {0};
    CHECK(runner_init_dirs(&r, "nodelay"));
    CHECK(runner_start(&r, 0, 0));
    CHECK(hub_listener_has_nodelay(r.hub));

    MiniClient c = {0};
    CHECK(mini_connect(&c, r.port, "nodelayuser", PROTO_AUTH_CHAT, PROTO_AUTH_REGISTER, NULL));
    CHECK(link_socket_has_nodelay(link_fd(c.link)));
    CHECK(mini_wait_ready(&c, 10000));
    CHECK(link_socket_has_nodelay(link_fd(c.link)));

    mini_close(&c);
    runner_stop(&r);
    remove_temp_dir(r.root_dir);
}

// ===========================================================================
// Test 2: Per-user byte quota enforced BEFORE disk append & across restart
// ===========================================================================

static void test_user_byte_quota_before_disk_append(void) {
    HubRunner r = {0};
    CHECK(runner_init_dirs(&r, "quota"));
    // Tight 2048-byte per-user storage quota.
    CHECK(runner_start(&r, 2048u, 0));

    MiniClient alice = {0};
    MiniClient bob = {0};
    CHECK(mini_connect(&alice, r.port, "alice", PROTO_AUTH_CHAT, PROTO_AUTH_REGISTER, NULL));
    CHECK(mini_wait_ready(&alice, 10000));
    CHECK(mini_connect(&bob, r.port, "bob", PROTO_AUTH_CHAT, PROTO_AUTH_REGISTER, NULL));
    CHECK(mini_wait_ready(&bob, 10000));

    // Send 200-byte messages until Alice hits her 2048-byte quota.
    char payload[201];
    memset(payload, 'Q', 200);
    payload[200] = '\0';

    uint32_t sent_ok = 0;
    for (uint32_t i = 0; i < 20; i++) {
        uint32_t prev_errs = alice.error_count;
        uint32_t prev_acks = (uint32_t)alice.acked_count;
        Packet p = {0};
        p.type = PACKET_SEND_TEXT;
        p.data.send_text.channel_id = alice.general_id;
        p.data.send_text.client_nonce = (uint64_t)i + 1u;
        p.data.send_text.text = str_make(payload, 200);
        CHECK(link_send_packet(alice.link, &p) == ERR_OK);
        int64_t deadline = now_ns() + 3000LL * 1000000LL;
        while (now_ns() < deadline && alice.error_count == prev_errs &&
               alice.acked_count == prev_acks) {
            mini_pump_once(&alice, 2);
        }
        if (alice.error_count > prev_errs) {
            CHECK(alice.last_error == PROTO_ERR_LIMIT_REACHED);
            break;
        }
        sent_ok++;
    }
    CHECK(sent_ok >= 5u && sent_ok <= 10u);

    // Further over-quota posts must NEVER grow segment files on disk.
    uint64_t seg_bytes_before = dir_total_bytes(r.seg_dir);
    for (uint32_t i = 0; i < 5; i++) {
        uint32_t prev_errs = alice.error_count;
        Packet p = {0};
        p.type = PACKET_SEND_TEXT;
        p.data.send_text.channel_id = alice.general_id;
        p.data.send_text.client_nonce = 100u + i;
        p.data.send_text.text = str_make(payload, 200);
        CHECK(link_send_packet(alice.link, &p) == ERR_OK);
        int64_t deadline = now_ns() + 3000LL * 1000000LL;
        while (now_ns() < deadline && alice.error_count == prev_errs) {
            mini_pump_once(&alice, 2);
        }
        CHECK(alice.error_count == prev_errs + 1u);
        CHECK(alice.last_error == PROTO_ERR_LIMIT_REACHED);
    }
    CHECK(dir_total_bytes(r.seg_dir) == seg_bytes_before);

    // Blob upload exceeding remaining quota is also rejected BEFORE writing to disk.
    MiniClient alice_data = {0};
    CHECK(mini_connect(&alice_data, r.port, "alice", PROTO_AUTH_DATA, PROTO_AUTH_TOKEN,
                       alice.token));
    CHECK(mini_wait_ready(&alice_data, 10000));
    uint64_t blob_bytes_before = dir_total_bytes(r.blob_dir);
    Packet put = {0};
    put.type = PACKET_BLOB_PUT;
    memset(put.data.blob_put.sha256, 0xAB, PROTO_SHA256_BYTES);
    put.data.blob_put.size = 1024u;
    CHECK(link_send_packet(alice_data.link, &put) == ERR_OK);
    int64_t dl = now_ns() + 3000LL * 1000000LL;
    while (now_ns() < dl && alice_data.blob_error_count == 0u) {
        mini_pump_once(&alice_data, 2);
    }
    CHECK(alice_data.blob_error_count == 1u && alice_data.last_blob_error == PROTO_ERR_LIMIT_REACHED);
    CHECK(dir_total_bytes(r.blob_dir) == blob_bytes_before);
    mini_close(&alice_data);

    // Bob has his own quota and can post freely.
    Packet bob_msg = {0};
    bob_msg.type = PACKET_SEND_TEXT;
    bob_msg.data.send_text.channel_id = bob.general_id;
    bob_msg.data.send_text.client_nonce = 777u;
    bob_msg.data.send_text.text = str_from_cstr("bob still under quota");
    CHECK(link_send_packet(bob.link, &bob_msg) == ERR_OK);
    dl = now_ns() + 3000LL * 1000000LL;
    while (now_ns() < dl && bob.acked_count == 0u) {
        mini_pump_once(&bob, 2);
    }
    CHECK(bob.acked_count == 1u);

    uint8_t saved_alice_token[PROTO_TOKEN_BYTES];
    memcpy(saved_alice_token, alice.token, PROTO_TOKEN_BYTES);
    mini_close(&alice);
    mini_close(&bob);
    runner_stop(&r);

    // Restart hub with same quota: Alice's stored_bytes must be rebuilt on boot
    // so she remains capped without a free quota reset.
    CHECK(runner_start(&r, 2048u, 0));
    CHECK(mini_connect(&alice, r.port, "alice", PROTO_AUTH_CHAT, PROTO_AUTH_TOKEN,
                       saved_alice_token));
    CHECK(mini_wait_ready(&alice, 10000));
    Packet p = {0};
    p.type = PACKET_SEND_TEXT;
    p.data.send_text.channel_id = alice.general_id;
    p.data.send_text.client_nonce = 999u;
    p.data.send_text.text = str_make(payload, 200);
    CHECK(link_send_packet(alice.link, &p) == ERR_OK);
    dl = now_ns() + 3000LL * 1000000LL;
    while (now_ns() < dl && alice.error_count == 0u && alice.acked_count == 0u) {
        mini_pump_once(&alice, 2);
    }
    CHECK(alice.error_count == 1u && alice.last_error == PROTO_ERR_LIMIT_REACHED);

    mini_close(&alice);
    runner_stop(&r);
    remove_temp_dir(r.root_dir);
}

// ===========================================================================
// Test 3: Real SIGKILL crash recovery mid-burst on clack_server binary
// ===========================================================================

static pid_t spawn_clack_server(uint16_t port, const char *db_path, const char *blob_dir,
                                const char *seg_dir) {
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);
    pid_t pid = fork();
    if (pid == 0) {
        // Silence child stderr noise in passing runs? Keep stderr open for errors.
        char *argv[] = {
            (char *)CLACK_SERVER_BIN,
            "--local",
            "--port", port_str,
            "--db", (char *)db_path,
            "--blob-dir", (char *)blob_dir,
            "--seg-dir", (char *)seg_dir,
            "--max-seg-bytes", "8192",
            "--rate-burst", "10000",
            "--rate-per-sec", "10000",
            "--register-burst", "1000",
            "--register-per-sec", "1000",
            "--registration", "open",  // v12 binaries default to invite_only.
            NULL,
        };
        execv(CLACK_SERVER_BIN, argv);
        _exit(127);
    }
    return pid;
}

static bool wait_for_server_port(uint16_t port, int timeout_ms) {
    int64_t deadline = now_ns() + (int64_t)timeout_ms * 1000000LL;
    while (now_ns() < deadline) {
        int fd = dial_loopback_blocking(port, 100);
        if (fd >= 0) {
            close(fd);
            return true;
        }
        sleep_ms(20);
    }
    return false;
}

// Appends simulated torn mid-write record bytes to the highest-seq segment file
// in `seg_dir` to guarantee CRC32 tail truncation is exercised on reboot.
static bool inject_torn_tail(const char *seg_dir) {
    DIR *dir = opendir(seg_dir);
    if (dir == NULL) {
        return false;
    }
    char latest[256] = {0};
    struct dirent *ent = NULL;
    while ((ent = readdir(dir)) != NULL) {
        if (strncmp(ent->d_name, "ch-", 3) == 0 && strcmp(ent->d_name, latest) > 0) {
            snprintf(latest, sizeof(latest), "%s", ent->d_name);
        }
    }
    closedir(dir);
    if (latest[0] == '\0') {
        return false;
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", seg_dir, latest);
    int fd = open(path, O_WRONLY | O_APPEND);
    if (fd < 0) {
        return false;
    }
    const uint8_t torn[19] = {0x31, 0x43, 0x45, 0x52, 0x40, 0x00, 0x00, 0x00, 0x45, 0x00,
                              0x00, 0x00, 0xFF, 0xEE, 0xDD, 0xCC, 0xBB, 0xAA, 0x99};
    ssize_t n = write(fd, torn, sizeof(torn));
    close(fd);
    return n == (ssize_t)sizeof(torn);
}

static void test_sigkill_crash_recovery_mid_burst(void) {
    char root[256];
    char db_path[320];
    char blob_dir[320];
    char seg_dir[320];
    CHECK(make_temp_dir(root, "sigkill"));
    snprintf(db_path, sizeof(db_path), "%s/hub.db", root);
    snprintf(blob_dir, sizeof(blob_dir), "%s/blobs", root);
    snprintf(seg_dir, sizeof(seg_dir), "%s/segments", root);

    uint16_t port = pick_free_port();
    CHECK(port != 0);

    pid_t pid = spawn_clack_server(port, db_path, blob_dir, seg_dir);
    CHECK(pid > 0);
    CHECK(wait_for_server_port(port, 10000));

    MiniClient c = {0};
    CHECK(mini_connect(&c, port, "crasher", PROTO_AUTH_CHAT, PROTO_AUTH_REGISTER, NULL));
    CHECK(mini_wait_ready(&c, 15000));
    CHECK(c.has_token);

    // Burst 200 messages; once >= 60 are ACKed mid-burst, SIGKILL clack_server!
    bool killed = false;
    uint32_t sent = 0;
    for (uint32_t i = 1; i <= 200 && !killed; i++) {
        char text[64];
        int n = snprintf(text, sizeof(text), "burst-msg-%04u-payload-check", (unsigned)i);
        Packet p = {0};
        p.type = PACKET_SEND_TEXT;
        p.data.send_text.channel_id = c.general_id;
        p.data.send_text.client_nonce = (uint64_t)i;
        p.data.send_text.text = str_make(text, (size_t)n);
        if (link_send_packet(c.link, &p) != ERR_OK) {
            break;
        }
        sent++;
        mini_pump_once(&c, 1);
        if (c.acked_count >= 60u) {
            // Queue a few more frames so traffic is actively in flight during SIGKILL.
            for (uint32_t extra = 1; extra <= 5 && i + extra <= 200; extra++) {
                Packet p2 = p;
                p2.data.send_text.client_nonce = (uint64_t)(i + extra);
                (void)link_send_packet(c.link, &p2);
            }
            (void)link_flush(c.link);
            CHECK(kill(pid, SIGKILL) == 0);
            killed = true;
        }
    }
    if (!killed) {
        int64_t dl = now_ns() + 5000LL * 1000000LL;
        while (now_ns() < dl && c.acked_count < 60u) {
            mini_pump_once(&c, 2);
        }
        CHECK(kill(pid, SIGKILL) == 0);
    }
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);

    size_t acked_before_kill = c.acked_count;
    CHECK(acked_before_kill >= 60u && sent >= acked_before_kill);
    uint64_t saved_ids[512];
    uint64_t saved_nonces[512];
    memcpy(saved_ids, c.acked_ids, acked_before_kill * sizeof(uint64_t));
    memcpy(saved_nonces, c.acked_nonces, acked_before_kill * sizeof(uint64_t));
    uint8_t saved_token[PROTO_TOKEN_BYTES];
    memcpy(saved_token, c.token, PROTO_TOKEN_BYTES);
    mini_close(&c);

    // Also inject torn trailing bytes to exercise CRC32 tail truncation on reboot.
    CHECK(inject_torn_tail(seg_dir));

    // Reboot clack_server against the exact same database and segment directory.
    port = pick_free_port();
    CHECK(port != 0);
    pid = spawn_clack_server(port, db_path, blob_dir, seg_dir);
    CHECK(pid > 0);
    CHECK(wait_for_server_port(port, 10000));

    MiniClient after = {0};
    CHECK(mini_connect(&after, port, "crasher", PROTO_AUTH_CHAT, PROTO_AUTH_TOKEN, saved_token));
    CHECK(mini_wait_ready(&after, 15000));

    // Every ACKed message before SIGKILL must be intact, in strict ascending order.
    CHECK(after.synced_count >= acked_before_kill);
    for (size_t i = 0; i < after.synced_count; i++) {
        if (i > 0) {
            CHECK(after.synced_ids[i] > after.synced_ids[i - 1u]);
        }
    }
    for (size_t i = 0; i < acked_before_kill; i++) {
        CHECK(after.synced_ids[i] == saved_ids[i]);
        char want[64];
        snprintf(want, sizeof(want), "burst-msg-%04u-payload-check", (unsigned)saved_nonces[i]);
        CHECK(strcmp(after.synced_texts[i], want) == 0);
    }

    // New messages after recovery receive strictly greater ids.
    uint64_t highest_recovered = after.synced_ids[after.synced_count - 1u];
    Packet post_msg = {0};
    post_msg.type = PACKET_SEND_TEXT;
    post_msg.data.send_text.channel_id = after.general_id;
    post_msg.data.send_text.client_nonce = 9001u;
    post_msg.data.send_text.text = str_from_cstr("recovered-and-healthy");
    CHECK(link_send_packet(after.link, &post_msg) == ERR_OK);
    int64_t dl = now_ns() + 5000LL * 1000000LL;
    while (now_ns() < dl && after.acked_count == 0u) {
        mini_pump_once(&after, 2);
    }
    CHECK(after.acked_count == 1u && after.acked_ids[0] > highest_recovered);

    mini_close(&after);
    CHECK(kill(pid, SIGTERM) == 0);
    CHECK(waitpid(pid, &status, 0) == pid);
    remove_temp_dir(root);
}

// ===========================================================================
// Test 4: 250 concurrent clients across 20 active channels (p99 < 5 ms)
// ===========================================================================

typedef struct {
    uint64_t id;
    uint64_t last_id;
    uint32_t received;
    uint32_t duplicates;
    uint64_t order_hash;
    bool synced;
} LoadChanState;

typedef struct {
    uint32_t index;
    int connect_fd;
    Link *link;
    char name[PROTO_MAX_NAME_BYTES + 1];
    bool is_welcomed;
    bool is_closed;
    uint64_t user_id;
    LoadChanState chans[LOAD_CHANNELS];
    bool has_chan[LOAD_CHANNELS];
    bool invited_chan[LOAD_CHANNELS];  // Client 0 only.
} LoadClient;

typedef struct {
    LoadClient clients[LOAD_CLIENTS];
    uint64_t channel_ids[LOAD_CHANNELS];
    uint32_t channel_members[LOAD_CHANNELS];
    int64_t send_times_ns[LOAD_ROUNDS * LOAD_CHANNELS];
    double *latencies_ms;
    size_t latency_count;
    size_t latency_cap;
    uint64_t total_deliveries;
    uint64_t round_deliveries;
    uint32_t errors;
} LoadHarness;

static int load_channel_index_by_name(StrSlice name) {
    for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {
        char expect[32];
        int n = snprintf(expect, sizeof(expect), "ch-%02u", (unsigned)c);
        if (n > 0 && str_equals(name, str_make(expect, (size_t)n))) {
            return (int)c;
        }
    }
    return -1;
}

static int load_channel_index_by_id(const LoadHarness *h, uint64_t id) {
    for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {
        if (h->channel_ids[c] == id) {
            return (int)c;
        }
    }
    return -1;
}

static bool load_client_belongs_to(uint32_t client_idx, uint32_t ch_idx) {
    for (uint32_t k = 0; k < CHANNELS_PER_USER; k++) {
        if ((client_idx + k) % LOAD_CHANNELS == ch_idx) {
            return true;
        }
    }
    return false;
}

typedef struct {
    LoadHarness *h;
    LoadClient *c;
} LoadDispatch;

static ErrCode load_on_secured(void *ctx, const LinkPeer *peer) {
    (void)peer;
    LoadDispatch *d = ctx;
    Packet auth = {0};
    auth.type = PACKET_AUTH;
    auth.data.auth.name = str_from_cstr(d->c->name);
    auth.data.auth.purpose = PROTO_AUTH_CHAT;
    auth.data.auth.method = PROTO_AUTH_REGISTER;
    auth.data.auth.password = str_from_cstr(TEST_PASSWORD);
    return link_send_packet(d->c->link, &auth);
}

static ErrCode load_on_packet(void *ctx, const Packet *p) {
    LoadDispatch *d = ctx;
    LoadHarness *h = d->h;
    LoadClient *c = d->c;
    switch (p->type) {
    case PACKET_WELCOME:
        c->is_welcomed = true;
        c->user_id = p->data.welcome.user_id;
        break;
    case PACKET_CHANNEL:
        if (p->data.channel.kind == PROTO_CHANNEL_NAMED) {
            int ch = load_channel_index_by_name(p->data.channel.name);
            if (ch >= 0) {
                h->channel_ids[ch] = p->data.channel.channel_id;
                c->has_chan[ch] = true;
                c->chans[ch].id = p->data.channel.channel_id;
                Packet sync = {0};
                sync.type = PACKET_SYNC;
                sync.data.sync.channel_id = p->data.channel.channel_id;
                sync.data.sync.after_id = 0;
                return link_send_packet(c->link, &sync);
            }
        }
        break;
    case PACKET_SYNC_DONE: {
        int ch = load_channel_index_by_id(h, p->data.sync_done.channel_id);
        if (ch >= 0) {
            if (p->data.sync_done.has_more) {
                Packet sync = {0};
                sync.type = PACKET_SYNC;
                sync.data.sync.channel_id = p->data.sync_done.channel_id;
                sync.data.sync.after_id = p->data.sync_done.up_to_id;
                sync.data.sync.after_reaction_seq = p->data.sync_done.up_to_reaction_seq;
                return link_send_packet(c->link, &sync);
            }
            c->chans[ch].synced = true;
        }
        break;
    }
    case PACKET_MESSAGE: {
        int ch = load_channel_index_by_id(h, p->data.message.channel_id);
        if (ch < 0) {
            break;
        }
        LoadChanState *st = &c->chans[ch];
        uint64_t id = p->data.message.message_id;
        if (id <= st->last_id) {
            st->duplicates++;
            break;
        }
        st->last_id = id;
        st->received++;
        st->order_hash = (st->order_hash ^ id) * 1099511628211ull;
        h->total_deliveries++;
        h->round_deliveries++;
        // Parse "S:<seq>:" tag to compute exact end-to-end fan-out latency.
        if (p->data.message.text.len >= 3 && p->data.message.text.ptr[0] == 'S' &&
            p->data.message.text.ptr[1] == ':') {
            char num[16] = {0};
            size_t len = 0;
            while (2u + len < p->data.message.text.len && len < sizeof(num) - 1u &&
                   p->data.message.text.ptr[2u + len] != ':') {
                num[len] = p->data.message.text.ptr[2u + len];
                len++;
            }
            char *end = NULL;
            unsigned long seq = strtoul(num, &end, 10);
            if (end != num && seq < LOAD_ROUNDS * LOAD_CHANNELS && h->send_times_ns[seq] > 0 &&
                h->latency_count < h->latency_cap) {
                double lat_ms = (double)(now_ns() - h->send_times_ns[seq]) / 1e6;
                h->latencies_ms[h->latency_count++] = lat_ms;
            }
        }
        break;
    }
    case PACKET_ERROR:
        h->errors++;
        break;
    default:
        break;
    }
    return ERR_OK;
}

static void load_poll_once(LoadHarness *h, struct pollfd *pfds, int timeout_ms) {
    nfds_t n = 0;
    uint32_t map[LOAD_CLIENTS];
    for (uint32_t i = 0; i < LOAD_CLIENTS; i++) {
        LoadClient *c = &h->clients[i];
        if (c->is_closed) {
            continue;
        }
        if (c->connect_fd >= 0) {
            map[n] = i;
            pfds[n++] = (struct pollfd){.fd = c->connect_fd, .events = POLLOUT};
        } else if (c->link != NULL) {
            short ev = POLLIN;
            if (link_has_pending_tx(c->link)) {
                ev |= POLLOUT;
            }
            map[n] = i;
            pfds[n++] = (struct pollfd){.fd = link_fd(c->link), .events = ev};
        }
    }
    if (n == 0) {
        return;
    }
    if (poll(pfds, n, timeout_ms) <= 0) {
        return;
    }
    int64_t now_m = link_now_ms();
    for (nfds_t k = 0; k < n; k++) {
        if (pfds[k].revents == 0) {
            continue;
        }
        LoadClient *c = &h->clients[map[k]];
        if (c->connect_fd >= 0) {
            int so_err = 0;
            socklen_t so_len = sizeof(so_err);
            if (getsockopt(c->connect_fd, SOL_SOCKET, SO_ERROR, &so_err, &so_len) == 0 &&
                so_err == 0 &&
                link_create(c->connect_fd, CRYPTO_ROLE_CLIENT, PROTO_DIR_TO_CLIENT, NULL,
                            256u * 1024u, now_m, &c->link) == ERR_OK) {
                c->connect_fd = -1;
                (void)link_flush(c->link);
            } else {
                close(c->connect_fd);
                c->connect_fd = -1;
                c->is_closed = true;
            }
            continue;
        }
        if ((pfds[k].revents & POLLOUT) != 0 && link_flush(c->link) != ERR_OK) {
            c->is_closed = true;
            continue;
        }
        if ((pfds[k].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            LoadDispatch d = {.h = h, .c = c};
            LinkHandlers lh = {.on_secured = load_on_secured, .on_packet = load_on_packet, .ctx = &d};
            if (link_read(c->link, &lh) != ERR_OK) {
                c->is_closed = true;
                continue;
            }
        }
        if (link_has_pending_tx(c->link) && link_flush(c->link) != ERR_OK) {
            c->is_closed = true;
        }
    }
}

static int cmp_double(const void *a, const void *b) {
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da < db) ? -1 : (da > db ? 1 : 0);
}

static void test_load_250_clients_20_channels_fanout_latency(void) {
    raise_nofile_limit();
    HubRunner r = {0};
    CHECK(runner_init_dirs(&r, "load250"));
    CHECK(runner_start(&r, 0, 0));

    LoadHarness *h = calloc(1, sizeof(*h));
    CHECK(h != NULL);
    struct pollfd *pfds = calloc(LOAD_CLIENTS, sizeof(*pfds));
    CHECK(pfds != NULL);

    // Precompute membership counts across the 20 channels.
    uint64_t deliveries_per_round = 0;
    for (uint32_t i = 0; i < LOAD_CLIENTS; i++) {
        h->clients[i].index = i;
        h->clients[i].connect_fd = -1;
        snprintf(h->clients[i].name, sizeof(h->clients[i].name), "u%03u", (unsigned)i);
        // Client 0 is the creator of all 20 channels; everyone else belongs to CHANNELS_PER_USER.
        for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {
            if (i == 0 || load_client_belongs_to(i, c)) {
                h->channel_members[c]++;
            }
        }
    }
    for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {
        deliveries_per_round += h->channel_members[c];
    }
    h->latency_cap = (size_t)deliveries_per_round * LOAD_ROUNDS + 64u;
    h->latencies_ms = calloc(h->latency_cap, sizeof(double));
    CHECK(h->latencies_ms != NULL);

    // Phase 1: Connect and authenticate all 250 clients concurrently in waves of
    // 32 so we stay within macOS somaxconn (128) and the hub's 64-slot Argon2id
    // registration worker queue, while keeping all 250 connections open together.
    const uint32_t wave_size = 32u;
    for (uint32_t start = 0; start < LOAD_CLIENTS; start += wave_size) {
        uint32_t end = (start + wave_size < LOAD_CLIENTS) ? (start + wave_size) : LOAD_CLIENTS;
        for (uint32_t i = start; i < end; i++) {
            h->clients[i].connect_fd = dial_loopback_nonblocking(r.port);
            CHECK(h->clients[i].connect_fd >= 0);
        }
        int64_t wave_dl = now_ns() + 15000LL * 1000000LL;
        while (now_ns() < wave_dl) {
            uint32_t welcomed = 0;
            for (uint32_t i = 0; i < end; i++) {
                if (h->clients[i].is_welcomed) {
                    welcomed++;
                }
            }
            if (welcomed == end) {
                break;
            }
            load_poll_once(h, pfds, 2);
        }
    }
    uint32_t online = 0;
    for (uint32_t i = 0; i < LOAD_CLIENTS; i++) {
        if (h->clients[i].is_welcomed && !h->clients[i].is_closed) {
            online++;
        }
    }
    CHECK(online == LOAD_CLIENTS);
    if (online != LOAD_CLIENTS) {
        goto cleanup;
    }

    // Phase 2: Client 0 creates 20 active channels.
    for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {
        char cname[32];
        int n = snprintf(cname, sizeof(cname), "ch-%02u", (unsigned)c);
        Packet create = {0};
        create.type = PACKET_CREATE_CHANNEL;
        create.data.create_channel.name = str_make(cname, (size_t)n);
        CHECK(link_send_packet(h->clients[0].link, &create) == ERR_OK);
    }
    CHECK(link_flush(h->clients[0].link) == ERR_OK);

    int64_t deadline = now_ns() + 15000LL * 1000000LL;
    while (now_ns() < deadline) {
        uint32_t created = 0;
        for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {
            if (h->channel_ids[c] != 0) {
                created++;
            }
        }
        if (created == LOAD_CHANNELS) {
            break;
        }
        load_poll_once(h, pfds, 2);
    }
    for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {
        CHECK(h->channel_ids[c] != 0);
        if (h->channel_ids[c] == 0) {
            goto cleanup;
        }
    }

    // Invite each channel's members in batches so Client 0's TX buffer stays comfortable.
    for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {
        for (uint32_t i = 1; i < LOAD_CLIENTS; i++) {
            if (!load_client_belongs_to(i, c)) {
                continue;
            }
            Packet inv = {0};
            inv.type = PACKET_INVITE;
            inv.data.invite.channel_id = h->channel_ids[c];
            inv.data.invite.user_name = str_from_cstr(h->clients[i].name);
            while (link_send_packet(h->clients[0].link, &inv) == ERR_BUFFER_TOO_SMALL) {
                load_poll_once(h, pfds, 1);
            }
        }
        (void)link_flush(h->clients[0].link);
        load_poll_once(h, pfds, 1);
    }

    // Phase 3: Wait until all 250 clients have synced all of their channels.
    deadline = now_ns() + 30000LL * 1000000LL;
    while (now_ns() < deadline) {
        bool all_synced = true;
        for (uint32_t i = 0; i < LOAD_CLIENTS && all_synced; i++) {
            for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {
                if ((i == 0 || load_client_belongs_to(i, c)) && !h->clients[i].chans[c].synced) {
                    all_synced = false;
                    break;
                }
            }
        }
        if (all_synced) {
            break;
        }
        load_poll_once(h, pfds, 2);
    }
    for (uint32_t i = 0; i < LOAD_CLIENTS; i++) {
        for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {
            if (i == 0 || load_client_belongs_to(i, c)) {
                CHECK(h->clients[i].chans[c].synced);
                if (!h->clients[i].chans[c].synced) {
                    goto cleanup;
                }
            }
        }
    }

    // Phase 4: Concurrent multi-channel fan-out latency benchmark.
    // In each round, 20 distinct clients post simultaneously across all 20 active
    // channels while all 250 clients remain connected and receiving.
    uint32_t seq = 0;
    for (uint32_t round = 0; round < LOAD_ROUNDS; round++) {
        h->round_deliveries = 0;
        for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {
            // Rotate sender among members of channel c across rounds.
            uint32_t sender = (round * LOAD_CHANNELS + c) % LOAD_CLIENTS;
            if (!load_client_belongs_to(sender, c)) {
                sender = c;
            }
            char text[64];
            int n = snprintf(text, sizeof(text), "S:%u:round-%u-ch-%u", (unsigned)seq,
                             (unsigned)round, (unsigned)c);
            Packet msg = {0};
            msg.type = PACKET_SEND_TEXT;
            msg.data.send_text.channel_id = h->channel_ids[c];
            msg.data.send_text.text = str_make(text, (size_t)n);
            h->send_times_ns[seq] = now_ns();
            CHECK(link_send_packet(h->clients[sender].link, &msg) == ERR_OK);
            CHECK(link_flush(h->clients[sender].link) == ERR_OK);
            seq++;
        }
        int64_t round_dl = now_ns() + 10000LL * 1000000LL;
        while (now_ns() < round_dl && h->round_deliveries < deliveries_per_round) {
            load_poll_once(h, pfds, 1);
        }
        CHECK(h->round_deliveries == deliveries_per_round);
    }

    // Verify deterministic per-channel ordering and zero duplicates/errors.
    CHECK(h->errors == 0u);
    CHECK(h->total_deliveries == deliveries_per_round * LOAD_ROUNDS);
    for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {
        uint64_t expected_hash = h->clients[0].chans[c].order_hash;
        CHECK(h->clients[0].chans[c].received == LOAD_ROUNDS);
        CHECK(h->clients[0].chans[c].duplicates == 0u);
        for (uint32_t i = 1; i < LOAD_CLIENTS; i++) {
            if (load_client_belongs_to(i, c)) {
                CHECK(h->clients[i].chans[c].received == LOAD_ROUNDS);
                CHECK(h->clients[i].chans[c].duplicates == 0u);
                CHECK(h->clients[i].chans[c].order_hash == expected_hash);
            }
        }
    }

    CHECK(h->latency_count == deliveries_per_round * LOAD_ROUNDS);
    if (h->latency_count > 0) {
        qsort(h->latencies_ms, h->latency_count, sizeof(double), cmp_double);
        double p50 = h->latencies_ms[(h->latency_count * 50u) / 100u];
        double p95 = h->latencies_ms[(h->latency_count * 95u) / 100u];
        double p99 = h->latencies_ms[(h->latency_count * 99u) / 100u];
        double max_lat = h->latencies_ms[h->latency_count - 1u];
        fprintf(stderr,
                "    250 clients x 20 channels (%zu fan-out deliveries): "
                "p50=%.3f ms, p95=%.3f ms, p99=%.3f ms, max=%.3f ms\n",
                h->latency_count, p50, p95, p99, max_lat);
#if defined(__OPTIMIZE__)
        CHECK(p99 < 5.0);
#else
        CHECK(p99 < 25.0);
#endif
    }

cleanup:
    for (uint32_t i = 0; i < LOAD_CLIENTS; i++) {
        if (h->clients[i].connect_fd >= 0) {
            close(h->clients[i].connect_fd);
        }
        link_destroy(&h->clients[i].link);
    }
    free(h->latencies_ms);
    free(h);
    free(pfds);
    runner_stop(&r);
    remove_temp_dir(r.root_dir);
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_tcp_nodelay_enabled);
    RUN_TEST(test_user_byte_quota_before_disk_append);
    RUN_TEST(test_sigkill_crash_recovery_mid_burst);
    RUN_TEST(test_load_250_clients_20_channels_fanout_latency);
    return test_finish("part8");
}
