// Part 15 integration test (protocol v14) against a live hub.
//
//   * Multi-device: two sessions of one account; presence is the aggregate
//     of both (DND wins), and others see it change.
//   * @groups reach every user; reserved names are refused.
//   * SAS device pairing is relayed only between the account's own devices,
//     and the identity arrives intact (crypto/device_link.h end to end).
//   * Key backups are stored opaque and announced in WELCOME's flags.
//   * Emoji statuses clear themselves at their expiry time.
//   * Mentions are decided by the receiving client after delivery.
//   * Changing the password hands this device a new token and signs every
//     other device out; the old token stops working.
//   * 2FA: enrolment, the sign-in challenge, replay refusal, one-time
//     recovery codes.
//   * Deleting an account signs it out and marks it deactivated for others.

#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "core/profile.h"
#include "crypto/crypto.h"
#include "crypto/device_link.h"
#include "crypto/e2ee.h"
#include "crypto/totp.h"
#include "hub.h"
#include "net/transport.h"
#include "test_util.h"
#include "ui/mentions.h"
#include "ui/notify_rules.h"

#define TEST_PASSWORD "part15-test-password"
#define NEW_PASSWORD  "part15-new-password!"
#define MAX_RECORDS   64u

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
    snprintf(lh->dir, sizeof(lh->dir), "/tmp/clack-part15-XXXXXX");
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

// ===========================================================================
// Clients
// ===========================================================================

typedef struct {
    uint64_t user_id;
    ProtoPresence presence;
    bool is_deactivated;
} UserRecord;

typedef struct {
    const char *name;
    Transport *t;
    uint64_t user_id;
    uint8_t token[PROTO_TOKEN_BYTES];
    bool has_token;
    uint8_t account_flags;
    uint32_t welcome_count;
    uint32_t disconnect_count;
    uint32_t auth_failed_count;
    uint32_t error_count;
    ErrCode last_error;
    UserRecord users[MAX_RECORDS];
    uint32_t user_count;
    uint32_t group_count;
    uint64_t last_group_id;
    char last_group_name[PROTO_MAX_NAME_BYTES + 1];
    size_t last_group_members;
    uint32_t profile_count;
    uint64_t last_profile_user;
    char last_status[PROFILE_MAX_STATUS_BYTES + 1];
    char last_status_emoji[PROFILE_MAX_STATUS_EMOJI_BYTES + 1];
    uint32_t link_count;
    ProtoDeviceLinkStep last_link_step;
    uint64_t last_link_id;
    uint8_t last_link_data[PROTO_MAX_DEVICE_LINK_BYTES];
    size_t last_link_len;
    uint32_t backup_count;
    bool has_backup;
    uint8_t backup_blob[DLINK_BACKUP_BYTES];
    size_t backup_len;
    uint32_t password_changed_count;
    uint32_t account_deleted_count;
    uint32_t totp_count;
    ProtoTotpState totp_state;
    uint8_t totp_secret[PROTO_TOTP_SECRET_BYTES];
    uint8_t recovery_count;
    char recovery_codes[PROTO_TOTP_RECOVERY_CODES][RESET_CODE_CHARS];
    uint32_t challenge_count;
    bool is_challenge_retry;
    uint32_t message_count;
    uint32_t mention_count;  // Messages that mention this client (decided locally).
    uint64_t general_id;
} Client;

static void client_on_user(Client *c, const NetEvent *evt) {
    UserRecord rec = {.user_id = evt->data.user.user_id,
                      .presence = evt->data.user.presence,
                      .is_deactivated = evt->data.user.is_deactivated};
    if (c->user_count < MAX_RECORDS) {
        c->users[c->user_count] = rec;
    }
    c->user_count++;
}

static void client_on_message(Client *c, const NetEvent *evt) {
    c->message_count++;
    MentionSelf self = {.self_name = str_from_cstr(c->name), .is_online = true};
    NotifyInput in = {0};
    in.is_own_message = evt->data.message.author_id == c->user_id;
    in.mention_hits = mention_hits_self(str_make(evt->data.message.text, evt->data.message.text_len), &self);
    in.is_fresh = true;
    in.desktop_enabled = true;
    if (notify_decide(&in).counts_as_mention) {
        c->mention_count++;
    }
}

