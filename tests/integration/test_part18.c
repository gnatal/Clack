// Part 18 integration test (protocol v16) against a live hub.
//
//   1. Multi-file E2EE message (3 encrypted attachments + caption) over a live hub.
//   2. Mid-upload disconnect & resumable BLOB_PUT from verified resume_offset + quota reporting.
//   3. Paginated PACKET_BACKFILL_ALL across channels into an encrypted local SQLite FTS5 DB
//      followed by structured Power Search queries.
//   4. Multi-window pop-out state synchronization.

#include <arpa/inet.h>
#include <dirent.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "crypto/page_cipher.h"
#include "db/db.h"
#include "hub.h"
#include "net/link.h"
#include "net/protocol.h"
#include "net/transport.h"
#include "platform/plat_net.h"
#include "test_util.h"
#include "ui/popout.h"

#define TEST_PASSWORD "part18-test-password"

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
    snprintf(lh->dir, sizeof(lh->dir), "/tmp/clack-part18-XXXXXX");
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
    cfg.user_byte_quota = 50ull * 1024ull * 1024ull;
    CHECK(hub_create(&cfg, &lh->hub) == ERR_OK);
    lh->port = hub_port(lh->hub);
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

// ===========================================================================
// Lightweight synchronous raw Link client for exact wire-level tests
// ===========================================================================

typedef struct {
    Link *link;
    bool secured;
    bool welcomed;
    uint64_t user_id;
    uint8_t token[PROTO_TOKEN_BYTES];
    bool got_put_ready;
    Packet last_put_ready;
    bool got_put_done;
    bool got_backfill_done;
    Packet last_backfill_done;
    uint32_t msg_count;
    uint64_t msg_ids[32];
    uint64_t msg_channels[32];
    uint64_t msg_authors[32];
    int64_t msg_times[32];
    char msg_texts[32][256];
    uint32_t e2ee_count;
    uint8_t e2ee_extra_blobs;
    uint8_t e2ee_cipher[E2EE_MAX_ENVELOPE_BYTES];
    size_t e2ee_cipher_len;
    uint64_t e2ee_msg_id;
    int64_t e2ee_sent_at;
    uint64_t general_id;
    uint64_t second_ch_id;
} RawClient;

static ErrCode raw_on_secured(void *ctx, const LinkPeer *peer) {
    (void)peer;
    RawClient *c = ctx;
    c->secured = true;
    return ERR_OK;
}

static ErrCode raw_on_packet(void *ctx, const Packet *p) {
    RawClient *c = ctx;
    if (p->type == PACKET_WELCOME) {
        c->welcomed = true;
        c->user_id = p->data.welcome.user_id;
        if (p->data.welcome.has_token) {
            memcpy(c->token, p->data.welcome.token, PROTO_TOKEN_BYTES);
        }
    } else if (p->type == PACKET_CHANNEL) {
        if (p->data.channel.kind == PROTO_CHANNEL_NAMED) {
            if (p->data.channel.name.len == 7 && memcmp(p->data.channel.name.ptr, "general", 7) == 0) {
                c->general_id = p->data.channel.channel_id;
            } else {
                c->second_ch_id = p->data.channel.channel_id;
            }
        }
    } else if (p->type == PACKET_BLOB_PUT_READY) {
        c->got_put_ready = true;
        c->last_put_ready = *p;
    } else if (p->type == PACKET_BLOB_PUT_DONE) {
        c->got_put_done = true;
    } else if (p->type == PACKET_BACKFILL_DONE) {
        c->got_backfill_done = true;
        c->last_backfill_done = *p;
    } else if (p->type == PACKET_MESSAGE && c->msg_count < 32u) {
        uint32_t idx = c->msg_count++;
        c->msg_ids[idx] = p->data.message.message_id;
        c->msg_channels[idx] = p->data.message.channel_id;
        c->msg_authors[idx] = p->data.message.author_id;
        c->msg_times[idx] = p->data.message.sent_at_ms;
        size_t n = (p->data.message.text.len < 255u) ? p->data.message.text.len : 255u;
        memcpy(c->msg_texts[idx], p->data.message.text.ptr, n);
        c->msg_texts[idx][n] = '\0';
    } else if (p->type == PACKET_E2EE_MESSAGE) {
        c->e2ee_count++;
        c->e2ee_extra_blobs = p->data.e2ee_message.extra_blob_count;
        c->e2ee_msg_id = p->data.e2ee_message.message_id;
        c->e2ee_sent_at = p->data.e2ee_message.sent_at_ms;
        size_t n = (p->data.e2ee_message.ciphertext.len <= sizeof(c->e2ee_cipher))
                       ? p->data.e2ee_message.ciphertext.len
                       : sizeof(c->e2ee_cipher);
        memcpy(c->e2ee_cipher, p->data.e2ee_message.ciphertext.ptr, n);
        c->e2ee_cipher_len = n;
    }
    return ERR_OK;
}

