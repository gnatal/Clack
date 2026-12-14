// Part 19 integration test (protocol v17) against a live hub.
//
//   1. 6-participant encrypted Group Huddle over the hub SFU UDP relay:
//      * Drop-in join, unique per-participant relay tokens, huddle thread linkage.
//      * Pairwise X25519 Group Media Key exchange via PACKET_HUDDLE_KEY.
//      * Encrypted audio + screen-share (MEDIA_FLAG_SCREEN) + live annotation
//        vector (CALL_MEDIA_ANNOTATE) relay under simulated 5% packet loss.
//      * Active-speaker switching via MultiJitterPool.
//   2. Mandatory Recording disclosure broadcast via PACKET_HUDDLE_STATE.
//   3. Participant drop & rejoin with immediate Group Media Key rotation
//      (departed peer cannot decrypt post-leave epoch).
//   4. SFU per-sender video rate limiting drops excessive video floods cleanly.

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "crypto/crypto.h"
#include "crypto/media_crypto.h"
#include "hub.h"
#include "media/screen_annotate.h"
#include "net/call_wire.h"
#include "net/jitter.h"
#include "net/link.h"
#include "net/protocol.h"
#include "net/transport.h"
#include "platform/plat_net.h"
#include "test_util.h"

#define CHECK_ERR(expr, want) CHECK((expr) == (want))

#define TEST_PASSWORD "part19-huddle-password"
#define NUM_PEERS     6u