static void client_on_link(Client *c, const NetEvent *evt) {
    c->link_count++;
    c->last_link_id = evt->data.device_link.link_id;
    c->last_link_step = evt->data.device_link.step;
    c->last_link_len = evt->data.device_link.data_len;
    memcpy(c->last_link_data, evt->data.device_link.data, evt->data.device_link.data_len);
}

static void client_on_totp(Client *c, const NetEvent *evt) {
    c->totp_count++;
    c->totp_state = evt->data.totp.state;
    if (evt->data.totp.state == PROTO_TOTP_STATE_PENDING) {  // Only PENDING carries the secret.
        memcpy(c->totp_secret, evt->data.totp.secret, PROTO_TOTP_SECRET_BYTES);
    }
    c->recovery_count = evt->data.totp.recovery_count;
    memcpy(c->recovery_codes, evt->data.totp.recovery_codes, sizeof(c->recovery_codes));
}

static void client_on_backup(Client *c, const NetEvent *evt) {
    c->backup_count++;
    c->has_backup = evt->data.key_backup.has_backup;
    c->backup_len = 0;
    if (evt->data.key_backup.blob != NULL && evt->data.key_backup.blob_len <= sizeof(c->backup_blob)) {
        memcpy(c->backup_blob, evt->data.key_backup.blob, evt->data.key_backup.blob_len);
        c->backup_len = evt->data.key_backup.blob_len;
    }
}

static void client_on_welcome(Client *c, const NetEvent *evt) {
    c->welcome_count++;
    c->user_id = evt->data.welcome.user_id;
    c->account_flags = evt->data.welcome.account_flags;
    if (evt->data.welcome.has_new_token) {
        memcpy(c->token, evt->data.welcome.token, PROTO_TOKEN_BYTES);
        c->has_token = true;
    }
}

static void client_on_profile(Client *c, const NetEvent *evt) {
    c->profile_count++;
    c->last_profile_user = evt->data.profile.user_id;
    snprintf(c->last_status, sizeof(c->last_status), "%s", evt->data.profile.status);
    snprintf(c->last_status_emoji, sizeof(c->last_status_emoji), "%s", evt->data.profile.extras.status_emoji);
}

static void client_on_group(Client *c, const NetEvent *evt) {
    c->group_count++;
    c->last_group_id = evt->data.user_group.group_id;
    c->last_group_members = evt->data.user_group.member_count;
    snprintf(c->last_group_name, sizeof(c->last_group_name), "%s", evt->data.user_group.name);
}

static void client_on_channel(Client *c, const NetEvent *evt) {
    if (!evt->data.channel.is_dm && strcmp(evt->data.channel.name, "general") == 0) {
        c->general_id = evt->data.channel.channel_id;
        NetCommand sync = {.type = NET_CMD_SYNC};
        sync.data.sync.channel_id = c->general_id;
        CHECK(transport_send(c->t, &sync) == ERR_OK);
    }
}