static void raw_pump(RawClient *c, int iters) {
    LinkHandlers cb = {.on_secured = raw_on_secured, .on_packet = raw_on_packet, .ctx = c};
    for (int i = 0; i < iters; i++) {
        bool want_tx = link_has_pending_tx(c->link) || link_wants_write(c->link);
        PlatPollFd pfd = {.fd = link_fd(c->link), .events = (short)(POLLIN | (want_tx ? POLLOUT : 0))};
        (void)plat_poll(&pfd, 1, 20);
        if (link_has_pending_tx(c->link) || link_wants_write(c->link)) {
            (void)link_flush(c->link);
        }
        (void)link_read(c->link, &cb);
    }
}

static void raw_connect(RawClient *c, uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    CHECK(link_configure_socket(fd) == ERR_OK);
    CHECK(link_create(fd, CRYPTO_ROLE_CLIENT, PROTO_DIR_TO_CLIENT, NULL,
                      256u * 1024u, link_now_ms(), &c->link) == ERR_OK);
    for (int i = 0; i < 60 && !c->secured; i++) {
        raw_pump(c, 1);
    }
    CHECK(c->secured);
}

static void raw_auth_register(RawClient *c, const char *name) {
    Packet auth = {.type = PACKET_AUTH};
    auth.data.auth.name = str_from_cstr(name);
    auth.data.auth.purpose = PROTO_AUTH_CHAT;
    auth.data.auth.method = PROTO_AUTH_REGISTER;
    auth.data.auth.password = str_from_cstr(TEST_PASSWORD);
    CHECK(link_send_packet(c->link, &auth) == ERR_OK);
    for (int i = 0; i < 80 && (!c->welcomed || c->general_id == 0); i++) {
        raw_pump(c, 1);
    }
    CHECK(c->welcomed && c->general_id != 0);
}

static void raw_auth_data(RawClient *c, const char *name, const uint8_t token[PROTO_TOKEN_BYTES]) {
    Packet auth = {.type = PACKET_AUTH};
    auth.data.auth.name = str_from_cstr(name);
    auth.data.auth.purpose = PROTO_AUTH_DATA;
    auth.data.auth.method = PROTO_AUTH_TOKEN;
    memcpy(auth.data.auth.token, token, PROTO_TOKEN_BYTES);
    CHECK(link_send_packet(c->link, &auth) == ERR_OK);
    for (int i = 0; i < 60 && !c->welcomed; i++) {
        raw_pump(c, 1);
    }
    CHECK(c->welcomed);
}

static void raw_upload_blob(uint16_t port, const char *name, const uint8_t token[PROTO_TOKEN_BYTES],
                            const uint8_t *bytes, size_t len, const uint8_t sha[ATTACH_SHA256_BYTES]) {
    RawClient dc = {0};
    raw_connect(&dc, port);
    raw_auth_data(&dc, name, token);
    Packet put = {.type = PACKET_BLOB_PUT};
    memcpy(put.data.blob_put.sha256, sha, ATTACH_SHA256_BYTES);
    put.data.blob_put.size = len;
    put.data.blob_put.resume_offset = 0;
    CHECK(link_send_packet(dc.link, &put) == ERR_OK);
    for (int i = 0; i < 40 && !dc.got_put_ready; i++) {
        raw_pump(&dc, 1);
    }
    CHECK(dc.got_put_ready);
    if (dc.last_put_ready.data.blob_put_ready.need_data) {
        size_t off = (size_t)dc.last_put_ready.data.blob_put_ready.resume_offset;
        while (off < len) {
            size_t chunk = (len - off > PROTO_BLOB_CHUNK_BYTES) ? PROTO_BLOB_CHUNK_BYTES : (len - off);
            Packet ch = {.type = PACKET_BLOB_CHUNK};
            memcpy(ch.data.blob_chunk.sha256, sha, ATTACH_SHA256_BYTES);
            ch.data.blob_chunk.offset = off;
            ch.data.blob_chunk.data = bytes_make(bytes + off, chunk);
            CHECK(link_send_packet(dc.link, &ch) == ERR_OK);
            off += chunk;
            raw_pump(&dc, 2);
        }
        for (int i = 0; i < 60 && !dc.got_put_done; i++) {
            raw_pump(&dc, 1);
        }
        CHECK(dc.got_put_done);
    }
    link_destroy(&dc.link);
}