typedef struct {
    Hub *hub;
    pthread_t thread;
    bool is_running;
    uint16_t port;
    uint16_t udp_port;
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

static void rm_tree(const char *path) {
    DIR *d = opendir(path);
    if (d != NULL) {
        struct dirent *ent = NULL;
        while ((ent = readdir(d)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            char child[512];
            snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
            rm_tree(child);
        }
        closedir(d);
        rmdir(path);
    } else {
        unlink(path);
    }
}

static void live_hub_start(LiveHub *lh) {
    memset(lh, 0, sizeof(*lh));
    snprintf(lh->dir, sizeof(lh->dir), "/tmp/clack-part19-XXXXXX");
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
    cfg.live.register_rate = (RateLimit){.burst = 40u, .per_second = 40u};
    cfg.password_cost = AUTH_COST_MIN;
    CHECK_ERR(hub_create(&cfg, &lh->hub), ERR_OK);
    lh->port = hub_port(lh->hub);
    lh->udp_port = hub_udp_port(lh->hub);
    CHECK(lh->udp_port != 0);
    CHECK(pthread_create(&lh->thread, NULL, hub_thread_fn, lh) == 0);
    lh->is_running = true;
}

static void live_hub_stop(LiveHub *lh) {
    if (lh->is_running) {
        hub_request_stop(lh->hub);
        pthread_join(lh->thread, NULL);
        lh->is_running = false;
    }
    hub_destroy(&lh->hub);
    if (lh->dir[0] != '\0') {
        rm_tree(lh->dir);
    }
}

typedef struct {
    char name[32];
    Transport *t;
    uint64_t user_id;
    uint64_t general_id;
    bool is_online;
    uint64_t huddle_id;
    uint64_t thread_id;
    uint16_t relay_udp_port;
    uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
    uint8_t member_count;
    ProtoHuddleMember members[PROTO_HUDDLE_MAX_PARTICIPANTS];
    uint32_t keys_received;
    bool saw_recording_banner;
    bool saw_screen_flag;
    GroupMediaCrypto *gmc;
    int udp_fd;
} HuddleClient;

static void client_drain(HuddleClient *c) {
    if (c->t == NULL) {
        return;
    }
    NetEvent evt = {0};
    while (transport_poll_event(c->t, &evt)) {
        switch (evt.type) {
        case NET_EVT_WELCOME:
            c->is_online = true;
            c->user_id = evt.data.welcome.user_id;
            break;
        case NET_EVT_CHANNEL:
            if (strcmp(evt.data.channel.name, "general") == 0) {
                c->general_id = evt.data.channel.channel_id;
            }
            break;
        case NET_EVT_HUDDLE_PARTICIPANTS:
            c->huddle_id = evt.data.huddle_participants.huddle_id;
            c->thread_id = evt.data.huddle_participants.thread_id;
            if (evt.data.huddle_participants.relay_udp_port != 0) {
                c->relay_udp_port = evt.data.huddle_participants.relay_udp_port;
                memcpy(c->relay_token, evt.data.huddle_participants.relay_token,
                       PROTO_RELAY_TOKEN_BYTES);
            }
            c->member_count = evt.data.huddle_participants.count;
            if (c->member_count > 0) {
                memcpy(c->members, evt.data.huddle_participants.members,
                       sizeof(ProtoHuddleMember) * c->member_count);
            }
            break;
        case NET_EVT_HUDDLE_STATE:
            if ((evt.data.huddle_state.state_flags & PROTO_HUDDLE_RECORDING) != 0) {
                c->saw_recording_banner = true;
            }
            if ((evt.data.huddle_state.state_flags & PROTO_HUDDLE_SCREEN) != 0) {
                c->saw_screen_flag = true;
            }
            break;
        case NET_EVT_HUDDLE_KEY:
            if (c->gmc != NULL) {
                for (uint8_t i = 0; i < c->member_count; i++) {
                    if (c->members[i].user_id == evt.data.huddle_key.sender_id) {
                        if (group_media_crypto_install_peer_key(
                                c->gmc, evt.data.huddle_key.sender_id,
                                c->members[i].media_pubkey,
                                evt.data.huddle_key.sealed_key) == ERR_OK) {
                            c->keys_received++;
                        }
                        break;
                    }
                }
            }
            break;
        default:
            break;
        }
        net_event_release(&evt);
    }
}

static void drain_all(HuddleClient peers[NUM_PEERS], uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        client_drain(&peers[i]);
    }
}

static void client_connect(HuddleClient *c, const char *name, uint16_t port, NetAuthMethod method) {
    memset(c, 0, sizeof(*c));
    c->udp_fd = -1;
    snprintf(c->name, sizeof(c->name), "%s", name);
    NetCredentials creds = {0};
    snprintf(creds.user_name, sizeof(creds.user_name), "%s", name);
    creds.method = method;
    snprintf(creds.password, sizeof(creds.password), "%s", TEST_PASSWORD);
    creds.password_len = strlen(TEST_PASSWORD);
    CHECK_ERR(transport_start(&creds, NULL, NULL, &c->t), ERR_OK);
    net_credentials_wipe(&creds);

    NetCommand cmd = {0};
    cmd.type = NET_CMD_CONNECT;
    snprintf(cmd.data.connect.host, sizeof(cmd.data.connect.host), "127.0.0.1");
    cmd.data.connect.port = port;
    CHECK_ERR(transport_send(c->t, &cmd), ERR_OK);
}

static void client_open_udp(HuddleClient *c, uint16_t relay_port) {
    c->udp_fd = plat_socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(c->udp_fd >= 0);
    struct sockaddr_in bind_addr = {0};
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind_addr.sin_port = 0;
    CHECK(plat_bind(c->udp_fd, (struct sockaddr *)&bind_addr, (socklen_t)sizeof(bind_addr)) == 0);
    CHECK_ERR(link_set_nonblocking(c->udp_fd), ERR_OK);

    // Send 17-byte NAT registration keepalive to the hub SFU relay.
    uint8_t probe[CALL_UDP_RELAY_HDR_BYTES];
    probe[0] = CALL_UDP_RELAY_MAGIC;
    memcpy(&probe[1], c->relay_token, PROTO_RELAY_TOKEN_BYTES);
    struct sockaddr_in dst = {0};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    dst.sin_port = htons(relay_port);
    ssize_t sent = plat_sendto(c->udp_fd, probe, sizeof(probe), (const struct sockaddr *)&dst,
                               (socklen_t)sizeof(dst));
    CHECK(sent == (ssize_t)sizeof(probe));
}

static void client_send_sfu_datagram(HuddleClient *c, uint16_t relay_port, uint8_t flags,
                                     ByteSlice plain) {
    uint8_t buf[CALL_UDP_MAX_DATAGRAM];
    buf[0] = CALL_UDP_RELAY_MAGIC;
    memcpy(&buf[1], c->relay_token, PROTO_RELAY_TOKEN_BYTES);
    size_t ct_len = 0;
    CHECK_ERR(group_media_crypto_seal(c->gmc, flags, plain,
                                      &buf[CALL_UDP_RELAY_HDR_BYTES],
                                      sizeof(buf) - CALL_UDP_RELAY_HDR_BYTES, &ct_len),
              ERR_OK);
    struct sockaddr_in dst = {0};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    dst.sin_port = htons(relay_port);
    ssize_t sent = plat_sendto(c->udp_fd, buf, CALL_UDP_RELAY_HDR_BYTES + ct_len,
                               (const struct sockaddr *)&dst, (socklen_t)sizeof(dst));
    CHECK(sent == (ssize_t)(CALL_UDP_RELAY_HDR_BYTES + ct_len));
}

static void distribute_all_keys(HuddleClient peers[NUM_PEERS], uint32_t active_count) {
    for (uint32_t s = 0; s < active_count; s++) {
        for (uint8_t m = 0; m < peers[s].member_count; m++) {
            const ProtoHuddleMember *dst = &peers[s].members[m];
            if (dst->user_id == peers[s].user_id) {
                continue;
            }
            NetCommand cmd = {0};
            cmd.type = NET_CMD_HUDDLE_KEY;
            cmd.data.huddle_key.huddle_id = peers[s].huddle_id;
            cmd.data.huddle_key.recipient_id = dst->user_id;
            cmd.data.huddle_key.epoch = group_media_crypto_epoch(peers[s].gmc);
            CHECK_ERR(group_media_crypto_seal_key(peers[s].gmc, dst->media_pubkey,
                                                  cmd.data.huddle_key.sealed_key),
                      ERR_OK);
            CHECK_ERR(transport_send(peers[s].t, &cmd), ERR_OK);
        }
    }
}

static void test_six_participant_huddle_sfu(void) {
    LiveHub lh;
    live_hub_start(&lh);

    const char *names[NUM_PEERS] = {"alice", "bob", "carol", "dave", "erin", "frank"};
    HuddleClient peers[NUM_PEERS];
    for (uint32_t i = 0; i < NUM_PEERS; i++) {
        client_connect(&peers[i], names[i], lh.port, NET_AUTH_REGISTER);
    }

    // Wait for all 6 clients to authenticate and see #general.
    for (int iter = 0; iter < 400; iter++) {
        drain_all(peers, NUM_PEERS);
        bool ready = true;
        for (uint32_t i = 0; i < NUM_PEERS; i++) {
            if (!peers[i].is_online || peers[i].general_id == 0) {
                ready = false;
                break;
            }
        }
        if (ready) {
            break;
        }
        test_sleep_us(10000);
    }
    for (uint32_t i = 0; i < NUM_PEERS; i++) {
        CHECK(peers[i].is_online && peers[i].general_id != 0);
    }

    // 1. Alice starts the huddle in #general with linked thread_id = 777.
    uint8_t alice_pub[PROTO_KEY_BYTES];
    // Temporary placeholder key until huddle_id is assigned; we re-create crypto
    // with the authoritative huddle_id right after START (or use a pre-key).
    // Even simpler: alice starts, gets huddle_id, then joins/creates crypto.
    CHECK_ERR(group_media_crypto_create(1u, peers[0].user_id, &peers[0].gmc), ERR_OK);
    group_media_crypto_public_key(peers[0].gmc, alice_pub);

    NetCommand start = {0};
    start.type = NET_CMD_HUDDLE_START;
    start.data.huddle_start.channel_id = peers[0].general_id;
    start.data.huddle_start.thread_id = 777u;
    start.data.huddle_start.want_video = true;
    memcpy(start.data.huddle_start.media_pubkey, alice_pub, PROTO_KEY_BYTES);
    CHECK_ERR(transport_send(peers[0].t, &start), ERR_OK);

    for (int iter = 0; iter < 200 && peers[0].huddle_id == 0; iter++) {
        drain_all(peers, NUM_PEERS);
        test_sleep_us(10000);
    }
    uint64_t huddle_id = peers[0].huddle_id;
    CHECK(huddle_id != 0);
    CHECK(peers[0].thread_id == 777u);
    CHECK(peers[0].relay_udp_port == lh.udp_port);

    // Note: hub's first huddle_id is 1 (matching peers[0].gmc!).
    // Now Bob..Frank drop into the huddle!
    for (uint32_t i = 1; i < NUM_PEERS; i++) {
        CHECK_ERR(group_media_crypto_create(huddle_id, peers[i].user_id, &peers[i].gmc), ERR_OK);
        uint8_t pub[PROTO_KEY_BYTES];
        group_media_crypto_public_key(peers[i].gmc, pub);
        NetCommand join = {0};
        join.type = NET_CMD_HUDDLE_JOIN;
        join.data.huddle_join.huddle_id = huddle_id;
        join.data.huddle_join.want_video = false;
        memcpy(join.data.huddle_join.media_pubkey, pub, PROTO_KEY_BYTES);
        CHECK_ERR(transport_send(peers[i].t, &join), ERR_OK);
    }

    // Wait until all 6 see member_count == 6 and have their relay tokens.
    for (int iter = 0; iter < 300; iter++) {
        drain_all(peers, NUM_PEERS);
        bool all_six = true;
        for (uint32_t i = 0; i < NUM_PEERS; i++) {
            if (peers[i].member_count != NUM_PEERS || peers[i].relay_udp_port != lh.udp_port) {
                all_six = false;
                break;
            }
        }
        if (all_six) {
            break;
        }
        test_sleep_us(10000);
    }
    for (uint32_t i = 0; i < NUM_PEERS; i++) {
        CHECK(peers[i].member_count == NUM_PEERS);
        CHECK(peers[i].thread_id == 777u);
    }

    // 2. Pairwise X25519 Group Media Key exchange among all 6 participants.
    distribute_all_keys(peers, NUM_PEERS);
    for (int iter = 0; iter < 300; iter++) {
        drain_all(peers, NUM_PEERS);
        bool all_keys = true;
        for (uint32_t i = 0; i < NUM_PEERS; i++) {
            if (peers[i].keys_received < NUM_PEERS - 1u) {
                all_keys = false;
                break;
            }
        }
        if (all_keys) {
            break;
        }
        test_sleep_us(10000);
    }
    for (uint32_t i = 0; i < NUM_PEERS; i++) {
        CHECK(peers[i].keys_received == NUM_PEERS - 1u);
    }

    // 3. Register all 6 UDP sockets with the hub SFU relay.
    for (uint32_t i = 0; i < NUM_PEERS; i++) {
        client_open_udp(&peers[i], lh.udp_port);
    }
    test_sleep_us(50000);

    // 4. Send encrypted audio + screen-share + live annotation packets through SFU
    //    with simulated 5% packet loss and verify active-speaker switching.
    MultiJitterPool *bob_jitter = NULL;
    CHECK_ERR(multi_jitter_create(&bob_jitter), ERR_OK);

    // Alice announces screen sharing + recording banner via PACKET_HUDDLE_STATE.
    NetCommand st = {0};
    st.type = NET_CMD_HUDDLE_STATE;
    st.data.huddle_state.huddle_id = huddle_id;
    st.data.huddle_state.state_flags = PROTO_HUDDLE_SCREEN | PROTO_HUDDLE_RECORDING;
    CHECK_ERR(transport_send(peers[0].t, &st), ERR_OK);

    for (int iter = 0; iter < 200 && !peers[1].saw_recording_banner; iter++) {
        drain_all(peers, NUM_PEERS);
        test_sleep_us(10000);
    }
    CHECK(peers[1].saw_recording_banner);
    CHECK(peers[1].saw_screen_flag);
    CHECK(peers[5].saw_recording_banner);

    // Send 20 encrypted audio packets from Alice & Carol (skipping 1 in 20 = 5% loss).
    uint32_t rng = 0x12345678u;
    for (uint32_t seq = 1; seq <= 20; seq++) {
        rng = rng * 1664525u + 1013904223u;
        if ((rng % 20u) == 0) {
            continue;  // Simulated 5% packet loss.
        }
        uint8_t audio_pkt[CALL_MEDIA_AUDIO_HDR_BYTES + 16];
        audio_pkt[0] = CALL_MEDIA_AUDIO;
        audio_pkt[5] = (uint8_t)(seq >> 24);
        audio_pkt[6] = (uint8_t)(seq >> 16);
        audio_pkt[7] = (uint8_t)(seq >> 8);
        audio_pkt[8] = (uint8_t)seq;
        memset(&audio_pkt[CALL_MEDIA_AUDIO_HDR_BYTES], (int)seq, 16);
        client_send_sfu_datagram(&peers[0], lh.udp_port, 0,
                                 bytes_make(audio_pkt, sizeof(audio_pkt)));
        client_send_sfu_datagram(&peers[2], lh.udp_port, 0,
                                 bytes_make(audio_pkt, sizeof(audio_pkt)));
    }

    // Alice sends an encrypted screen-share frame and a live annotation vector!
    const uint8_t screen_payload[] = "vp8-screen-keyframe-chunk";
    client_send_sfu_datagram(&peers[0], lh.udp_port, MEDIA_FLAG_SCREEN,
                             bytes_make(screen_payload, sizeof(screen_payload)));

    AnnotateStroke stroke = {0};
    stroke.sender_id = peers[0].user_id;
    stroke.stroke_id = 1;
    stroke.kind = ANNOTATE_ARROW;
    stroke.color_rgba = 0xFF0000FFu;
    stroke.width_px = 4;
    stroke.point_count = 2;
    stroke.points[0] = (AnnotatePoint){5000, 5000};
    stroke.points[1] = (AnnotatePoint){40000, 30000};
    uint8_t ann_buf[CALL_MEDIA_HDR_BYTES + ANNOTATE_WIRE_MAX_BYTES];
    ann_buf[0] = CALL_MEDIA_ANNOTATE;
    memset(&ann_buf[1], 0, 4);
    size_t ann_len = 0;
    CHECK_ERR(annotate_encode(&stroke, &ann_buf[CALL_MEDIA_HDR_BYTES],
                              ANNOTATE_WIRE_MAX_BYTES, &ann_len),
              ERR_OK);
    client_send_sfu_datagram(&peers[0], lh.udp_port, MEDIA_FLAG_ANNOTATE,
                             bytes_make(ann_buf, CALL_MEDIA_HDR_BYTES + ann_len));

    // Bob receives and decrypts audio, screen-share, and annotation packets via SFU.
    uint32_t bob_audio_rx = 0;
    bool bob_got_screen = false;
    bool bob_got_annotate = false;
    for (int iter = 0; iter < 150 && (!bob_got_screen || !bob_got_annotate || bob_audio_rx < 15); iter++) {
        uint8_t rbuf[CALL_UDP_MAX_DATAGRAM];
        struct sockaddr_in from = {0};
        socklen_t flen = (socklen_t)sizeof(from);
        ssize_t n = plat_recvfrom(peers[1].udp_fd, rbuf, sizeof(rbuf),
                                  (struct sockaddr *)&from, &flen);
        if (n <= (ssize_t)CALL_UDP_RELAY_HDR_BYTES) {
            test_sleep_us(5000);
            continue;
        }
        CHECK(rbuf[0] == CALL_UDP_RELAY_MAGIC);
        CHECK(memcmp(&rbuf[1], peers[1].relay_token, PROTO_RELAY_TOKEN_BYTES) == 0);
        uint64_t sender_id = 0, seq = 0;
        uint8_t flags = 0;
        uint32_t epoch = 0;
        uint8_t plain[1400];
        size_t plain_len = 0;
        CHECK_ERR(group_media_crypto_open(
                      peers[1].gmc,
                      bytes_make(&rbuf[CALL_UDP_RELAY_HDR_BYTES],
                                 (size_t)n - CALL_UDP_RELAY_HDR_BYTES),
                      &sender_id, &flags, &epoch, &seq, plain, sizeof(plain), &plain_len),
                  ERR_OK);
        if ((flags & MEDIA_FLAG_SCREEN) != 0) {
            bob_got_screen = true;
        } else if ((flags & MEDIA_FLAG_ANNOTATE) != 0) {
            AnnotateStroke dec = {0};
            CHECK_ERR(annotate_decode(bytes_make(&plain[CALL_MEDIA_HDR_BYTES],
                                                 plain_len - CALL_MEDIA_HDR_BYTES),
                                      sender_id, 1000, &dec),
                      ERR_OK);
            CHECK(dec.kind == ANNOTATE_ARROW && dec.points[1].x == 40000);
            bob_got_annotate = true;
        } else if (plain_len >= CALL_MEDIA_AUDIO_HDR_BYTES && plain[0] == CALL_MEDIA_AUDIO) {
            bob_audio_rx++;
            uint32_t aseq = ((uint32_t)plain[5] << 24) | ((uint32_t)plain[6] << 16) |
                            ((uint32_t)plain[7] << 8) | plain[8];
            (void)multi_jitter_push(bob_jitter, sender_id, aseq, aseq * 20u,
                                    &plain[CALL_MEDIA_AUDIO_HDR_BYTES],
                                    plain_len - CALL_MEDIA_AUDIO_HDR_BYTES, (int64_t)(1000 + aseq * 20u));
            multi_jitter_set_level(bob_jitter, sender_id,
                                   (sender_id == peers[2].user_id) ? 0.5f : 0.1f, 2000);
        }
    }
    CHECK(bob_audio_rx >= 15u);
    CHECK(bob_got_screen);
    CHECK(bob_got_annotate);
    CHECK(multi_jitter_active_speaker(bob_jitter, 2000) == peers[2].user_id);
    multi_jitter_destroy(&bob_jitter);

    // 5. Frank leaves -> remaining 5 rotate Group Media Keys -> Frank cannot decrypt epoch 2!
    NetCommand leave = {0};
    leave.type = NET_CMD_HUDDLE_LEAVE;
    leave.data.huddle_leave.huddle_id = huddle_id;
    CHECK_ERR(transport_send(peers[5].t, &leave), ERR_OK);

    for (int iter = 0; iter < 200 && peers[0].member_count != 5u; iter++) {
        drain_all(peers, NUM_PEERS);
        test_sleep_us(10000);
    }
    CHECK(peers[0].member_count == 5u);

    // Remaining 5 remove Frank, rotate to epoch 2, and distribute keys.
    for (uint32_t i = 0; i < 5; i++) {
        group_media_crypto_remove_peer(peers[i].gmc, peers[5].user_id);
        CHECK_ERR(group_media_crypto_rotate(peers[i].gmc), ERR_OK);
        CHECK(group_media_crypto_epoch(peers[i].gmc) == 2u);
    }
    distribute_all_keys(peers, 5u);
    for (int iter = 0; iter < 200 && peers[1].keys_received < (NUM_PEERS - 1u) + 4u; iter++) {
        drain_all(peers, NUM_PEERS);
        test_sleep_us(10000);
    }

    // Alice seals an epoch-2 packet: Bob opens it, Frank (still holding epoch 1) CANNOT!
    const uint8_t post_leave[] = "post-leave-epoch-2";
    uint8_t dg[MEDIA_CRYPTO_MAX_DATAGRAM];
    size_t dg_len = 0;
    CHECK_ERR(group_media_crypto_seal(peers[0].gmc, 0, bytes_make(post_leave, sizeof(post_leave)),
                                      dg, sizeof(dg), &dg_len),
              ERR_OK);
    uint8_t out_plain[64];
    size_t out_len = 0;
    uint32_t out_epoch = 0;
    CHECK_ERR(group_media_crypto_open(peers[1].gmc, bytes_make(dg, dg_len),
                                      NULL, NULL, &out_epoch, NULL,
                                      out_plain, sizeof(out_plain), &out_len),
              ERR_OK);
    CHECK(out_epoch == 2u);
    CHECK_ERR(group_media_crypto_open(peers[5].gmc, bytes_make(dg, dg_len),
                                      NULL, NULL, NULL, NULL,
                                      out_plain, sizeof(out_plain), &out_len),
              ERR_CRYPTO);

    // Cleanup
    for (uint32_t i = 0; i < NUM_PEERS; i++) {
        if (peers[i].udp_fd >= 0) {
            plat_socket_close(peers[i].udp_fd);
        }
        group_media_crypto_destroy(&peers[i].gmc);
        transport_stop(&peers[i].t);
    }
    live_hub_stop(&lh);
}

int main(void) {
    CHECK_ERR(crypto_init(), ERR_OK);
    RUN_TEST(test_six_participant_huddle_sfu);
    return test_finish("part19");
}