static void client_handle(Client *c, const NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_WELCOME:          client_on_welcome(c, evt); break;
    case NET_EVT_USER:             client_on_user(c, evt); break;
    case NET_EVT_CHANNEL:          client_on_channel(c, evt); break;
    case NET_EVT_MESSAGE:          client_on_message(c, evt); break;
    case NET_EVT_PROFILE:          client_on_profile(c, evt); break;
    case NET_EVT_USER_GROUP:       client_on_group(c, evt); break;
    case NET_EVT_DEVICE_LINK:      client_on_link(c, evt); break;
    case NET_EVT_KEY_BACKUP:       client_on_backup(c, evt); break;
    case NET_EVT_TOTP:             client_on_totp(c, evt); break;
    case NET_EVT_PASSWORD_CHANGED:
        c->password_changed_count++;
        memcpy(c->token, evt->data.password_changed.token, PROTO_TOKEN_BYTES);
        break;
    case NET_EVT_ACCOUNT_DELETED:  c->account_deleted_count++; break;
    case NET_EVT_TOTP_CHALLENGE:
        c->challenge_count++;
        c->is_challenge_retry = evt->data.totp_challenge.is_retry;
        break;
    case NET_EVT_DISCONNECTED:     c->disconnect_count++; break;
    case NET_EVT_SERVER_ERROR:
        c->error_count++;
        c->last_error = evt->data.server_error.code;
        if (evt->data.server_error.code == ERR_AUTH_FAILED) {
            c->auth_failed_count++;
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

static void client_connect(Client *c, uint16_t port, NetAuthMethod method, const char *password) {
    NetCredentials creds = {0};
    snprintf(creds.user_name, sizeof(creds.user_name), "%s", c->name);
    creds.method = method;
    if (method == NET_AUTH_TOKEN) {
        memcpy(creds.token, c->token, PROTO_TOKEN_BYTES);
    } else {
        snprintf(creds.password, sizeof(creds.password), "%s", password);
        creds.password_len = strlen(password);
    }
    CHECK(transport_start(&creds, NULL, NULL, &c->t) == ERR_OK);
    net_credentials_wipe(&creds);
    NetCommand conn = {.type = NET_CMD_CONNECT};
    snprintf(conn.data.connect.host, sizeof(conn.data.connect.host), "127.0.0.1");
    conn.data.connect.port = port;
    CHECK(transport_send(c->t, &conn) == ERR_OK);
}

// Another device of an already registered user: only name and token carry over.
static void client_second_device(Client *fresh, const Client *from, uint16_t port) {
    memset(fresh, 0, sizeof(*fresh));
    fresh->name = from->name;
    memcpy(fresh->token, from->token, PROTO_TOKEN_BYTES);
    fresh->has_token = from->has_token;
    client_connect(fresh, port, NET_AUTH_TOKEN, NULL);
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

// Pumps until `*counter` reaches `want` (or ~5 s pass).
static void pump_until(Client **clients, size_t n, const uint32_t *counter, uint32_t want) {
    for (int i = 0; i < 1000 && *counter < want; i++) {
        pump(clients, n, 1);
    }
}

static void send_cmd(Client *c, NetCommand *cmd) {
    CHECK(transport_send(c->t, cmd) == ERR_OK);
}

static const UserRecord *last_user(const Client *c, uint64_t user_id) {
    const UserRecord *found = NULL;
    for (uint32_t i = 0; i < c->user_count && i < MAX_RECORDS; i++) {
        if (c->users[i].user_id == user_id) {
            found = &c->users[i];
        }
    }
    return found;
}

static void send_link(Client *c, uint64_t link_id, ProtoDeviceLinkStep step, ByteSlice data) {
    NetCommand cmd = {0};
    CHECK(net_command_make_device_link(link_id, step, data, &cmd) == ERR_OK);
    send_cmd(c, &cmd);
}

// ===========================================================================
// Fixture: alice (two devices) and bob.
// ===========================================================================

typedef struct {
    LiveHub lh;
    Client alice;
    Client alice2;
    Client bob;
} Fixture;

static void fixture_start(Fixture *f) {
    memset(f, 0, sizeof(*f));
    live_hub_start(&f->lh);
    f->alice.name = "alice";
    f->bob.name = "bob";
    client_connect(&f->alice, f->lh.port, NET_AUTH_REGISTER, TEST_PASSWORD);
    client_connect(&f->bob, f->lh.port, NET_AUTH_REGISTER, TEST_PASSWORD);
    Client *both[2] = {&f->alice, &f->bob};
    pump_until(both, 2, &f->alice.welcome_count, 1);
    pump_until(both, 2, &f->bob.welcome_count, 1);
    CHECK(f->alice.has_token && f->bob.has_token);
    client_second_device(&f->alice2, &f->alice, f->lh.port);
    Client *all[3] = {&f->alice, &f->alice2, &f->bob};
    pump_until(all, 3, &f->alice2.welcome_count, 1);
    pump(all, 3, 20);
    CHECK(f->alice2.user_id == f->alice.user_id);
}

static void fixture_stop(Fixture *f) {
    client_stop(&f->alice);
    client_stop(&f->alice2);
    client_stop(&f->bob);
    live_hub_stop(&f->lh);
}

static void set_presence(Client *c, ProtoPresence presence) {
    NetCommand cmd = {.type = NET_CMD_SET_PRESENCE};
    cmd.data.set_presence.presence = presence;
    send_cmd(c, &cmd);
}

static void pump_until_presence(Fixture *f, ProtoPresence want) {
    Client *all[3] = {&f->alice, &f->alice2, &f->bob};
    for (int i = 0; i < 1000; i++) {
        const UserRecord *rec = last_user(&f->bob, f->alice.user_id);
        if (rec != NULL && rec->presence == want) {
            return;
        }
        pump(all, 3, 1);
    }
}

// ===========================================================================
// Tests
// ===========================================================================

static void test_multi_device_presence(Fixture *f) {
    // One device away, the other active: still online.
    set_presence(&f->alice, PROTO_PRESENCE_AWAY);
    Client *all[3] = {&f->alice, &f->alice2, &f->bob};
    pump(all, 3, 40);
    const UserRecord *rec = last_user(&f->bob, f->alice.user_id);
    CHECK(rec != NULL && rec->presence == PROTO_PRESENCE_ONLINE);
    // Both away: away.
    set_presence(&f->alice2, PROTO_PRESENCE_AWAY);
    pump_until_presence(f, PROTO_PRESENCE_AWAY);
    rec = last_user(&f->bob, f->alice.user_id);
    CHECK(rec != NULL && rec->presence == PROTO_PRESENCE_AWAY);
    // DND on any device wins.
    set_presence(&f->alice2, PROTO_PRESENCE_DND);
    pump_until_presence(f, PROTO_PRESENCE_DND);
    rec = last_user(&f->bob, f->alice.user_id);
    CHECK(rec != NULL && rec->presence == PROTO_PRESENCE_DND);
    set_presence(&f->alice, PROTO_PRESENCE_ONLINE);
    set_presence(&f->alice2, PROTO_PRESENCE_ONLINE);
    pump_until_presence(f, PROTO_PRESENCE_ONLINE);
    rec = last_user(&f->bob, f->alice.user_id);
    CHECK(rec != NULL && rec->presence == PROTO_PRESENCE_ONLINE);
}

static void test_user_groups(Fixture *f) {
    uint64_t ids[2] = {f->alice.user_id, f->bob.user_id};
    if (ids[0] > ids[1]) {
        ids[0] = f->bob.user_id;
        ids[1] = f->alice.user_id;
    }
    NetCommand cmd = {0};
    CHECK(net_command_make_user_group_set(0, false, str_from_cstr("design"), ids, 2, &cmd) == ERR_OK);
    send_cmd(&f->alice, &cmd);
    Client *all[3] = {&f->alice, &f->alice2, &f->bob};
    pump_until(all, 3, &f->bob.group_count, 1);
    CHECK(f->bob.group_count >= 1u && strcmp(f->bob.last_group_name, "design") == 0);
    CHECK(f->bob.last_group_members == 2u);
    CHECK(f->alice2.group_count >= 1u);  // Every session hears about it.
    // A second group with the same name is refused.
    uint32_t errors = f->bob.error_count;
    CHECK(net_command_make_user_group_set(0, false, str_from_cstr("design"), ids, 1, &cmd) == ERR_OK);
    send_cmd(&f->bob, &cmd);
    pump_until(all, 3, &f->bob.error_count, errors + 1u);
    CHECK(f->bob.error_count == errors + 1u);
    // Reserved names never reach the hub.
    CHECK(net_command_make_user_group_set(0, false, str_from_cstr("everyone"), ids, 2, &cmd) != ERR_OK);
}

static void test_mention_routing(Fixture *f) {
    Client *all[3] = {&f->alice, &f->alice2, &f->bob};
    for (int i = 0; i < 400 && (f->bob.general_id == 0 || f->alice.general_id == 0); i++) {
        pump(all, 3, 1);
    }
    CHECK(f->bob.general_id != 0);
    uint32_t alice_msgs = f->alice.message_count;
    uint32_t alice2_msgs = f->alice2.message_count;
    NetCommand cmd = {0};
    CHECK(net_command_make_send_text(f->bob.general_id, str_from_cstr("@alice can you review?"), &cmd) == ERR_OK);
    send_cmd(&f->bob, &cmd);
    CHECK(net_command_make_send_text(f->bob.general_id, str_from_cstr("lunch at noon"), &cmd) == ERR_OK);
    send_cmd(&f->bob, &cmd);
    pump_until(all, 3, &f->alice.message_count, alice_msgs + 2u);
    pump_until(all, 3, &f->alice2.message_count, alice2_msgs + 2u);
    // Both of alice's devices get both messages; each decides on its own
    // that exactly one mentions her. Bob's own message never counts.
    CHECK(f->alice.mention_count == 1u);
    CHECK(f->alice2.mention_count == 1u);
    CHECK(f->bob.mention_count == 0u);
}

static void test_device_link_relay(Fixture *f) {
    E2eeIdentity identity = {0};
    CHECK(e2ee_identity_generate(&identity) == ERR_OK);
    const uint64_t link_id = 0x1122334455667788ull;
    DeviceLink fresh = {0};     // alice2 plays the new device.
    DeviceLink existing = {0};  // alice holds the identity.
    uint8_t commitment[DLINK_KEY_BYTES];
    CHECK(dlink_request_begin(link_id, &fresh, commitment) == ERR_OK);
    uint32_t bob_links = f->bob.link_count;
    send_link(&f->alice2, link_id, PROTO_LINK_REQUEST, bytes_make(commitment, sizeof(commitment)));
    Client *all[3] = {&f->alice, &f->alice2, &f->bob};
    pump_until(all, 3, &f->alice.link_count, 1);
    CHECK(f->alice.last_link_step == PROTO_LINK_REQUEST && f->alice.last_link_id == link_id);

    uint8_t offer_pk[DLINK_KEY_BYTES];
    CHECK(dlink_offer_begin(link_id, f->alice.last_link_data, &existing, offer_pk) == ERR_OK);
    send_link(&f->alice, link_id, PROTO_LINK_OFFER, bytes_make(offer_pk, sizeof(offer_pk)));
    pump_until(all, 3, &f->alice2.link_count, 1);
    CHECK(f->alice2.last_link_step == PROTO_LINK_OFFER);

    uint8_t reveal_pk[DLINK_KEY_BYTES];
    CHECK(dlink_on_offer(&fresh, f->alice2.last_link_data, reveal_pk) == ERR_OK);
    send_link(&f->alice2, link_id, PROTO_LINK_REVEAL, bytes_make(reveal_pk, sizeof(reveal_pk)));
    pump_until(all, 3, &f->alice.link_count, 2);
    CHECK(f->alice.last_link_step == PROTO_LINK_REVEAL);
    CHECK(dlink_on_reveal(&existing, f->alice.last_link_data) == ERR_OK);
    CHECK(fresh.sas == existing.sas);  // What both people compare.

    uint8_t payload[DLINK_PAYLOAD_BYTES];
    CHECK(dlink_seal_identity(&existing, &identity, payload) == ERR_OK);
    send_link(&f->alice, link_id, PROTO_LINK_PAYLOAD, bytes_make(payload, sizeof(payload)));
    pump_until(all, 3, &f->alice2.link_count, 2);
    CHECK(f->alice2.last_link_step == PROTO_LINK_PAYLOAD);
    E2eeIdentity received = {0};
    CHECK(dlink_open_identity(&fresh, bytes_make(f->alice2.last_link_data, f->alice2.last_link_len), &received) ==
          ERR_OK);
    CHECK(memcmp(received.x25519_sk, identity.x25519_sk, sizeof(identity.x25519_sk)) == 0);
    pump(all, 3, 20);
    CHECK(f->bob.link_count == bob_links);  // Never another account's business.

    // Bob cannot inject into alice's (finished or live) link.
    send_link(&f->bob, link_id, PROTO_LINK_OFFER, bytes_make(offer_pk, sizeof(offer_pk)));
    uint32_t alice2_links = f->alice2.link_count;
    pump(all, 3, 30);
    CHECK(f->alice2.link_count == alice2_links);
    dlink_wipe(&fresh);
    dlink_wipe(&existing);
    crypto_wipe(&identity, sizeof(identity));
    crypto_wipe(&received, sizeof(received));
}

static void test_key_backup(Fixture *f) {
    E2eeIdentity identity = {0};
    CHECK(e2ee_identity_generate(&identity) == ERR_OK);
    char key[DLINK_RECOVERY_KEY_CHARS];
    dlink_recovery_key_generate(key);
    uint8_t blob[DLINK_BACKUP_BYTES];
    CHECK(dlink_backup_seal(&identity, str_from_cstr(key), E2EE_KDF_MIN, blob) == ERR_OK);
    NetCommand cmd = {0};
    CHECK(net_command_make_key_backup(PROTO_KEY_BACKUP_PUT, bytes_make(blob, sizeof(blob)), &cmd) == ERR_OK);
    send_cmd(&f->alice, &cmd);
    Client *all[3] = {&f->alice, &f->alice2, &f->bob};
    pump(all, 3, 30);
    // Another device fetches it and opens it with the key.
    CHECK(net_command_make_key_backup(PROTO_KEY_BACKUP_GET, (ByteSlice){0}, &cmd) == ERR_OK);
    uint32_t before = f->alice2.backup_count;
    send_cmd(&f->alice2, &cmd);
    pump_until(all, 3, &f->alice2.backup_count, before + 1u);
    CHECK(f->alice2.has_backup && f->alice2.backup_len == sizeof(blob));
    E2eeIdentity restored = {0};
    CHECK(dlink_backup_open(bytes_make(f->alice2.backup_blob, f->alice2.backup_len), str_from_cstr(key),
                            &restored) == ERR_OK);
    CHECK(memcmp(restored.ed25519_sk, identity.ed25519_sk, sizeof(identity.ed25519_sk)) == 0);
    // Bob has none.
    before = f->bob.backup_count;
    CHECK(net_command_make_key_backup(PROTO_KEY_BACKUP_GET, (ByteSlice){0}, &cmd) == ERR_OK);
    send_cmd(&f->bob, &cmd);
    pump_until(all, 3, &f->bob.backup_count, before + 1u);
    CHECK(!f->bob.has_backup);
    crypto_wipe(&identity, sizeof(identity));
    crypto_wipe(&restored, sizeof(restored));
}

static int64_t wall_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

static void test_status_expiry(Fixture *f) {
    ProfileExtras extras = {0};
    extras.status_emoji = str_from_cstr("palm_tree");
    extras.status_expires_at_ms = wall_ms() + 600;
    NetCommand cmd = {0};
    CHECK(net_command_make_set_profile_ex(str_from_cstr("Alice"), str_from_cstr("on holiday"), str_from_cstr(""),
                                          &extras, &cmd) == ERR_OK);
    uint32_t before = f->bob.profile_count;
    send_cmd(&f->alice, &cmd);
    Client *all[3] = {&f->alice, &f->alice2, &f->bob};
    pump_until(all, 3, &f->bob.profile_count, before + 1u);
    CHECK(f->bob.last_profile_user == f->alice.user_id);
    CHECK(strcmp(f->bob.last_status_emoji, "palm_tree") == 0 && strcmp(f->bob.last_status, "on holiday") == 0);
    // The hub clears it at the expiry time, with no traffic to wake it.
    pump_until(all, 3, &f->bob.profile_count, before + 2u);
    CHECK(f->bob.profile_count == before + 2u);
    CHECK(f->bob.last_status_emoji[0] == '\0' && f->bob.last_status[0] == '\0');
}

static void test_change_password(Fixture *f) {
    uint8_t old_token[PROTO_TOKEN_BYTES];
    memcpy(old_token, f->alice2.token, PROTO_TOKEN_BYTES);
    NetCommand cmd = {0};
    CHECK(net_command_make_change_password(str_from_cstr(TEST_PASSWORD), str_from_cstr(NEW_PASSWORD), &cmd) ==
          ERR_OK);
    uint32_t drops = f->alice2.disconnect_count;
    send_cmd(&f->alice, &cmd);
    Client *all[3] = {&f->alice, &f->alice2, &f->bob};
    pump_until(all, 3, &f->alice.password_changed_count, 1);
    CHECK(f->alice.password_changed_count == 1u);
    CHECK(memcmp(f->alice.token, old_token, PROTO_TOKEN_BYTES) != 0);
    // The other device is signed out...
    pump_until(all, 3, &f->alice2.disconnect_count, drops + 1u);
    CHECK(f->alice2.disconnect_count > drops);
    client_stop(&f->alice2);
    // ...and its token no longer works.
    Client stale = {0};
    stale.name = "alice";
    memcpy(stale.token, old_token, PROTO_TOKEN_BYTES);
    client_connect(&stale, f->lh.port, NET_AUTH_TOKEN, NULL);
    Client *one[1] = {&stale};
    pump_until(one, 1, &stale.auth_failed_count, 1);
    CHECK(stale.auth_failed_count >= 1u && stale.welcome_count == 0u);
    client_stop(&stale);
    // The new password signs in; the old one does not.
    Client fresh = {0};
    fresh.name = "alice";
    client_connect(&fresh, f->lh.port, NET_AUTH_LOGIN, NEW_PASSWORD);
    one[0] = &fresh;
    pump_until(one, 1, &fresh.welcome_count, 1);
    CHECK(fresh.welcome_count == 1u);
    client_stop(&fresh);
    Client wrong = {0};
    wrong.name = "alice";
    client_connect(&wrong, f->lh.port, NET_AUTH_LOGIN, TEST_PASSWORD);
    one[0] = &wrong;
    pump_until(one, 1, &wrong.auth_failed_count, 1);
    CHECK(wrong.welcome_count == 0u);
    client_stop(&wrong);
}

// Signs in with the password and answers the 2FA challenge.
static uint32_t login_with_2fa(Fixture *f, uint32_t code, const char *recovery) {
    Client c = {0};
    c.name = "alice";
    client_connect(&c, f->lh.port, NET_AUTH_LOGIN, NEW_PASSWORD);
    Client *one[1] = {&c};
    pump_until(one, 1, &c.challenge_count, 1);
    CHECK(c.challenge_count == 1u && c.welcome_count == 0u);  // No WELCOME before the second factor.
    NetCommand cmd = {0};
    CHECK(net_command_make_totp_verify(code, str_from_cstr(recovery), &cmd) == ERR_OK);
    send_cmd(&c, &cmd);
    for (int i = 0; i < 1000 && c.welcome_count == 0 && c.challenge_count < 2u; i++) {
        pump(one, 1, 1);
    }
    uint32_t welcomes = c.welcome_count;
    client_stop(&c);
    return welcomes;
}

static void test_totp_2fa(Fixture *f) {
    if (!totp_is_available()) {
        printf("part15: no OpenSSL in this build, 2FA steps skipped\n");
        return;
    }
    NetCommand cmd = {0};
    CHECK(net_command_make_totp(PROTO_TOTP_BEGIN, str_from_cstr(NEW_PASSWORD), 0, &cmd) == ERR_OK);
    send_cmd(&f->alice, &cmd);
    Client *all[2] = {&f->alice, &f->bob};
    pump_until(all, 2, &f->alice.totp_count, 1);
    CHECK(f->alice.totp_state == PROTO_TOTP_STATE_PENDING);
    uint64_t step = totp_step_at(wall_ms() / 1000);
    uint32_t code = 0;
    CHECK(totp_code(f->alice.totp_secret, step, &code) == ERR_OK);
    CHECK(net_command_make_totp(PROTO_TOTP_CONFIRM, str_from_cstr(""), code, &cmd) == ERR_OK);
    send_cmd(&f->alice, &cmd);
    pump_until(all, 2, &f->alice.totp_count, 2);
    CHECK(f->alice.totp_state == PROTO_TOTP_STATE_ENABLED);
    CHECK(f->alice.recovery_count == PROTO_TOTP_RECOVERY_CODES);

    // The code used to confirm cannot be replayed to sign in; the next step's can.
    CHECK(login_with_2fa(f, code, "") == 0u);
    uint32_t next = 0;
    CHECK(totp_code(f->alice.totp_secret, step + 1u, &next) == ERR_OK);
    CHECK(login_with_2fa(f, next, "") == 1u);

    // A recovery code works once.
    char recovery[RESET_CODE_CHARS + 1];
    memcpy(recovery, f->alice.recovery_codes[0], RESET_CODE_CHARS);
    recovery[RESET_CODE_CHARS] = '\0';
    CHECK(login_with_2fa(f, 0, recovery) == 1u);
    CHECK(login_with_2fa(f, 0, recovery) == 0u);
    pump(all, 2, 10);
    crypto_wipe(f->alice.totp_secret, sizeof(f->alice.totp_secret));
    crypto_wipe(f->alice.recovery_codes, sizeof(f->alice.recovery_codes));
}

static void test_delete_account(Fixture *f) {
    Client carol = {0};
    carol.name = "carol";
    client_connect(&carol, f->lh.port, NET_AUTH_REGISTER, TEST_PASSWORD);
    Client *all[3] = {&carol, &f->alice, &f->bob};
    pump_until(all, 3, &carol.welcome_count, 1);
    uint64_t carol_id = carol.user_id;
    NetCommand cmd = {0};
    CHECK(net_command_make_delete_account(str_from_cstr("wrong password"), &cmd) == ERR_OK);
    send_cmd(&carol, &cmd);
    pump_until(all, 3, &carol.auth_failed_count, 1);
    CHECK(carol.account_deleted_count == 0u);
    CHECK(net_command_make_delete_account(str_from_cstr(TEST_PASSWORD), &cmd) == ERR_OK);
    send_cmd(&carol, &cmd);
    pump_until(all, 3, &carol.account_deleted_count, 1);
    CHECK(carol.account_deleted_count == 1u);
    for (int i = 0; i < 1000; i++) {
        const UserRecord *rec = last_user(&f->bob, carol_id);
        if (rec != NULL && rec->is_deactivated) {
            break;
        }
        pump(all, 3, 1);
    }
    const UserRecord *rec = last_user(&f->bob, carol_id);
    CHECK(rec != NULL && rec->is_deactivated && rec->presence == PROTO_PRESENCE_OFFLINE);
    client_stop(&carol);
    // The name stays taken, and the password no longer signs in.
    Client again = {0};
    again.name = "carol";
    client_connect(&again, f->lh.port, NET_AUTH_LOGIN, TEST_PASSWORD);
    Client *one[1] = {&again};
    pump_until(one, 1, &again.error_count, 1);
    CHECK(again.welcome_count == 0u);
    client_stop(&again);
}

static void test_part15(void) {
    Fixture f;
    fixture_start(&f);
    test_multi_device_presence(&f);
    test_user_groups(&f);
    test_mention_routing(&f);
    test_device_link_relay(&f);
    test_key_backup(&f);
    test_status_expiry(&f);
    test_change_password(&f);
    test_totp_2fa(&f);
    test_delete_account(&f);
    fixture_stop(&f);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_part15);
    return test_finish("part15");
}