static void test_resumable_upload_over_hub(LiveHub *lh, const RawClient *alice) {
    const size_t total = 70000u;
    uint8_t *blob = malloc(total);
    CHECK(blob != NULL);
    for (size_t i = 0; i < total; i++) {
        blob[i] = (uint8_t)((i * 19u + 7u) & 0xFFu);
    }
    uint8_t sha[ATTACH_SHA256_BYTES];
    crypto_sha256(bytes_make(blob, total), sha);

    // Session 1: upload 32768 bytes, then abruptly disconnect.
    RawClient dc1 = {0};
    raw_connect(&dc1, lh->port);
    raw_auth_data(&dc1, "alice", alice->token);
    Packet put = {.type = PACKET_BLOB_PUT};
    memcpy(put.data.blob_put.sha256, sha, ATTACH_SHA256_BYTES);
    put.data.blob_put.size = total;
    CHECK(link_send_packet(dc1.link, &put) == ERR_OK);
    for (int i = 0; i < 40 && !dc1.got_put_ready; i++) {
        raw_pump(&dc1, 1);
    }
    CHECK(dc1.got_put_ready);
    CHECK(dc1.last_put_ready.data.blob_put_ready.need_data);
    CHECK(dc1.last_put_ready.data.blob_put_ready.resume_offset == 0u);
    CHECK(dc1.last_put_ready.data.blob_put_ready.quota_limit_bytes == 50ull * 1024ull * 1024ull);

    Packet ch1 = {.type = PACKET_BLOB_CHUNK};
    memcpy(ch1.data.blob_chunk.sha256, sha, ATTACH_SHA256_BYTES);
    ch1.data.blob_chunk.offset = 0;
    ch1.data.blob_chunk.data = bytes_make(blob, 32768u);
    CHECK(link_send_packet(dc1.link, &ch1) == ERR_OK);
    raw_pump(&dc1, 10);
    link_destroy(&dc1.link);  // Simulate abrupt disconnect!
    test_sleep_us(50000);

    // Session 2: reconnect and verify hub reports resume_offset == 32768.
    RawClient dc2 = {0};
    raw_connect(&dc2, lh->port);
    raw_auth_data(&dc2, "alice", alice->token);
    put.data.blob_put.resume_offset = 32768u;
    CHECK(link_send_packet(dc2.link, &put) == ERR_OK);
    for (int i = 0; i < 40 && !dc2.got_put_ready; i++) {
        raw_pump(&dc2, 1);
    }
    CHECK(dc2.got_put_ready);
    CHECK(dc2.last_put_ready.data.blob_put_ready.need_data);
    CHECK(dc2.last_put_ready.data.blob_put_ready.resume_offset == 32768u);

    // Send remaining chunks starting from 32768.
    size_t off = 32768u;
    while (off < total) {
        size_t chunk = (total - off > PROTO_BLOB_CHUNK_BYTES) ? PROTO_BLOB_CHUNK_BYTES : (total - off);
        Packet ch = {.type = PACKET_BLOB_CHUNK};
        memcpy(ch.data.blob_chunk.sha256, sha, ATTACH_SHA256_BYTES);
        ch.data.blob_chunk.offset = off;
        ch.data.blob_chunk.data = bytes_make(blob + off, chunk);
        CHECK(link_send_packet(dc2.link, &ch) == ERR_OK);
        off += chunk;
        raw_pump(&dc2, 3);
    }
    for (int i = 0; i < 60 && !dc2.got_put_done; i++) {
        raw_pump(&dc2, 1);
    }
    CHECK(dc2.got_put_done);
    link_destroy(&dc2.link);
    free(blob);
}

static void test_multi_attachment_e2ee(LiveHub *lh, RawClient *alice, RawClient *bob) {
    // Sync general for both so fan-out reaches Bob.
    Packet sync = {.type = PACKET_SYNC, .data.sync.channel_id = alice->general_id};
    CHECK(link_send_packet(alice->link, &sync) == ERR_OK);
    CHECK(link_send_packet(bob->link, &sync) == ERR_OK);
    raw_pump(alice, 10);
    raw_pump(bob, 10);

    // Prepare 3 encrypted attachments + caption.
    const char *names[3] = {"photo.png", "spec.pdf", "clip.ogg"};
    const char *bodies[3] = {"PNGDATA-111", "%PDF-1.4\n%%EOF", "OGG-VOICE-CLIP"};
    Attachment atts[3];
    memset(atts, 0, sizeof(atts));

    for (int i = 0; i < 3; i++) {
        size_t plen = strlen(bodies[i]);
        uint8_t cipher[512];
        size_t clen = 0;
        CHECK(e2ee_file_encrypt(bytes_make((const uint8_t *)bodies[i], plen),
                                atts[i].e2ee.file_key, atts[i].e2ee.file_header,
                                cipher, sizeof(cipher), &clen) == ERR_OK);
        atts[i].e2ee.is_encrypted = true;
        atts[i].e2ee.cipher_size = clen;
        crypto_sha256(bytes_make(cipher, clen), atts[i].e2ee.cipher_sha256);
        crypto_sha256(bytes_make((const uint8_t *)bodies[i], plen), atts[i].sha256);
        atts[i].size = plen;
        atts[i].kind = (i == 0) ? ATTACH_KIND_IMAGE : (i == 2 ? ATTACH_KIND_AUDIO : ATTACH_KIND_FILE);
        CHECK(attachment_set_name(&atts[i], str_from_cstr(names[i])));
        raw_upload_blob(lh->port, "alice", alice->token, cipher, clen, atts[i].e2ee.cipher_sha256);
    }

    E2eeIdentity alice_id = {0}, bob_id = {0};
    CHECK(e2ee_identity_generate(&alice_id) == ERR_OK);
    CHECK(e2ee_identity_generate(&bob_id) == ERR_OK);
    uint8_t key[E2EE_KEY_BYTES];
    CHECK(e2ee_derive_dm_key(&alice_id, alice->user_id, &bob_id.pub, bob->user_id,
                             alice->general_id, key) == ERR_OK);

    E2eePayloadInput in = {
        .kind = E2EE_MSG_POST,
        .text = str_from_cstr("Q4 release bundle"),
        .attachment = &atts[0],
        .extra_attachments = &atts[1],
        .extra_attachment_count = 2u,
    };
    uint8_t plain[4096], env[4096];
    size_t plain_len = 0, env_len = 0;
    CHECK(e2ee_payload_encode_v2(&in, plain, sizeof(plain), &plain_len) == ERR_OK);
    CHECK(e2ee_dm_seal_v2(&alice_id, key, alice->general_id, alice->user_id, 1u, 1770000000000LL,
                          E2EE_MSG_POST, 0u, bytes_make(plain, plain_len),
                          env, sizeof(env), &env_len) == ERR_OK);

    Packet send = {.type = PACKET_SEND_E2EE};
    send.data.send_e2ee.channel_id = alice->general_id;
    send.data.send_e2ee.msg_kind = PROTO_MSG_POST;
    send.data.send_e2ee.has_blob = true;
    memcpy(send.data.send_e2ee.blob_sha256, atts[0].e2ee.cipher_sha256, ATTACH_SHA256_BYTES);
    send.data.send_e2ee.blob_size = atts[0].e2ee.cipher_size;
    send.data.send_e2ee.extra_blob_count = 2u;
    for (int i = 0; i < 2; i++) {
        memcpy(send.data.send_e2ee.extra_blob_sha256[i], atts[i + 1].e2ee.cipher_sha256, ATTACH_SHA256_BYTES);
        send.data.send_e2ee.extra_blob_size[i] = atts[i + 1].e2ee.cipher_size;
    }
    send.data.send_e2ee.ciphertext = bytes_make(env, env_len);
    CHECK(link_send_packet(alice->link, &send) == ERR_OK);

    for (int i = 0; i < 60 && bob->e2ee_count == 0; i++) {
        raw_pump(alice, 1);
        raw_pump(bob, 1);
    }
    CHECK(bob->e2ee_count == 1u);
    CHECK(bob->e2ee_extra_blobs == 2u);

    // Bob opens the envelope and verifies all 3 attachments + caption!
    uint8_t dec_buf[4096];
    size_t dec_len = 0;
    uint64_t dec_mid = 0;
    int64_t dec_ts = 0;
    CHECK(e2ee_dm_open_v2(&alice_id.pub, key, alice->general_id, alice->user_id,
                          E2EE_MSG_POST, 0u,
                          bytes_make(bob->e2ee_cipher, bob->e2ee_cipher_len),
                          dec_buf, sizeof(dec_buf), &dec_len, &dec_mid, &dec_ts) == ERR_OK);
    E2eeDmPayload payload = {0};
    CHECK(e2ee_dm_payload_decode(bytes_make(dec_buf, dec_len), &payload) == ERR_OK);
    CHECK(payload.attachment_count == 3u);
    CHECK(payload.text.len == 17u && memcmp(payload.text.ptr, "Q4 release bundle", 17u) == 0);
    for (uint8_t i = 0; i < 3u; i++) {
        const Attachment *a = e2ee_payload_attachment(&payload, i);
        CHECK(a != NULL && strcmp(a->name, names[i]) == 0);
    }
    e2ee_identity_wipe(&alice_id);
    e2ee_identity_wipe(&bob_id);
}

static void count_search_hits(const DbMessage *msg, void *userdata) {
    (void)msg;
    uint32_t *count = userdata;
    (*count)++;
}

static void test_backfill_all_and_encrypted_fts5(LiveHub *lh, RawClient *alice) {
    // Create a second channel #dev and post messages in both #general and #dev.
    Packet create = {.type = PACKET_CREATE_CHANNEL};
    create.data.create_channel.name = str_from_cstr("dev");
    create.data.create_channel.visibility = PROTO_VISIBILITY_PUBLIC;
    CHECK(link_send_packet(alice->link, &create) == ERR_OK);
    for (int i = 0; i < 40 && alice->second_ch_id == 0; i++) {
        raw_pump(alice, 1);
    }
    CHECK(alice->second_ch_id != 0);

    const char *texts[3] = {
        "Welcome to general",
        "See https://clack.dev/docs for zero copy details",
        "Second message in dev channel",
    };
    uint64_t chs[3] = {alice->general_id, alice->second_ch_id, alice->second_ch_id};
    for (int i = 0; i < 3; i++) {
        Packet st = {.type = PACKET_SEND_TEXT};
        st.data.send_text.channel_id = chs[i];
        st.data.send_text.text = str_from_cstr(texts[i]);
        CHECK(link_send_packet(alice->link, &st) == ERR_OK);
        raw_pump(alice, 5);
    }

    // Fresh client session requests paginated PACKET_BACKFILL_ALL (max_messages = 2).
    RawClient reader = {0};
    raw_connect(&reader, lh->port);
    Packet auth = {.type = PACKET_AUTH};
    auth.data.auth.name = str_from_cstr("alice");
    auth.data.auth.purpose = PROTO_AUTH_CHAT;
    auth.data.auth.method = PROTO_AUTH_TOKEN;
    memcpy(auth.data.auth.token, alice->token, PROTO_TOKEN_BYTES);
    CHECK(link_send_packet(reader.link, &auth) == ERR_OK);
    for (int i = 0; i < 60 && !reader.welcomed; i++) {
        raw_pump(&reader, 1);
    }
    CHECK(reader.welcomed);

    uint64_t cur_ch = 0, cur_after = 0;
    int pages = 0;
    for (;;) {
        reader.got_backfill_done = false;
        Packet bf = {.type = PACKET_BACKFILL_ALL};
        bf.data.backfill_all.cursor_channel_id = cur_ch;
        bf.data.backfill_all.cursor_after_id = cur_after;
        bf.data.backfill_all.max_messages = 2u;
        CHECK(link_send_packet(reader.link, &bf) == ERR_OK);
        for (int i = 0; i < 60 && !reader.got_backfill_done; i++) {
            raw_pump(&reader, 1);
        }
        CHECK(reader.got_backfill_done);
        pages++;
        if (!reader.last_backfill_done.data.backfill_done.has_more || pages > 10) {
            break;
        }
        cur_ch = reader.last_backfill_done.data.backfill_done.next_channel_id;
        cur_after = reader.last_backfill_done.data.backfill_done.next_after_id;
    }
    CHECK(pages >= 2);
    CHECK(reader.msg_count == 3u);

    // Insert backfilled messages into an encrypted local SQLite DB and run structured FTS5 search!
    char enc_db_path[300];
    snprintf(enc_db_path, sizeof(enc_db_path), "%s/client-enc.db", lh->dir);
    PageCipherKey key = {0};
    crypto_random_bytes(key.key, sizeof(key.key));
    DbCipher cipher = {
        .seal = page_cipher_seal,
        .open = page_cipher_open,
        .ctx = &key,
    };
    DbContext *db = NULL;
    CHECK(db_open_encrypted(enc_db_path, &cipher, &db) == ERR_OK);
    CHECK(db_upsert_user(db, alice->user_id, str_from_cstr("alice")) == ERR_OK);
    CHECK(db_upsert_channel(db, alice->general_id, str_from_cstr("general")) == ERR_OK);
    CHECK(db_upsert_channel(db, alice->second_ch_id, str_from_cstr("dev")) == ERR_OK);
    for (uint32_t i = 0; i < reader.msg_count; i++) {
        DbMessage m = {
            .id = reader.msg_ids[i],
            .channel_id = reader.msg_channels[i],
            .author_id = reader.msg_authors[i],
            .body = str_from_cstr(reader.msg_texts[i]),
            .sent_at_ms = reader.msg_times[i],
        };
        bool is_new = false;
        CHECK(db_insert_message(db, &m, m.sent_at_ms, &is_new) == ERR_OK);
    }

    SearchQuery q = {0};
    CHECK(search_query_parse(str_from_cstr("from:@alice in:#dev has:link \"zero copy\""), &q) == ERR_OK);
    uint32_t found = 0;
    CHECK(db_search_messages_structured(db, &q, 20u, count_search_hits, &found) == ERR_OK);
    CHECK(found == 1u);
    db_close(&db);
    link_destroy(&reader.link);
}

static void test_popout_state_sync(void) {
    PopoutRegistry reg = {0};
    popout_registry_init(&reg);

    uint32_t idx1 = 0, idx2 = 0, dup_idx = 0;
    bool already = false;
    CHECK(popout_registry_open(&reg, 10u, 0u, str_from_cstr("#dev"), &idx1, &already) == ERR_OK);
    CHECK(!already && reg.open_count == 1u);

    // Duplicate open focuses existing slot.
    CHECK(popout_registry_open(&reg, 10u, 0u, str_from_cstr("#dev"), &dup_idx, &already) == ERR_OK);
    CHECK(already && dup_idx == idx1 && reg.open_count == 1u);

    // Pop out a thread inside the same channel.
    CHECK(popout_registry_open(&reg, 10u, 555u, str_from_cstr("Thread in #dev"), &idx2, &already) == ERR_OK);
    CHECK(!already && idx2 != idx1 && reg.open_count == 2u);

    reg.slots[idx1].needs_redraw = false;
    reg.slots[idx2].needs_redraw = false;

    // New message in channel 10 marks both pop-outs dirty and updates synced msg id.
    CHECK(popout_registry_sync_channel(&reg, 10u, 777u) == 2u);
    CHECK(reg.slots[idx1].needs_redraw && reg.slots[idx1].last_synced_msg_id == 777u);
    CHECK(reg.slots[idx2].needs_redraw && reg.slots[idx2].last_synced_msg_id == 777u);

    popout_registry_close(&reg, idx1);
    CHECK(reg.open_count == 1u && reg.slots[idx2].is_open);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    LiveHub lh = {0};
    live_hub_start(&lh);

    RawClient alice = {0}, bob = {0};
    raw_connect(&alice, lh.port);
    raw_auth_register(&alice, "alice");
    raw_connect(&bob, lh.port);
    raw_auth_register(&bob, "bob");

    test_resumable_upload_over_hub(&lh, &alice);
    test_multi_attachment_e2ee(&lh, &alice, &bob);
    test_backfill_all_and_encrypted_fts5(&lh, &alice);
    test_popout_state_sync();

    link_destroy(&alice.link);
    link_destroy(&bob.link);
    live_hub_stop(&lh);
    return test_finish("part18");
}
