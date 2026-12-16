// Integration tests: a real hub on localhost with real client transports.
//
//   * Session tokens: first login issues one; reclaiming a name requires it.
//   * Authorization: non-members cannot post, sync or invite.
//   * Load: 50 concurrent clients posting to 5 channels; every client must see
//     every channel in the same, strictly increasing order with no gaps.
//   * Backfill: a client offline for a while gets exactly the missed messages
//     on reconnect, with no duplicates. Set CLACK_BACKFILL_GAP_S=60 to run
//     the full 60-second scenario from the plan (default: 1 s).
//   * Rate limiting, presence, and hostile raw-socket clients.
//   * Attachments (Part 3): upload/download over the data link, digest
//     verification, proof of possession and membership-based access.
//   * Accounts and profiles (Part 5): register/login with passwords, signed
//     expiring tokens (tampered and expired ones are refused), lockout after
//     repeated wrong passwords, sign-out revocation, hub identity pinning,
//     live profile updates, and avatar cache invalidation by content digest
//     (unchanged avatars keep their digest; metadata is stripped).

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "core/bigbuf.h"
#include "core/emoji_data.h"
#include "crypto/crypto.h"
#include "crypto/media_crypto.h"
#include "hub.h"
#include "media/avatar.h"
#include "net/call_wire.h"
#include "net/link.h"
#include "net/transport.h"
#include "test_util.h"

#define WAIT_TIMEOUT_MS   60000
#define MAX_TRACKED       8u
#define LOAD_CLIENTS      50u
#define LOAD_CHANNELS     5u
#define LOAD_PER_CHANNEL  10u   // Messages each client posts to each channel.
#define BACKFILL_MESSAGES 600u  // More than two SYNC pages.
// Every test account uses this password unless a test says otherwise.
#define TEST_PASSWORD     "correct horse battery"

// ===========================================================================
// Hub runner
// ===========================================================================

typedef struct {
    Hub *hub;
    pthread_t thread;
    uint16_t port;
    char blob_dir[256];
    int64_t session_ttl_ms;  // 0 = the hub default; set before runner_start.
    const char *db_path;     // NULL = in memory; a file survives a restart.
} HubRunner;

static void *hub_thread_main(void *arg) {
    hub_run(arg);
    return NULL;
}

// Every hub gets a fresh, private blob directory under $TMPDIR.
static bool runner_make_blob_dir(HubRunner *r) {
    const char *tmp = getenv("TMPDIR");
    int n = snprintf(r->blob_dir, sizeof(r->blob_dir), "%s/clack-test-blobs-XXXXXX",
                     (tmp != NULL && tmp[0] != '\0') ? tmp : "/tmp");
    return n > 0 && (size_t)n < sizeof(r->blob_dir) && mkdtemp(r->blob_dir) != NULL;
}

static void runner_remove_blob_dir(HubRunner *r) {
    char cmd[400];
    // Only ever a directory this test created with mkdtemp.
    int n = snprintf(cmd, sizeof(cmd), "rm -rf '%s'", r->blob_dir);
    if (n > 0 && (size_t)n < sizeof(cmd) && strstr(r->blob_dir, "clack-test-blobs-") != NULL) {
        int ignored = system(cmd);
        (void)ignored;
    }
}

static bool runner_start(HubRunner *r, uint32_t burst, uint32_t per_second) {
    if (!runner_make_blob_dir(r)) {
        return false;
    }
    HubConfig config = {0};
    config.port = 0;
    config.is_loopback_only = true;
    config.db_path = (r->db_path != NULL) ? r->db_path : ":memory:";
    config.blob_dir = r->blob_dir;
    config.live.user_rate.burst = burst;
    config.live.user_rate.per_second = per_second;
    // Cheap Argon2id and no registration throttle: tests create many accounts.
    config.password_cost = AUTH_COST_MIN;
    config.session_ttl_ms = r->session_ttl_ms;
    config.live.register_rate.burst = 1000;
    config.live.register_rate.per_second = 1000;
    if (hub_create(&config, &r->hub) != ERR_OK) {
        return false;
    }
    r->port = hub_port(r->hub);
    return pthread_create(&r->thread, NULL, hub_thread_main, r->hub) == 0;
}

static void runner_stop(HubRunner *r) {
    hub_request_stop(r->hub);
    pthread_join(r->thread, NULL);
    hub_destroy(&r->hub);
    runner_remove_blob_dir(r);
}

// ===========================================================================
// Client harness (mirrors the app's sync/dedupe rules)
// ===========================================================================

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    uint64_t last_id;   // Dedupe watermark: ids <= this are duplicates.
    bool is_syncing;
    bool is_synced;
    uint32_t received;
    uint32_t duplicates;
    uint64_t order_hash;  // Fingerprint of the id sequence.
    bool is_dm;
    uint64_t dm_user_ids[2];
} Tracked;

typedef struct {
    Transport *transport;
    char name[PROTO_MAX_NAME_BYTES + 1];
    uint64_t user_id;
    bool has_token;
    uint8_t token[PROTO_TOKEN_BYTES];
    // Part 5: how to sign in when there is no token.
    char password[PASSWORD_MAX_BYTES + 1];
    bool is_registered;       // LOGIN instead of REGISTER.
    bool has_reset_code;      // RESET with this code (wins over the rest).
    char reset_code[RESET_CODE_CHARS + 1];
    bool has_identity;        // The hub key pinned on first contact.
    uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES];
    uint32_t new_identities;  // SECURED events that reported a first-use key.
    ErrCode last_disconnect_reason;
    // Profiles: the last one seen for watch_profile_id.
    uint64_t watch_profile_id;
    uint32_t profiles_seen;
    uint64_t profile_rev;
    char display_name[PROFILE_MAX_DISPLAY_NAME_BYTES + 1];
    char status[PROFILE_MAX_STATUS_BYTES + 1];
    AvatarPair avatar;
    Tracked channels[MAX_TRACKED];
    size_t channel_count;
    uint32_t error_count;
    ErrCode last_error;
    uint32_t rate_limited;
    uint32_t disconnects;
    bool last_will_retry;
    uint64_t watch_user_id;  // Presence of this user is tracked below.
    int watch_online;        // -1 unknown, 0 offline, 1 online.
    // Attachments.
    uint32_t uploads_done;
    uint32_t uploads_failed;
    ErrCode last_upload_error;
    uint32_t attachments_seen;
    Attachment last_attachment;
    uint32_t fetches_done;
    uint32_t fetches_failed;
    ErrCode last_fetch_error;
    uint8_t *fetched;  // Last fetched blob (owned).
    uint64_t fetched_size;
    uint64_t last_message_id;
    // Emoji (Part 4).
    uint32_t emotes_seen;
    uint64_t last_emote_id;
    uint32_t reactions_seen;
    uint32_t reactions_active;  // Events with is_active, minus removals.
    uint64_t last_reaction_seq;
    char last_reaction_name[PROTO_MAX_NAME_BYTES + 1];
    bool last_reaction_active;
    // Calls (Part 6).
    uint32_t call_rings;
    uint32_t call_answered;
    uint32_t call_ended;
    uint32_t call_states;
    uint64_t call_id;
    uint64_t call_caller_id;
    bool call_relay_only;
    uint32_t call_peer_ip_be;
    uint16_t call_peer_udp_port;
    uint16_t call_relay_udp_port;
    uint8_t call_peer_pubkey[PROTO_KEY_BYTES];
    uint8_t call_relay_token[PROTO_RELAY_TOKEN_BYTES];
    bool call_peer_muted;
    ProtoCallEndReason call_end_reason;
    // Optimistic send ACK (Part 7).
    uint32_t acks_seen;
    uint64_t last_ack_nonce;
    uint64_t last_ack_message_id;
    uint64_t last_ack_channel_id;
} Client;

static int64_t now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void sleep_ms(long ms) {
    struct timespec ts = {.tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

static void client_command(Client *c, NetCommand *cmd) {
    // A full command queue is back-pressure, not an error: retry.
    while (transport_send(c->transport, cmd) == ERR_QUEUE_FULL) {
        sleep_ms(1);
    }
}

static Tracked *client_channel(Client *c, uint64_t id) {
    for (size_t i = 0; i < c->channel_count; i++) {
        if (c->channels[i].id == id) {
            return &c->channels[i];
        }
    }
    return NULL;
}

static Tracked *client_channel_named(Client *c, const char *name) {
    for (size_t i = 0; i < c->channel_count; i++) {
        if (strcmp(c->channels[i].name, name) == 0) {
            return &c->channels[i];
        }
    }
    return NULL;
}

static void client_sync(Client *c, Tracked *ch, uint64_t after_id) {
    NetCommand cmd = {0};
    cmd.type = NET_CMD_SYNC;
    cmd.data.sync.channel_id = ch->id;
    cmd.data.sync.after_id = after_id;
    ch->is_syncing = true;
    client_command(c, &cmd);
}

static void client_on_channel(Client *c, const NetEvent *evt) {
    Tracked *ch = client_channel(c, evt->data.channel.channel_id);
    if (ch == NULL && c->channel_count < MAX_TRACKED) {
        ch = &c->channels[c->channel_count++];
        ch->id = evt->data.channel.channel_id;
        memcpy(ch->name, evt->data.channel.name, sizeof(ch->name));
        ch->is_dm = evt->data.channel.is_dm;
        ch->dm_user_ids[0] = evt->data.channel.dm_user_ids[0];
        ch->dm_user_ids[1] = evt->data.channel.dm_user_ids[1];
    }
    // At most one sync in flight per channel (same rule as the app).
    if (ch != NULL && !ch->is_syncing) {
        client_sync(c, ch, ch->last_id);
    }
}

static void client_on_message(Client *c, const NetEvent *evt) {
    Tracked *ch = client_channel(c, evt->data.message.channel_id);
    if (ch == NULL) {
        return;
    }
    if (evt->data.message.has_attachment) {
        c->attachments_seen++;
        c->last_attachment = evt->data.message.attachment;
    }
    uint64_t id = evt->data.message.message_id;
    if (id <= ch->last_id) {
        ch->duplicates++;
        return;
    }
    ch->last_id = id;
    c->last_message_id = id;
    ch->received++;
    ch->order_hash = (ch->order_hash ^ id) * 1099511628211ull;  // FNV-1a step.
}

static void client_on_sync_done(Client *c, const NetEvent *evt) {
    Tracked *ch = client_channel(c, evt->data.sync_done.channel_id);
    if (ch == NULL) {
        return;
    }
    if (evt->data.sync_done.has_more) {
        client_sync(c, ch, evt->data.sync_done.up_to_id);
    } else {
        ch->is_syncing = false;
        ch->is_synced = true;
    }
}

static void client_on_disconnect(Client *c, const NetEvent *evt) {
    c->disconnects++;
    c->last_will_retry = evt->data.disconnected.will_retry;
    c->last_disconnect_reason = evt->data.disconnected.reason;
    for (size_t i = 0; i < c->channel_count; i++) {
        c->channels[i].is_syncing = false;
        c->channels[i].is_synced = false;
    }
}

static void client_on_secured(Client *c, const NetEvent *evt) {
    if (evt->data.secured.is_new_identity) {
        c->new_identities++;
        c->has_identity = true;
        memcpy(c->identity, evt->data.secured.identity, sizeof(c->identity));
    }
}

static void client_on_profile(Client *c, const NetEvent *evt) {
    if (evt->data.profile.user_id != c->watch_profile_id) {
        return;
    }
    c->profiles_seen++;
    c->profile_rev = evt->data.profile.revision;
    memcpy(c->display_name, evt->data.profile.display_name, sizeof(c->display_name));
    memcpy(c->status, evt->data.profile.status, sizeof(c->status));
    c->avatar = evt->data.profile.avatar;
}

static void client_on_event(Client *c, NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_WELCOME:
        c->user_id = evt->data.welcome.user_id;
        c->is_registered = true;
        if (evt->data.welcome.has_new_token) {
            memcpy(c->token, evt->data.welcome.token, sizeof(c->token));
            c->has_token = true;
        }
        break;
    case NET_EVT_SECURED:      client_on_secured(c, evt); break;
    case NET_EVT_PROFILE:      client_on_profile(c, evt); break;
    case NET_EVT_CALL_RING:
        c->call_rings++;
        c->call_id = evt->data.call_ring.call_id;
        c->call_caller_id = evt->data.call_ring.caller_id;
        c->call_relay_only = evt->data.call_ring.relay_only;
        c->call_peer_ip_be = evt->data.call_ring.peer_ip_be;
        c->call_peer_udp_port = evt->data.call_ring.peer_udp_port;
        c->call_relay_udp_port = evt->data.call_ring.relay_udp_port;
        memcpy(c->call_peer_pubkey, evt->data.call_ring.media_pubkey, PROTO_KEY_BYTES);
        memcpy(c->call_relay_token, evt->data.call_ring.relay_token, PROTO_RELAY_TOKEN_BYTES);
        break;
    case NET_EVT_CALL_ANSWERED:
        c->call_answered++;
        c->call_id = evt->data.call_answered.call_id;
        c->call_relay_only = evt->data.call_answered.relay_only;
        c->call_peer_ip_be = evt->data.call_answered.peer_ip_be;
        c->call_peer_udp_port = evt->data.call_answered.peer_udp_port;
        c->call_relay_udp_port = evt->data.call_answered.relay_udp_port;
        memcpy(c->call_peer_pubkey, evt->data.call_answered.media_pubkey, PROTO_KEY_BYTES);
        memcpy(c->call_relay_token, evt->data.call_answered.relay_token, PROTO_RELAY_TOKEN_BYTES);
        break;
    case NET_EVT_CALL_ENDED:
        c->call_ended++;
        c->call_end_reason = evt->data.call_ended.reason;
        break;
    case NET_EVT_CALL_STATE:
        c->call_states++;
        c->call_peer_muted = evt->data.call_state.is_muted;
        break;
    case NET_EVT_MESSAGE_ACK:
        c->acks_seen++;
        c->last_ack_nonce = evt->data.message_ack.client_nonce;
        c->last_ack_message_id = evt->data.message_ack.message_id;
        c->last_ack_channel_id = evt->data.message_ack.channel_id;
        break;
    case NET_EVT_IDENTITY_KEY:
    case NET_EVT_E2EE_MESSAGE:
    case NET_EVT_MEMBER_LEFT:
    case NET_EVT_SENDER_KEY:
    case NET_EVT_WORKSPACE_INFO:
    case NET_EVT_INVITE_LINK:
    case NET_EVT_INVITE_LIST_DONE:
    case NET_EVT_PIN_UPDATE:
    case NET_EVT_TYPING:
    case NET_EVT_READ_CURSOR:
    case NET_EVT_SCHEDULED_ITEM:
    case NET_EVT_SCHEDULED_LIST_DONE:
    case NET_EVT_USER_GROUP:
    case NET_EVT_PASSWORD_CHANGED:
    case NET_EVT_ACCOUNT_DELETED:
    case NET_EVT_TOTP:
    case NET_EVT_TOTP_CHALLENGE:
    case NET_EVT_KEY_BACKUP:
    case NET_EVT_CHANNEL_DIRECTORY:
    case NET_EVT_CHANNEL_LIST_DONE:
    case NET_EVT_HUDDLE_PARTICIPANTS:
    case NET_EVT_HUDDLE_STATE:
    case NET_EVT_HUDDLE_KEY:
    case NET_EVT_CHANNEL_REMOVED:
    case NET_EVT_DOC_OP:
    case NET_EVT_DOC_SYNC_DONE:
    case NET_EVT_SIDEBAR_SYNC:
    case NET_EVT_BACKFILL_DONE:
    case NET_EVT_BLOB_QUOTA:
    case NET_EVT_DEVICE_LINK:
    case NET_EVT_BOOKMARK_SYNC:
        break;
    case NET_EVT_USER:
        if (evt->data.user.user_id == c->watch_user_id) {
            c->watch_online = evt->data.user.is_online ? 1 : 0;
        }
        break;
    case NET_EVT_CHANNEL:      client_on_channel(c, evt); break;
    case NET_EVT_MESSAGE:      client_on_message(c, evt); break;
    case NET_EVT_SYNC_DONE:    client_on_sync_done(c, evt); break;
    case NET_EVT_DISCONNECTED: client_on_disconnect(c, evt); break;
    case NET_EVT_SERVER_ERROR:
        c->error_count++;
        c->last_error = evt->data.server_error.code;
        c->rate_limited += (evt->data.server_error.code == ERR_RATE_LIMITED) ? 1u : 0u;
        break;
    case NET_EVT_UPLOAD_DONE:
        c->uploads_done++;
        break;
    case NET_EVT_UPLOAD_FAILED:
        c->uploads_failed++;
        c->last_upload_error = evt->data.transfer.reason;
        break;
    case NET_EVT_BLOB_FETCHED:
        bigbuf_free(c->fetched);
        c->fetched = evt->data.blob.bytes;  // Take ownership.
        c->fetched_size = evt->data.blob.size;
        evt->data.blob.bytes = NULL;
        c->fetches_done++;
        break;
    case NET_EVT_BLOB_FAILED:
        c->fetches_failed++;
        c->last_fetch_error = evt->data.transfer.reason;
        break;
    case NET_EVT_EMOTE:
        c->emotes_seen++;
        c->last_emote_id = evt->data.emote.emote_id;
        break;
    case NET_EVT_REACTION:
        c->reactions_seen++;
        c->last_reaction_seq = evt->data.reaction.seq;
        c->last_reaction_active = evt->data.reaction.is_active;
        memcpy(c->last_reaction_name, evt->data.reaction.name, sizeof(c->last_reaction_name));
        if (evt->data.reaction.is_active) {
            c->reactions_active++;
        } else if (c->reactions_active > 0) {
            c->reactions_active--;
        }
        break;
    case NET_EVT_MEMBER:
    case NET_EVT_SEND_FAILED:
    case NET_EVT_TRANSFER_PROGRESS:
    case NET_EVT_ADMIN_RESULT:
    case NET_EVT_ADMIN_USER:
    case NET_EVT_ADMIN_AUDIT:
    case NET_EVT_ADMIN_REPORT:
    case NET_EVT_ADMIN_STATS:
    case NET_EVT_ADMIN_LIST_DONE:
    case NET_EVT_MODERATION:
        break;
    }
}

static void client_pump(Client *c) {
    NetEvent evt = {0};
    while (c->transport != NULL && transport_poll_event(c->transport, &evt)) {
        client_on_event(c, &evt);
        net_event_release(&evt);
    }
}

// Token if we have one, else LOGIN (known account) or REGISTER (new one).
static void client_connect(Client *c, uint16_t port) {
    NetCredentials creds = {0};
    snprintf(creds.user_name, sizeof(creds.user_name), "%s", c->name);
    if (c->has_reset_code) {
        creds.method = NET_AUTH_RESET;
        memcpy(creds.reset_code, c->reset_code, RESET_CODE_CHARS);
        creds.password_len = strlen(c->password);
        memcpy(creds.password, c->password, creds.password_len);
    } else if (c->has_token) {
        creds.method = NET_AUTH_TOKEN;
        memcpy(creds.token, c->token, sizeof(creds.token));
    } else {
        creds.method = c->is_registered ? NET_AUTH_LOGIN : NET_AUTH_REGISTER;
        creds.password_len = strlen(c->password);
        memcpy(creds.password, c->password, creds.password_len);
    }
    creds.has_pinned_identity = c->has_identity;
    memcpy(creds.pinned_identity, c->identity, sizeof(creds.pinned_identity));
    CHECK(transport_start(&creds, NULL, NULL, &c->transport) == ERR_OK);
    net_credentials_wipe(&creds);
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CONNECT;
    snprintf(cmd.data.connect.host, sizeof(cmd.data.connect.host), "127.0.0.1");
    cmd.data.connect.port = port;
    client_command(c, &cmd);
}

static void client_init(Client *c, const char *name) {
    memset(c, 0, sizeof(*c));
    snprintf(c->name, sizeof(c->name), "%s", name);
    snprintf(c->password, sizeof(c->password), "%s", TEST_PASSWORD);
    c->watch_online = -1;
}

static void client_stop(Client *c) {
    transport_stop(&c->transport);
    bigbuf_free(c->fetched);
    c->fetched = NULL;
}

static void client_send(Client *c, uint64_t channel_id, const char *text) {
    NetCommand cmd = {0};
    CHECK(net_command_make_send_text(channel_id, str_from_cstr(text), &cmd) == ERR_OK);
    client_command(c, &cmd);
}

static void client_create_channel(Client *c, const char *name) {
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CREATE_CHANNEL;
    snprintf(cmd.data.create_channel.name, sizeof(cmd.data.create_channel.name), "%s", name);
    client_command(c, &cmd);
}

static void client_invite(Client *c, uint64_t channel_id, const char *user) {
    NetCommand cmd = {0};
    cmd.type = NET_CMD_INVITE;
    cmd.data.invite.channel_id = channel_id;
    snprintf(cmd.data.invite.user_name, sizeof(cmd.data.invite.user_name), "%s", user);
    client_command(c, &cmd);
}

// Pumps every client until cond() holds or the timeout expires.
typedef bool (*Cond)(Client *clients, size_t count, const void *arg);

static bool wait_for(Client *clients, size_t count, Cond cond, const void *arg) {
    int64_t deadline = now_ms() + WAIT_TIMEOUT_MS;
    while (now_ms() < deadline) {
        for (size_t i = 0; i < count; i++) {
            client_pump(&clients[i]);
        }
        if (cond(clients, count, arg)) {
            return true;
        }
        sleep_ms(1);
    }
    return false;
}

static bool cond_all_welcomed(Client *cs, size_t n, const void *arg) {
    (void)arg;
    for (size_t i = 0; i < n; i++) {
        if (cs[i].user_id == 0) {
            return false;
        }
    }
    return true;
}

// arg: const size_t * = channels every client must have, all synced.
static bool cond_all_synced(Client *cs, size_t n, const void *arg) {
    size_t want = *(const size_t *)arg;
    for (size_t i = 0; i < n; i++) {
        if (cs[i].channel_count < want) {
            return false;
        }
        for (size_t k = 0; k < cs[i].channel_count; k++) {
            if (!cs[i].channels[k].is_synced) {
                return false;
            }
        }
    }
    return true;
}

static bool cond_error_count(Client *cs, size_t n, const void *arg) {
    (void)n;
    return cs[0].error_count >= *(const uint32_t *)arg;
}

static bool cond_disconnected(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    return cs[0].disconnects > 0;
}

// ===========================================================================
// Tests
// ===========================================================================

static bool cond_refused_or_welcomed(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    return cs[0].user_id != 0 || (cs[0].disconnects > 0 && !cs[0].last_will_retry);
}

// Connects a client and waits until it is welcomed or refused for good.
static void attempt(Client *c, uint16_t port) {
    client_connect(c, port);
    CHECK(wait_for(c, 1, cond_refused_or_welcomed, NULL));
}

// One sign-in attempt with these credentials; returns the refusal (ERR_OK
// when welcomed). Copies token and pin back so later attempts can use them.
static ErrCode try_sign_in(uint16_t port, const char *name, const char *password, bool is_register,
                           Client *keep) {
    Client c = {0};
    client_init(&c, name);
    snprintf(c.password, sizeof(c.password), "%s", password);
    c.is_registered = !is_register;
    client_connect(&c, port);
    CHECK(wait_for(&c, 1, cond_refused_or_welcomed, NULL));
    ErrCode result = (c.user_id != 0) ? ERR_OK : c.last_error;
    if (keep != NULL) {
        *keep = c;
        keep->transport = NULL;
    }
    client_stop(&c);
    return result;
}

static void test_register_and_login(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client alice = {0};
    CHECK(try_sign_in(hub.port, "alice", TEST_PASSWORD, true, &alice) == ERR_OK);
    CHECK(alice.has_token && alice.user_id != 0);  // REGISTER issued a session token.
    CHECK(alice.new_identities == 1);              // First contact: the hub key was reported for pinning.

    // The name is taken; registering it again never touches the account.
    CHECK(try_sign_in(hub.port, "alice", "another password", true, NULL) == ERR_NAME_TAKEN);
    // Wrong password and unknown account get the same answer.
    CHECK(try_sign_in(hub.port, "alice", "wrong password!", false, NULL) == ERR_AUTH_FAILED);
    CHECK(try_sign_in(hub.port, "nobody", TEST_PASSWORD, false, NULL) == ERR_AUTH_FAILED);
    // The right password signs in as the same account, with a fresh token.
    Client again = {0};
    CHECK(try_sign_in(hub.port, "alice", TEST_PASSWORD, false, &again) == ERR_OK);
    CHECK(again.user_id == alice.user_id && again.has_token);
    CHECK(memcmp(again.token, alice.token, PROTO_TOKEN_BYTES) != 0);

    // A forged token is refused.
    Client forger = {0};
    client_init(&forger, "alice");
    forger.has_token = true;
    crypto_random_bytes(forger.token, sizeof(forger.token));
    attempt(&forger, hub.port);
    CHECK(forger.last_error == ERR_AUTH_FAILED && forger.user_id == 0 && !forger.last_will_retry);
    client_stop(&forger);
    runner_stop(&hub);
}

// Repeated wrong passwords lock the account for a while, even against the
// right password; the lock is per account, not per connection.
static void test_login_lockout(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    CHECK(try_sign_in(hub.port, "carol", TEST_PASSWORD, true, NULL) == ERR_OK);
    for (int i = 0; i < 6; i++) {
        CHECK(try_sign_in(hub.port, "carol", "not her password", false, NULL) == ERR_AUTH_FAILED);
    }
    CHECK(try_sign_in(hub.port, "carol", TEST_PASSWORD, false, NULL) == ERR_RATE_LIMITED);
    sleep_ms(2200);  // The first lock lasts 2 s.
    CHECK(try_sign_in(hub.port, "carol", TEST_PASSWORD, false, NULL) == ERR_OK);
    runner_stop(&hub);
}

// Tokens are signed and expire: any changed byte, or an expired token, is refused.
static void test_tokens_tampered_and_expired(void) {
    HubRunner hub = {.session_ttl_ms = 1500};
    CHECK(runner_start(&hub, 100, 100));
    Client alice = {0};
    CHECK(try_sign_in(hub.port, "alice", TEST_PASSWORD, true, &alice) == ERR_OK);
    for (size_t i = 0; i < PROTO_TOKEN_BYTES; i += 9) {
        Client tampered = alice;
        tampered.user_id = 0;
        tampered.disconnects = 0;
        tampered.token[i] ^= 0x01;
        attempt(&tampered, hub.port);
        CHECK(tampered.user_id == 0 && tampered.last_error == ERR_AUTH_FAILED);
        client_stop(&tampered);
    }
    Client fresh = alice;  // The untouched token works before it expires.
    fresh.user_id = 0;
    attempt(&fresh, hub.port);
    CHECK(fresh.user_id == alice.user_id);
    client_stop(&fresh);

    sleep_ms(1700);
    Client late = alice;
    late.user_id = 0;
    late.disconnects = 0;
    attempt(&late, hub.port);
    CHECK(late.user_id == 0 && late.last_error == ERR_SESSION_EXPIRED);
    client_stop(&late);
    runner_stop(&hub);
}

// Signing out revokes the session on the hub: every connection that used it
// is closed and the token stops working; other sessions are unaffected.
static void test_sign_out_revokes_session(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client cs[2] = {0};
    CHECK(try_sign_in(hub.port, "dave", TEST_PASSWORD, true, &cs[0]) == ERR_OK);
    cs[1] = cs[0];  // A second connection with the same token.
    cs[0].user_id = 0;
    client_connect(&cs[0], hub.port);
    client_connect(&cs[1], hub.port);
    CHECK(wait_for(cs, 2, cond_all_welcomed, NULL));
    Client other = {0};  // A separate password sign-in: its own session.
    CHECK(try_sign_in(hub.port, "dave", TEST_PASSWORD, false, &other) == ERR_OK);

    NetCommand cmd = {0};
    cmd.type = NET_CMD_SIGN_OUT;
    client_command(&cs[0], &cmd);
    CHECK(wait_for(&cs[1], 1, cond_disconnected, NULL));
    client_stop(&cs[0]);
    client_stop(&cs[1]);

    Client reuse = cs[1];
    reuse.user_id = 0;
    reuse.disconnects = 0;
    attempt(&reuse, hub.port);
    CHECK(reuse.user_id == 0 && reuse.last_error == ERR_AUTH_FAILED);
    client_stop(&reuse);

    other.user_id = 0;
    attempt(&other, hub.port);
    CHECK(other.user_id != 0);
    client_stop(&other);
    runner_stop(&hub);
}

// A token past half its lifetime is renewed on use: WELCOME carries a new
// token for the same session, the old one stops working, and the new one
// outlives the original expiry. A young token is not renewed.
static void test_token_refresh_slides_expiry(void) {
    HubRunner hub = {.session_ttl_ms = 2000};
    CHECK(runner_start(&hub, 100, 100));
    Client first = {0};
    CHECK(try_sign_in(hub.port, "fern", TEST_PASSWORD, true, &first) == ERR_OK);
    Client young = first;  // Its token changes only if WELCOME brings a new one.
    young.user_id = 0;
    attempt(&young, hub.port);
    CHECK(young.user_id == first.user_id && memcmp(young.token, first.token, PROTO_TOKEN_BYTES) == 0);
    client_stop(&young);

    sleep_ms(1200);  // 800 ms left of 2000: due for a refresh.
    Client renewed = first;
    renewed.user_id = 0;
    attempt(&renewed, hub.port);
    CHECK(renewed.user_id == first.user_id);
    CHECK(memcmp(renewed.token, first.token, PROTO_TOKEN_BYTES) != 0);
    client_stop(&renewed);

    Client old = first;  // The replaced secret no longer matches.
    old.user_id = 0;
    old.disconnects = 0;
    attempt(&old, hub.port);
    CHECK(old.user_id == 0 && old.last_error == ERR_AUTH_FAILED);
    client_stop(&old);

    sleep_ms(1000);  // Past the first token's expiry, inside the new one's.
    Client later = renewed;
    later.user_id = 0;
    later.disconnects = 0;
    attempt(&later, hub.port);
    CHECK(later.user_id == first.user_id);
    client_stop(&later);
    runner_stop(&hub);
}

static void temp_db_make(char *path, size_t cap, const char *tag) {
    const char *tmp = getenv("TMPDIR");
    snprintf(path, cap, "%s/clack-test-%s-XXXXXX", (tmp != NULL && tmp[0] != '\0') ? tmp : "/tmp", tag);
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd >= 0) {
        close(fd);
    }
}

static void temp_db_remove(const char *path) {
    char side[400];
    unlink(path);
    snprintf(side, sizeof(side), "%s-wal", path);
    unlink(side);
    snprintf(side, sizeof(side), "%s-shm", path);
    unlink(side);
    int n = snprintf(side, sizeof(side), "rm -rf '%s-segments'", path);
    if (n > 0 && (size_t)n < sizeof(side) && strstr(path, "clack-test-") != NULL) {
        int ignored = system(side);
        (void)ignored;
    }
}

static ErrCode try_reset(uint16_t port, const char *name, const char *code, const char *new_password) {
    Client c = {0};
    client_init(&c, name);
    snprintf(c.password, sizeof(c.password), "%s", new_password);
    c.has_reset_code = true;
    snprintf(c.reset_code, sizeof(c.reset_code), "%s", code);
    attempt(&c, port);
    ErrCode result = (c.user_id != 0) ? ERR_OK : c.last_error;
    client_stop(&c);
    return result;
}

// An operator-issued code sets a new password once: every session of the
// account is revoked and its open connections closed; the code cannot be
// reused and a wrong code is refused.
static void test_password_reset_with_code(void) {
    char db_path[256];
    temp_db_make(db_path, sizeof(db_path), "reset");
    HubRunner hub = {.db_path = db_path};
    CHECK(runner_start(&hub, 100, 100));
    Client online = {0};
    CHECK(try_sign_in(hub.port, "gwen", TEST_PASSWORD, true, &online) == ERR_OK);
    online.user_id = 0;
    attempt(&online, hub.port);  // Stays connected with the old session.
    CHECK(online.user_id != 0);

    char code[RESET_CODE_CHARS + 1];
    CHECK(hub_issue_reset_code(db_path, str_from_cstr("nobody"), code) == ERR_NOT_FOUND);
    CHECK(hub_issue_reset_code(db_path, str_from_cstr("gwen"), code) == ERR_OK);
    CHECK(reset_code_is_valid(str_make(code, RESET_CODE_CHARS)));
    char wrong[RESET_CODE_CHARS + 1];
    memcpy(wrong, code, sizeof(wrong));
    wrong[0] = (wrong[0] == '0') ? '1' : '0';
    CHECK(try_reset(hub.port, "gwen", wrong, "a new password") == ERR_AUTH_FAILED);
    CHECK(try_reset(hub.port, "gwen", code, "a new password") == ERR_OK);
    CHECK(wait_for(&online, 1, cond_disconnected, NULL));
    client_stop(&online);
    CHECK(try_reset(hub.port, "gwen", code, "another password") == ERR_AUTH_FAILED);

    Client stale = online;  // Its session was revoked by the reset.
    stale.user_id = 0;
    stale.disconnects = 0;
    attempt(&stale, hub.port);
    CHECK(stale.user_id == 0 && stale.last_error == ERR_AUTH_FAILED);
    client_stop(&stale);
    CHECK(try_sign_in(hub.port, "gwen", TEST_PASSWORD, false, NULL) == ERR_AUTH_FAILED);
    CHECK(try_sign_in(hub.port, "gwen", "a new password", false, NULL) == ERR_OK);
    runner_stop(&hub);
    temp_db_remove(db_path);
}

// A client that pinned one hub's key refuses a different hub at that address
// before sending any credential, and stops retrying.
static void test_hub_identity_is_pinned(void) {
    HubRunner first = {0};
    CHECK(runner_start(&first, 100, 100));
    Client alice = {0};
    CHECK(try_sign_in(first.port, "alice", TEST_PASSWORD, true, &alice) == ERR_OK);
    CHECK(alice.has_identity);
    Client back = alice;  // Same hub again: the pin matches, not "new".
    back.user_id = 0;
    back.new_identities = 0;
    attempt(&back, first.port);
    CHECK(back.user_id == alice.user_id && back.new_identities == 0);
    client_stop(&back);
    runner_stop(&first);

    HubRunner impostor = {0};  // A fresh hub has a fresh identity key.
    CHECK(runner_start(&impostor, 100, 100));
    Client fooled = alice;
    fooled.user_id = 0;
    fooled.disconnects = 0;
    attempt(&fooled, impostor.port);
    CHECK(fooled.user_id == 0 && fooled.last_disconnect_reason == ERR_IDENTITY_CHANGED);
    CHECK(!fooled.last_will_retry);
    client_stop(&fooled);
    runner_stop(&impostor);
}

// Full reclaim flow on a fresh hub, keeping the token in one Client struct.
static void test_token_reclaims_identity(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client alice = {0};
    client_init(&alice, "alice");
    client_connect(&alice, hub.port);
    CHECK(wait_for(&alice, 1, cond_all_welcomed, NULL));
    uint64_t first_id = alice.user_id;
    client_stop(&alice);

    alice.user_id = 0;
    client_connect(&alice, hub.port);  // has_token is still set.
    CHECK(wait_for(&alice, 1, cond_all_welcomed, NULL));
    CHECK(alice.user_id == first_id);
    client_stop(&alice);
    runner_stop(&hub);
}

static bool cond_bob_in_secret(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    Tracked *ch = client_channel_named(&cs[1], "secret");
    return ch != NULL && ch->is_synced;
}

static bool cond_owner_has(Client *cs, size_t n, const void *arg) {
    (void)n;
    return client_channel_named(&cs[0], arg) != NULL;
}

static bool cond_secret_received(Client *cs, size_t n, const void *arg) {
    (void)n;
    Tracked *ch = client_channel_named(&cs[0], "secret");
    return ch != NULL && ch->received >= *(const uint32_t *)arg;
}

static void test_membership_is_enforced_server_side(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client cs[2];
    client_init(&cs[0], "alice");
    client_init(&cs[1], "bob");
    client_connect(&cs[0], hub.port);
    client_connect(&cs[1], hub.port);
    CHECK(wait_for(cs, 2, cond_all_welcomed, NULL));
    client_create_channel(&cs[0], "secret");
    CHECK(wait_for(cs, 2, cond_owner_has, "secret"));
    uint64_t secret = client_channel_named(&cs[0], "secret")->id;
    client_send(&cs[0], secret, "for members only");

    // Bob is not a member: every channel operation is refused.
    client_send(&cs[1], secret, "let me in");
    client_invite(&cs[1], secret, "bob");
    NetCommand sync = {0};
    sync.type = NET_CMD_SYNC;
    sync.data.sync.channel_id = secret;
    client_command(&cs[1], &sync);
    uint32_t three = 3;
    CHECK(wait_for(&cs[1], 1, cond_error_count, &three));
    CHECK(cs[1].last_error == ERR_FORBIDDEN && cs[1].error_count == 3);
    CHECK(client_channel_named(&cs[1], "secret") == NULL);

    // After an invite he receives the channel and its history.
    client_invite(&cs[0], secret, "bob");
    CHECK(wait_for(cs, 2, cond_bob_in_secret, NULL));
    CHECK(client_channel_named(&cs[1], "secret")->received == 1);
    client_send(&cs[1], secret, "thanks");
    uint32_t two = 2;
    CHECK(wait_for(cs, 2, cond_secret_received, &two));
    client_stop(&cs[0]);
    client_stop(&cs[1]);
    runner_stop(&hub);
}

// ===========================================================================
// Direct messages (protocol v6)
// ===========================================================================

static void client_open_dm(Client *c, uint64_t user_id) {
    NetCommand cmd = {0};
    cmd.type = NET_CMD_OPEN_DM;
    cmd.data.open_dm.user_id = user_id;
    client_command(c, &cmd);
}

// The DM between a and b as `c` sees it (NULL when it has none).
static Tracked *client_dm(Client *c, uint64_t a, uint64_t b) {
    uint64_t lo = (a < b) ? a : b;
    uint64_t hi = (a < b) ? b : a;
    for (size_t i = 0; i < c->channel_count; i++) {
        Tracked *ch = &c->channels[i];
        if (ch->is_dm && ch->dm_user_ids[0] == lo && ch->dm_user_ids[1] == hi) {
            return ch;
        }
    }
    return NULL;
}

static size_t client_dm_count(const Client *c) {
    size_t count = 0;
    for (size_t i = 0; i < c->channel_count; i++) {
        count += c->channels[i].is_dm ? 1u : 0u;
    }
    return count;
}

// arg: Client * pair whose DM must be synced on both sides.
static bool cond_dm_synced(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    Tracked *a = client_dm(&cs[0], cs[0].user_id, cs[1].user_id);
    Tracked *b = client_dm(&cs[1], cs[0].user_id, cs[1].user_id);
    return a != NULL && b != NULL && a->is_synced && b->is_synced;
}

static bool cond_bob_dm_received(Client *cs, size_t n, const void *arg) {
    (void)n;
    Tracked *ch = client_dm(&cs[1], cs[0].user_id, cs[1].user_id);
    return ch != NULL && ch->received >= *(const uint32_t *)arg;
}

static bool cond_notes_synced(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    Tracked *ch = client_dm(&cs[0], cs[0].user_id, cs[0].user_id);
    return ch != NULL && ch->is_synced;
}

static void dm_check_outsider_is_refused(Client cs[3], uint64_t dm_id) {
    Client *carol = &cs[2];
    client_send(carol, dm_id, "can I read this?");
    NetCommand sync = {0};
    sync.type = NET_CMD_SYNC;
    sync.data.sync.channel_id = dm_id;
    client_command(carol, &sync);
    uint32_t two = 2;
    CHECK(wait_for(carol, 1, cond_error_count, &two) && carol->last_error == ERR_FORBIDDEN);
    CHECK(client_dm_count(carol) == 0);
    // Even a member cannot widen a DM.
    uint32_t errors = cs[0].error_count + 1u;
    client_invite(&cs[0], dm_id, "carol");
    CHECK(wait_for(&cs[0], 1, cond_error_count, &errors) && cs[0].last_error == ERR_FORBIDDEN);
}

static void test_direct_messages(void) {
    char db_path[256];
    temp_db_make(db_path, sizeof(db_path), "dm");
    HubRunner hub = {.db_path = db_path};
    CHECK(runner_start(&hub, 100, 100));
    Client cs[3];
    client_init(&cs[0], "alice");
    client_init(&cs[1], "bob");
    client_init(&cs[2], "carol");
    for (size_t i = 0; i < 3; i++) {
        client_connect(&cs[i], hub.port);
    }
    size_t one = 1;
    CHECK(wait_for(cs, 3, cond_all_synced, &one));

    // The first OPEN_DM creates it for both people.
    client_open_dm(&cs[0], cs[1].user_id);
    CHECK(wait_for(cs, 2, cond_dm_synced, NULL));
    uint64_t dm_id = client_dm(&cs[0], cs[0].user_id, cs[1].user_id)->id;
    client_send(&cs[0], dm_id, "just between us");
    uint32_t want = 1;
    CHECK(wait_for(cs, 2, cond_bob_dm_received, &want));
    dm_check_outsider_is_refused(cs, dm_id);

    // Opening it again, from either side, never makes a second one.
    client_open_dm(&cs[1], cs[0].user_id);
    client_open_dm(&cs[0], cs[1].user_id);
    client_send(&cs[0], dm_id, "still the same conversation");
    want = 2;
    CHECK(wait_for(cs, 2, cond_bob_dm_received, &want));
    CHECK(client_dm_count(&cs[0]) == 1 && client_dm_count(&cs[1]) == 1);

    // Notes to self, and an unknown user.
    client_open_dm(&cs[0], cs[0].user_id);
    CHECK(wait_for(cs, 1, cond_notes_synced, NULL));
    uint32_t errors = cs[0].error_count + 1u;
    client_open_dm(&cs[0], 999999);
    CHECK(wait_for(cs, 1, cond_error_count, &errors) && cs[0].last_error == ERR_NOT_FOUND);
    CHECK(client_dm_count(&cs[0]) == 2 && client_dm_count(&cs[2]) == 0);

    // A restarted hub knows the DM, its members and its history.
    for (size_t i = 0; i < 3; i++) {
        client_stop(&cs[i]);
    }
    runner_stop(&hub);
    CHECK(runner_start(&hub, 100, 100));
    Client again[2];
    for (size_t i = 0; i < 2; i++) {
        again[i] = cs[i];
        again[i].transport = NULL;
        again[i].channel_count = 0;
        memset(again[i].channels, 0, sizeof(again[i].channels));
        client_connect(&again[i], hub.port);
    }
    CHECK(wait_for(again, 2, cond_dm_synced, NULL));
    CHECK(client_dm(&again[1], again[0].user_id, again[1].user_id)->id == dm_id);
    CHECK(client_dm(&again[1], again[0].user_id, again[1].user_id)->received == 2);
    CHECK(client_dm_count(&again[1]) == 1);  // Alice's notes are hers alone.
    client_stop(&again[0]);
    client_stop(&again[1]);
    runner_stop(&hub);
    temp_db_remove(db_path);
}

static bool cond_load_done(Client *cs, size_t n, const void *arg) {
    (void)arg;
    for (size_t i = 0; i < n; i++) {
        for (size_t k = 0; k < cs[i].channel_count; k++) {
            if (strncmp(cs[i].channels[k].name, "load-", 5) == 0 &&
                cs[i].channels[k].received < LOAD_CLIENTS * LOAD_PER_CHANNEL) {
                return false;
            }
        }
    }
    return true;
}

static void load_setup_channels(Client *cs, uint16_t port) {
    char name[PROTO_MAX_NAME_BYTES + 1];
    for (size_t i = 0; i < LOAD_CLIENTS; i++) {
        snprintf(name, sizeof(name), "user%02zu", i);
        client_init(&cs[i], name);
        client_connect(&cs[i], port);
    }
    CHECK(wait_for(cs, LOAD_CLIENTS, cond_all_welcomed, NULL));
    for (size_t k = 0; k < LOAD_CHANNELS; k++) {
        snprintf(name, sizeof(name), "load-%zu", k);
        client_create_channel(&cs[0], name);
        CHECK(wait_for(cs, 1, cond_owner_has, name));
        uint64_t id = client_channel_named(&cs[0], name)->id;
        for (size_t i = 1; i < LOAD_CLIENTS; i++) {
            client_invite(&cs[0], id, cs[i].name);
        }
    }
    size_t want = 1 + LOAD_CHANNELS;  // #general + the load channels.
    CHECK(wait_for(cs, LOAD_CLIENTS, cond_all_synced, &want));
}

static void load_check_identical_order(Client *cs) {
    for (size_t k = 0; k < LOAD_CHANNELS; k++) {
        char name[16];
        snprintf(name, sizeof(name), "load-%zu", k);
        Tracked *ref = client_channel_named(&cs[0], name);
        CHECK(ref != NULL && ref->received == LOAD_CLIENTS * LOAD_PER_CHANNEL);
        for (size_t i = 0; i < LOAD_CLIENTS && ref != NULL; i++) {
            Tracked *ch = client_channel_named(&cs[i], name);
            CHECK(ch != NULL && ch->received == ref->received && ch->duplicates == 0);
            CHECK(ch != NULL && ch->order_hash == ref->order_hash && ch->last_id == ref->last_id);
        }
    }
}

static void test_fifty_clients_five_channels(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 1000000, 1000000));
    static Client cs[LOAD_CLIENTS];
    load_setup_channels(cs, hub.port);

    uint64_t ids[LOAD_CHANNELS];
    for (size_t k = 0; k < LOAD_CHANNELS; k++) {
        char name[16];
        snprintf(name, sizeof(name), "load-%zu", k);
        ids[k] = client_channel_named(&cs[0], name)->id;
    }
    int64_t start = now_ms();
    char text[64];
    for (uint32_t round = 0; round < LOAD_PER_CHANNEL; round++) {
        for (size_t i = 0; i < LOAD_CLIENTS; i++) {
            for (size_t k = 0; k < LOAD_CHANNELS; k++) {
                snprintf(text, sizeof(text), "%s round %u", cs[i].name, (unsigned)round);
                client_send(&cs[i], ids[k], text);
            }
        }
        for (size_t i = 0; i < LOAD_CLIENTS; i++) {
            client_pump(&cs[i]);  // Keep event queues moving while posting.
        }
    }
    CHECK(wait_for(cs, LOAD_CLIENTS, cond_load_done, NULL));
    uint32_t total = LOAD_CLIENTS * LOAD_CHANNELS * LOAD_PER_CHANNEL;
    fprintf(stderr, "    %u posts fanned out to %u clients (%u deliveries) in %lld ms\n",
            (unsigned)total, (unsigned)LOAD_CLIENTS, (unsigned)(total * LOAD_CLIENTS),
            (long long)(now_ms() - start));
    load_check_identical_order(cs);
    for (size_t i = 0; i < LOAD_CLIENTS; i++) {
        CHECK(cs[i].error_count == 0);
        client_stop(&cs[i]);
    }
    runner_stop(&hub);
}

static bool cond_general_count(Client *cs, size_t n, const void *arg) {
    (void)n;
    Tracked *ch = client_channel_named(&cs[0], "general");
    return ch != NULL && ch->is_synced && ch->received >= *(const uint32_t *)arg;
}

static long backfill_gap_ms(void) {
    const char *env = getenv("CLACK_BACKFILL_GAP_S");
    if (env == NULL) {
        return 1000;
    }
    char *end = NULL;
    long seconds = strtol(env, &end, 10);
    return (end != env && *end == '\0' && seconds >= 0 && seconds <= 3600) ? seconds * 1000 : 1000;
}

static void test_offline_client_backfills_without_duplicates(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 1000000, 1000000));
    Client alice = {0};
    Client bob = {0};
    client_init(&alice, "alice");
    client_init(&bob, "bob");
    client_connect(&alice, hub.port);
    client_connect(&bob, hub.port);
    size_t one = 1;
    CHECK(wait_for(&alice, 1, cond_all_welcomed, NULL));
    CHECK(wait_for(&bob, 1, cond_all_synced, &one));
    uint64_t general = client_channel_named(&bob, "general")->id;
    client_send(&alice, general, "before the outage");
    uint32_t want = 1;
    CHECK(wait_for(&bob, 1, cond_general_count, &want));
    client_stop(&bob);  // Bob goes offline, keeping his watermark and token.

    int64_t gap_start = now_ms();
    char text[48];
    for (uint32_t i = 0; i < BACKFILL_MESSAGES; i++) {
        snprintf(text, sizeof(text), "missed #%u", (unsigned)i);
        client_send(&alice, general, text);
    }
    long remaining = backfill_gap_ms() - (long)(now_ms() - gap_start);
    if (remaining > 0) {
        fprintf(stderr, "    bob offline for %ld ms more\n", remaining);
        sleep_ms(remaining);
    }
    // Reconnect: the server must send exactly what is above bob's watermark.
    Tracked *ch = client_channel_named(&bob, "general");
    uint64_t real_last = ch->last_id;
    client_connect(&bob, hub.port);
    want = 1 + BACKFILL_MESSAGES;
    CHECK(wait_for(&bob, 1, cond_general_count, &want));
    CHECK(ch->received == 1 + BACKFILL_MESSAGES);
    CHECK(ch->duplicates == 0);
    CHECK(ch->last_id > real_last);
    client_stop(&bob);
    client_stop(&alice);
    runner_stop(&hub);
}

static bool cond_echoes_settled(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    Tracked *ch = client_channel_named(&cs[0], "general");
    return ch != NULL && ch->received + cs[0].rate_limited >= 20;
}

static void test_rate_limit_per_user(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 5, 1));  // Burst of 5, then one per second.
    Client spammer = {0};
    client_init(&spammer, "spammer");
    client_connect(&spammer, hub.port);
    size_t one = 1;
    CHECK(wait_for(&spammer, 1, cond_all_synced, &one));
    uint64_t general = client_channel_named(&spammer, "general")->id;
    for (int i = 0; i < 20; i++) {
        client_send(&spammer, general, "spam");
    }
    CHECK(wait_for(&spammer, 1, cond_echoes_settled, NULL));
    Tracked *ch = client_channel_named(&spammer, "general");
    fprintf(stderr, "    accepted %u of 20, refused %u\n", (unsigned)ch->received,
            (unsigned)spammer.rate_limited);
    CHECK(ch->received >= 5 && ch->received <= 7);
    CHECK(spammer.rate_limited >= 13);
    client_stop(&spammer);
    runner_stop(&hub);
}

static bool cond_watch_offline(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    return cs[0].watch_online == 0;
}

static bool cond_watch_online(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    return cs[0].watch_online == 1;
}

static void test_presence(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client cs[2];
    client_init(&cs[0], "watcher");
    client_init(&cs[1], "walker");
    client_connect(&cs[1], hub.port);
    CHECK(wait_for(&cs[1], 1, cond_all_welcomed, NULL));
    cs[0].watch_user_id = cs[1].user_id;
    client_connect(&cs[0], hub.port);
    CHECK(wait_for(cs, 1, cond_watch_online, NULL));  // Bootstrap shows walker online.
    client_stop(&cs[1]);
    CHECK(wait_for(cs, 1, cond_watch_offline, NULL));  // Live presence update.
    client_stop(&cs[0]);
    runner_stop(&hub);
}

// --- Hostile clients ---------------------------------------------------------

static int raw_connect(uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

// True once the server has closed the socket (EOF), skipping its HELLO.
static bool raw_expect_closed(int fd) {
    int64_t deadline = now_ms() + 5000;
    uint8_t sink[256];
    while (now_ms() < deadline) {
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        if (poll(&pfd, 1, 100) > 0) {
            ssize_t n = recv(fd, sink, sizeof(sink), 0);
            if (n <= 0) {
                return true;
            }
        }
    }
    return false;
}

static void hostile_case(uint16_t port, const uint8_t *bytes, size_t len) {
    int fd = raw_connect(port);
    CHECK(fd >= 0);
    CHECK(send(fd, bytes, len, 0) == (ssize_t)len);
    CHECK(raw_expect_closed(fd));
    close(fd);
}

static ErrCode on_any_packet(void *ctx, const Packet *p) {
    (void)ctx;
    (void)p;
    return ERR_OK;
}

// Completes the encrypted handshake, then skips AUTH and posts directly.
static void test_packets_before_auth_are_rejected(uint16_t port) {
    int fd = raw_connect(port);
    CHECK(fd >= 0 && link_configure_socket(fd) == ERR_OK);
    Link *link = NULL;
    CHECK(link_create(fd, CRYPTO_ROLE_CLIENT, PROTO_DIR_TO_CLIENT, NULL, 64 * 1024, link_now_ms(), &link) ==
          ERR_OK);
    LinkHandlers handlers = {.on_secured = NULL, .on_packet = on_any_packet, .ctx = NULL};
    bool has_sent = false;
    ErrCode err = ERR_OK;
    int64_t deadline = now_ms() + 5000;
    while (err == ERR_OK && now_ms() < deadline) {
        link_flush(link);
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        if (poll(&pfd, 1, 50) > 0) {
            err = link_read(link, &handlers);
        }
        if (link_is_secure(link) && !has_sent) {
            Packet p = {0};
            p.type = PACKET_SEND_TEXT;
            p.data.send_text.channel_id = 1;
            p.data.send_text.text = str_from_cstr("no auth");
            CHECK(link_send_packet(link, &p) == ERR_OK);
            has_sent = true;
        }
    }
    CHECK(has_sent && err == ERR_PEER_CLOSED);
    link_destroy(&link);
}

static void test_hostile_clients_are_dropped(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    uint8_t huge[PROTO_FRAME_HEADER_BYTES + 2] = {0};
    clack_write_u32_le(huge, UINT32_MAX);  // 4 GiB length prefix.
    hostile_case(hub.port, huge, sizeof(huge));
    uint8_t empty[PROTO_FRAME_HEADER_BYTES] = {0};
    hostile_case(hub.port, empty, sizeof(empty));
    uint8_t bad_hello[PROTO_FRAME_HEADER_BYTES + PROTO_HELLO_BYTES] = {0};
    ProtoFrameHeader h = {.payload_len = PROTO_HELLO_BYTES, .opcode = PROTO_OP_HELLO};
    CHECK(proto_frame_encode_header(&h, bad_hello) == ERR_OK);
    memcpy(&bad_hello[PROTO_FRAME_HEADER_BYTES], "HTTP", 4);
    hostile_case(hub.port, bad_hello, sizeof(bad_hello));
    uint8_t weak_key[PROTO_FRAME_HEADER_BYTES + PROTO_HELLO_BYTES] = {0};
    CHECK(proto_frame_encode_header(&h, weak_key) == ERR_OK);
    memcpy(&weak_key[PROTO_FRAME_HEADER_BYTES], "CLK1", 4);
    weak_key[PROTO_FRAME_HEADER_BYTES + 4] = (uint8_t)PROTO_VERSION;
    hostile_case(hub.port, weak_key, sizeof(weak_key));  // All-zero (low-order) X25519 key.
    test_packets_before_auth_are_rejected(hub.port);

    // After all that abuse an honest client still gets in.
    Client honest = {0};
    client_init(&honest, "honest");
    client_connect(&honest, hub.port);
    CHECK(wait_for(&honest, 1, cond_all_welcomed, NULL));
    client_stop(&honest);
    runner_stop(&hub);
}

// --- Attachments (Part 3) ----------------------------------------------------

static Attachment make_attachment(const uint8_t *data, size_t len, const char *name) {
    Attachment att = {0};
    crypto_sha256(bytes_make(data, len), att.sha256);
    att.size = len;
    att.kind = ATTACH_KIND_FILE;
    CHECK(attachment_set_name(&att, str_from_cstr(name)));
    return att;
}

// Uploads `data` described by `att` (which may lie about the digest).
static void client_upload(Client *c, uint64_t channel_id, const Attachment *att, const uint8_t *data) {
    uint8_t *copy = bigbuf_alloc((size_t)att->size);
    CHECK(copy != NULL);
    memcpy(copy, data, (size_t)att->size);
    NetCommand cmd = {0};
    CHECK(net_command_make_upload(channel_id, att, &copy, &cmd) == ERR_OK);
    CHECK(copy == NULL);  // Ownership moved into the command.
    client_command(c, &cmd);
}

static void client_fetch(Client *c, const Attachment *att) {
    NetCommand cmd = {0};
    cmd.type = NET_CMD_FETCH_BLOB;
    memcpy(cmd.data.fetch_blob.sha256, att->sha256, ATTACH_SHA256_BYTES);
    cmd.data.fetch_blob.size = att->size;
    client_command(c, &cmd);
}

static bool cond_upload_seen(Client *cs, size_t n, const void *arg) {
    (void)n;
    uint32_t want = *(const uint32_t *)arg;
    return cs[0].uploads_done >= want && cs[1].attachments_seen >= want;
}

static bool cond_uploads_settled(Client *cs, size_t n, const void *arg) {
    (void)n;
    return cs[0].uploads_done + cs[0].uploads_failed >= *(const uint32_t *)arg;
}

static bool cond_second_fetch_settled(Client *cs, size_t n, const void *arg) {
    (void)n;
    return cs[1].fetches_done + cs[1].fetches_failed >= *(const uint32_t *)arg;
}

static bool cond_second_upload_settled(Client *cs, size_t n, const void *arg) {
    (void)n;
    return cs[1].uploads_done + cs[1].uploads_failed >= *(const uint32_t *)arg;
}

static bool cond_second_has(Client *cs, size_t n, const void *arg) {
    (void)n;
    Tracked *ch = client_channel_named(&cs[1], arg);
    return ch != NULL && ch->is_synced;
}

static void connect_pair(Client cs[2], uint16_t port) {
    client_init(&cs[0], "alice");
    client_init(&cs[1], "bob");
    client_connect(&cs[0], port);
    client_connect(&cs[1], port);
    size_t one = 1;
    CHECK(wait_for(cs, 2, cond_all_synced, &one));
}

static void test_attachment_upload_and_download(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client cs[2];
    connect_pair(cs, hub.port);
    uint64_t general = client_channel_named(&cs[0], "general")->id;

    // Several chunks plus a partial one.
    size_t len = 3u * PROTO_BLOB_CHUNK_BYTES + 7u;
    uint8_t *data = malloc(len);
    CHECK(data != NULL);
    crypto_random_bytes(data, len);
    Attachment att = make_attachment(data, len, "report.bin");
    client_upload(&cs[0], general, &att, data);
    uint32_t one = 1;
    CHECK(wait_for(cs, 2, cond_upload_seen, &one));
    CHECK(attachment_sha_equal(cs[1].last_attachment.sha256, att.sha256));
    CHECK(cs[1].last_attachment.size == len);
    CHECK(strcmp(cs[1].last_attachment.name, "report.bin") == 0);

    client_fetch(&cs[1], &att);
    CHECK(wait_for(cs, 2, cond_second_fetch_settled, &one));
    CHECK(cs[1].fetches_done == 1 && cs[1].fetched_size == len);
    CHECK(cs[1].fetched != NULL && memcmp(cs[1].fetched, data, len) == 0);

    // Re-posting a blob alice already uploaded skips the bytes and still posts.
    client_upload(&cs[0], general, &att, data);
    uint32_t two = 2;
    CHECK(wait_for(cs, 2, cond_upload_seen, &two));
    free(data);
    client_stop(&cs[0]);
    client_stop(&cs[1]);
    runner_stop(&hub);
}

// --- Emotes and reactions (Part 4) -------------------------------------------

static void client_react(Client *c, uint64_t channel_id, uint64_t message_id, const char *name, bool is_add) {
    NetCommand cmd = {0};
    cmd.type = NET_CMD_REACT;
    cmd.data.react.channel_id = channel_id;
    cmd.data.react.message_id = message_id;
    snprintf(cmd.data.react.name, sizeof(cmd.data.react.name), "%s", name);
    cmd.data.react.is_add = is_add;
    client_command(c, &cmd);
}

static void client_add_emote(Client *c, const char *name, const Attachment *att, const uint8_t *data) {
    uint8_t *copy = bigbuf_alloc((size_t)att->size);
    CHECK(copy != NULL);
    memcpy(copy, data, (size_t)att->size);
    NetCommand cmd = {0};
    CHECK(net_command_make_emote_upload(str_from_cstr(name), att, &copy, &cmd) == ERR_OK);
    client_command(c, &cmd);
}

static bool cond_emote_everywhere(Client *cs, size_t n, const void *arg) {
    uint32_t want = *(const uint32_t *)arg;
    for (size_t i = 0; i < n; i++) {
        if (cs[i].emotes_seen < want) {
            return false;
        }
    }
    return true;
}

static bool cond_reactions_seen(Client *cs, size_t n, const void *arg) {
    uint32_t want = *(const uint32_t *)arg;
    for (size_t i = 0; i < n; i++) {
        if (cs[i].reactions_seen < want) {
            return false;
        }
    }
    return true;
}

static bool cond_first_errors(Client *cs, size_t n, const void *arg) {
    (void)n;
    return cs[0].error_count >= *(const uint32_t *)arg;
}

static bool cond_first_has_message(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    return cs[0].last_message_id != 0 && cs[1].last_message_id != 0;
}

static void test_custom_emotes(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client cs[2];
    connect_pair(cs, hub.port);
    uint8_t data[4096];
    crypto_random_bytes(data, sizeof(data));
    Attachment att = make_attachment(data, sizeof(data), "parrot.gif");
    client_add_emote(&cs[0], "party_parrot", &att, data);
    uint32_t one = 1;
    CHECK(wait_for(cs, 2, cond_emote_everywhere, &one));
    CHECK(cs[1].last_emote_id == cs[0].last_emote_id);

    // Emote blobs are visible to everyone, not only channel members.
    client_fetch(&cs[1], &att);
    CHECK(wait_for(cs, 2, cond_second_fetch_settled, &one));
    CHECK(cs[1].fetches_done == 1 && cs[1].fetched_size == sizeof(data));

    // Names are unique.
    client_add_emote(&cs[0], "party_parrot", &att, data);
    CHECK(wait_for(cs, 2, cond_first_errors, &one));
    CHECK(cs[0].last_error == ERR_EMOTE_EXISTS);

    // A client that connects later learns every emote at login.
    Client late[1];
    client_init(&late[0], "carol");
    client_connect(&late[0], hub.port);
    CHECK(wait_for(late, 1, cond_emote_everywhere, &one));
    client_stop(&late[0]);
    client_stop(&cs[0]);
    client_stop(&cs[1]);
    runner_stop(&hub);
}

// Alice posts in #general; returns its id.
static uint64_t post_and_wait(Client cs[2], uint64_t channel_id) {
    client_send(&cs[0], channel_id, "react to me");
    CHECK(wait_for(cs, 2, cond_first_has_message, NULL));
    CHECK(cs[0].last_message_id == cs[1].last_message_id);
    return cs[0].last_message_id;
}

static void test_reactions_toggle_and_backfill(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 200, 200));
    Client cs[2];
    connect_pair(cs, hub.port);
    uint64_t general = client_channel_named(&cs[0], "general")->id;
    uint64_t msg = post_and_wait(cs, general);

    client_react(&cs[1], general, msg, "+1", true);
    uint32_t want = 1;
    CHECK(wait_for(cs, 2, cond_reactions_seen, &want));
    CHECK(cs[0].last_reaction_active && strcmp(cs[0].last_reaction_name, "+1") == 0);
    uint64_t first_seq = cs[0].last_reaction_seq;
    CHECK(first_seq > 0);

    // Adding again changes nothing; removing is seen by both, with a newer seq.
    client_react(&cs[1], general, msg, "+1", true);
    client_react(&cs[1], general, msg, "+1", false);
    want = 2;
    CHECK(wait_for(cs, 2, cond_reactions_seen, &want));
    CHECK(!cs[0].last_reaction_active && cs[0].last_reaction_seq > first_seq);
    CHECK(cs[0].reactions_seen == 2 && cs[1].reactions_seen == 2);

    // Unknown names are refused; so is a message from another channel.
    client_react(&cs[0], general, msg, "not_an_emoji", true);
    uint32_t errors = 1;
    CHECK(wait_for(cs, 2, cond_first_errors, &errors));
    CHECK(cs[0].last_error == ERR_UNKNOWN_EMOJI);
    client_create_channel(&cs[0], "other");
    CHECK(wait_for(cs, 1, cond_owner_has, "other"));
    client_react(&cs[0], client_channel_named(&cs[0], "other")->id, msg, "heart", true);
    errors = 2;
    CHECK(wait_for(cs, 2, cond_first_errors, &errors));
    CHECK(cs[0].last_error == ERR_FORBIDDEN);

    // Twenty distinct names per message, then the hub says no.
    for (size_t i = 0; i < 21; i++) {
        client_react(&cs[0], general, msg, emoji_at(i)->name, true);
    }
    errors = 3;
    CHECK(wait_for(cs, 2, cond_first_errors, &errors));
    CHECK(cs[0].last_error == ERR_LIMIT_REACHED);
    want = 22;
    CHECK(wait_for(cs, 2, cond_reactions_seen, &want));
    CHECK(cs[1].reactions_active == 20);

    // A client that syncs later gets the current reactions in its backfill.
    Client late[1];
    client_init(&late[0], "carol");
    client_connect(&late[0], hub.port);
    size_t one = 1;
    CHECK(wait_for(late, 1, cond_all_synced, &one));
    CHECK(late[0].reactions_active == 20);
    client_stop(&late[0]);
    client_stop(&cs[0]);
    client_stop(&cs[1]);
    runner_stop(&hub);
}

// Raw authenticated session for requests the transport would never send.
typedef struct {
    bool is_welcomed;
    bool has_error;
    ProtoError error;
} RawCtx;

static ErrCode raw_on_packet(void *ctx, const Packet *p) {
    RawCtx *r = ctx;
    if (p->type == PACKET_WELCOME) {
        r->is_welcomed = true;
    } else if (p->type == PACKET_ERROR) {
        r->has_error = true;
        r->error = p->data.error.code;
    } else if (p->type == PACKET_BLOB_ERROR) {
        r->has_error = true;
        r->error = p->data.blob_error.code;
    }
    return ERR_OK;
}

// with_token false sends a made-up token instead of the real one.
static void raw_send_auth(Link *link, const Client *who, ProtoAuthPurpose purpose, bool with_token) {
    Packet auth = {0};
    auth.type = PACKET_AUTH;
    auth.data.auth.name = str_from_cstr(who->name);
    auth.data.auth.method = PROTO_AUTH_TOKEN;
    if (with_token && who->has_token) {
        memcpy(auth.data.auth.token, who->token, sizeof(auth.data.auth.token));
    } else {
        crypto_random_bytes(auth.data.auth.token, sizeof(auth.data.auth.token));
    }
    auth.data.auth.purpose = purpose;
    CHECK(link_send_packet(link, &auth) == ERR_OK);
}

// Handshake, AUTH, then `request` once welcomed. Returns the link's final
// status: ERR_OK if still open at the deadline or after an error reply.
static ErrCode raw_session(uint16_t port, const Client *who, ProtoAuthPurpose purpose, bool with_token,
                           const Packet *request, RawCtx *ctx) {
    int fd = raw_connect(port);
    CHECK(fd >= 0 && link_configure_socket(fd) == ERR_OK);
    Link *link = NULL;
    CHECK(link_create(fd, CRYPTO_ROLE_CLIENT, PROTO_DIR_TO_CLIENT, NULL, 128 * 1024, link_now_ms(), &link) ==
          ERR_OK);
    LinkHandlers handlers = {.on_secured = NULL, .on_packet = raw_on_packet, .ctx = ctx};
    bool has_authed = false;
    bool has_sent = false;
    ErrCode err = ERR_OK;
    int64_t deadline = now_ms() + 3000;
    while (err == ERR_OK && now_ms() < deadline && !ctx->has_error) {
        link_flush(link);
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        if (poll(&pfd, 1, 20) > 0) {
            err = link_read(link, &handlers);
        }
        if (err == ERR_OK && link_is_secure(link) && !has_authed) {
            raw_send_auth(link, who, purpose, with_token);
            has_authed = true;
        }
        if (err == ERR_OK && ctx->is_welcomed && !has_sent && request != NULL) {
            CHECK(link_send_packet(link, request) == ERR_OK);
            has_sent = true;
        }
    }
    link_destroy(&link);
    return err;
}

static void test_blob_access_control(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client cs[2];
    connect_pair(cs, hub.port);
    client_create_channel(&cs[0], "vault");
    CHECK(wait_for(cs, 2, cond_owner_has, "vault"));
    uint64_t vault = client_channel_named(&cs[0], "vault")->id;
    uint64_t general = client_channel_named(&cs[1], "general")->id;

    uint8_t data[5000];
    crypto_random_bytes(data, sizeof(data));
    Attachment att = make_attachment(data, sizeof(data), "secret.pdf");
    client_upload(&cs[0], vault, &att, data);
    uint32_t one = 1;
    CHECK(wait_for(cs, 2, cond_uploads_settled, &one) && cs[0].uploads_done == 1);

    // Bob is not in #vault: the blob does not exist as far as he can tell.
    client_fetch(&cs[1], &att);
    CHECK(wait_for(cs, 2, cond_second_fetch_settled, &one));
    CHECK(cs[1].fetches_done == 0 && cs[1].last_fetch_error == ERR_NO_SUCH_BLOB);

    // Knowing the digest is not proof of possession: he cannot post it.
    Packet post = {0};
    post.type = PACKET_SEND_ATTACHMENT;
    post.data.send_attachment.channel_id = general;
    post.data.send_attachment.text = str_make("", 0);
    post.data.send_attachment.attachment = att;
    RawCtx raw = {0};
    CHECK(raw_session(hub.port, &cs[1], PROTO_AUTH_CHAT, true, &post, &raw) == ERR_OK);
    CHECK(raw.has_error && raw.error == PROTO_ERR_NO_SUCH_BLOB);

    // Nor can he claim it by uploading different bytes under its digest.
    uint8_t forged[5000];
    crypto_random_bytes(forged, sizeof(forged));
    client_upload(&cs[1], general, &att, forged);
    CHECK(wait_for(cs, 2, cond_second_upload_settled, &one));
    CHECK(cs[1].uploads_done == 0 && cs[1].last_upload_error == ERR_INTEGRITY);

    // Once invited to #vault, the same request succeeds.
    client_invite(&cs[0], vault, "bob");
    CHECK(wait_for(cs, 2, cond_second_has, "vault"));
    client_fetch(&cs[1], &att);
    uint32_t two = 2;
    CHECK(wait_for(cs, 2, cond_second_fetch_settled, &two));
    CHECK(cs[1].fetches_done == 1 && cs[1].fetched_size == sizeof(data) &&
          memcmp(cs[1].fetched, data, sizeof(data)) == 0);
    client_stop(&cs[0]);
    client_stop(&cs[1]);
    runner_stop(&hub);
}

static void test_data_link_rules(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client alice = {0};
    client_init(&alice, "alice");
    client_connect(&alice, hub.port);
    CHECK(wait_for(&alice, 1, cond_all_welcomed, NULL));

    // Blob packets on a chat connection are a protocol violation.
    Packet get = {0};
    get.type = PACKET_BLOB_GET;
    RawCtx chat = {0};
    CHECK(raw_session(hub.port, &alice, PROTO_AUTH_CHAT, true, &get, &chat) == ERR_PEER_CLOSED);

    // A data connection never registers anyone and needs a real token.
    RawCtx no_token = {0};
    raw_session(hub.port, &alice, PROTO_AUTH_DATA, false, NULL, &no_token);
    CHECK(!no_token.is_welcomed && no_token.has_error && no_token.error == PROTO_ERR_AUTH_FAILED);

    // Chat packets on a data connection are a protocol violation too.
    Packet text = {0};
    text.type = PACKET_SEND_TEXT;
    text.data.send_text.channel_id = 1;
    text.data.send_text.text = str_from_cstr("wrong link");
    RawCtx data = {0};
    CHECK(raw_session(hub.port, &alice, PROTO_AUTH_DATA, true, &text, &data) == ERR_PEER_CLOSED);
    CHECK(data.is_welcomed);
    client_stop(&alice);
    runner_stop(&hub);
}

// --- Profiles and avatars (Part 5) --------------------------------------------

// A w x h RGBA test picture: a gradient whose colors depend on `seed`.
static uint8_t *make_png(uint8_t seed, uint32_t w, uint32_t h, size_t *out_len) {
    uint8_t *pixels = malloc((size_t)w * h * 4u);
    CHECK(pixels != NULL);
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            uint8_t *px = &pixels[((size_t)y * w + x) * 4u];
            px[0] = (uint8_t)(x + seed);
            px[1] = (uint8_t)(y * 2u + seed);
            px[2] = (uint8_t)(seed * 3u);
            px[3] = 255;
        }
    }
    MediaImage image = {.pixels = pixels, .width = w, .height = h};
    uint8_t *png = NULL;
    CHECK(media_encode_png(&image, &png, out_len) == ERR_OK);
    free(pixels);
    return png;
}

// PNG chunk CRC (ISO 3309), only to build a well-formed test file.
static uint32_t png_crc(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

static void put_be32(uint8_t *out, uint32_t v) {
    out[0] = (uint8_t)(v >> 24);
    out[1] = (uint8_t)(v >> 16);
    out[2] = (uint8_t)(v >> 8);
    out[3] = (uint8_t)v;
}

#define TEST_METADATA "GPS 48.8584N 2.2945E camera SN-0042"

// Splices a tEXt metadata chunk (like EXIF in a photo) right after IHDR.
static uint8_t *png_with_metadata(const uint8_t *png, size_t len, size_t *out_len) {
    static const char body[] = "Comment\0" TEST_METADATA;
    size_t body_len = sizeof(body) - 1u;
    size_t chunk_len = 4u + 4u + body_len + 4u;
    size_t ihdr_end = 8u + 25u;  // Signature, then IHDR (4 + 4 + 13 + 4).
    uint8_t *out = bigbuf_alloc(len + chunk_len);
    CHECK(out != NULL && len > ihdr_end);
    memcpy(out, png, ihdr_end);
    uint8_t *chunk = &out[ihdr_end];
    put_be32(chunk, (uint32_t)body_len);
    memcpy(&chunk[4], "tEXt", 4);
    memcpy(&chunk[8], body, body_len);
    put_be32(&chunk[8 + body_len], png_crc(&chunk[4], 4u + body_len));
    memcpy(&out[ihdr_end + chunk_len], &png[ihdr_end], len - ihdr_end);
    *out_len = len + chunk_len;
    return out;
}

static bool bytes_contain(const uint8_t *hay, size_t len, const char *needle) {
    size_t n = strlen(needle);
    for (size_t i = 0; i + n <= len; i++) {
        if (memcmp(&hay[i], needle, n) == 0) {
            return true;
        }
    }
    return false;
}

static void client_set_avatar(Client *c, const uint8_t *data, size_t len) {
    Attachment att = make_attachment(data, len, "avatar.png");
    uint8_t *copy = bigbuf_alloc(len);
    CHECK(copy != NULL);
    memcpy(copy, data, len);
    NetCommand cmd = {0};
    CHECK(net_command_make_avatar_upload(&att, &copy, &cmd) == ERR_OK);
    client_command(c, &cmd);
}

static void client_set_profile(Client *c, const char *name, const char *status, const char *bio) {
    NetCommand cmd = {0};
    CHECK(net_command_make_set_profile(str_from_cstr(name), str_from_cstr(status), str_from_cstr(bio), &cmd) ==
          ERR_OK);
    client_command(c, &cmd);
}

// arg: const uint64_t * = the profile revision every client must have seen.
static bool cond_profile_rev(Client *cs, size_t n, const void *arg) {
    for (size_t i = 0; i < n; i++) {
        if (cs[i].profile_rev < *(const uint64_t *)arg) {
            return false;
        }
    }
    return true;
}

// Downloads one rendition as bob and checks it against its digest.
static void fetch_rendition(Client cs[2], const AvatarRef *ref, uint8_t **out, size_t *out_len) {
    uint32_t before = cs[1].fetches_done + cs[1].fetches_failed;
    Attachment att = {0};
    memcpy(att.sha256, ref->sha256, sizeof(att.sha256));
    att.size = ref->size;
    client_fetch(&cs[1], &att);
    uint32_t want = before + 1u;
    CHECK(wait_for(cs, 2, cond_second_fetch_settled, &want));
    *out = NULL;
    if (cs[1].fetches_done + cs[1].fetches_failed != want || cs[1].fetched == NULL) {
        return;
    }
    uint8_t sha[ATTACH_SHA256_BYTES];
    crypto_sha256(bytes_make(cs[1].fetched, (size_t)cs[1].fetched_size), sha);
    CHECK(memcmp(sha, ref->sha256, sizeof(sha)) == 0);
    *out = cs[1].fetched;
    *out_len = (size_t)cs[1].fetched_size;
    cs[1].fetched = NULL;  // Ours now.
}

static void check_rendition(Client cs[2], const AvatarRef *ref, uint32_t px) {
    uint8_t *png = NULL;
    size_t len = 0;
    fetch_rendition(cs, ref, &png, &len);
    CHECK(png != NULL && len == ref->size);
    if (png == NULL) {
        return;
    }
    CHECK(!bytes_contain(png, len, TEST_METADATA));  // Metadata never survives.
    MediaImage image = {0};
    CHECK(media_decode_thumbnail(bytes_make(png, len), 4096, &image) == ERR_OK);
    CHECK(image.width == px && image.height == px);
    media_image_free(&image);
    bigbuf_free(png);
}

static void test_profiles_reach_everyone(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client cs[3];
    connect_pair(cs, hub.port);
    cs[0].watch_profile_id = cs[0].user_id;
    cs[1].watch_profile_id = cs[0].user_id;
    client_set_profile(&cs[0], "Alice \xE2\x9C\xBF", "busy", "Hello!\nSecond line.");
    uint64_t rev = 2;  // Accounts start at revision 1 (empty profile).
    CHECK(wait_for(cs, 2, cond_profile_rev, &rev));
    CHECK(strcmp(cs[1].display_name, "Alice \xE2\x9C\xBF") == 0 && strcmp(cs[1].status, "busy") == 0);
    CHECK(!cs[1].avatar.has_avatar);

    // Someone connecting later gets it in the bootstrap.
    client_init(&cs[2], "carol");
    cs[2].watch_profile_id = cs[0].user_id;
    client_connect(&cs[2], hub.port);
    CHECK(wait_for(&cs[2], 1, cond_profile_rev, &rev));
    CHECK(strcmp(cs[2].display_name, "Alice \xE2\x9C\xBF") == 0);
    for (size_t i = 0; i < 3; i++) {
        client_stop(&cs[i]);
    }
    runner_stop(&hub);
}

// Avatar changes are announced as new digests; unchanged ones keep theirs,
// so clients (which cache by digest) download each picture exactly once.
static void test_avatar_cache_invalidation(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client cs[2];
    connect_pair(cs, hub.port);
    cs[0].watch_profile_id = cs[0].user_id;
    cs[1].watch_profile_id = cs[0].user_id;

    size_t plain_len = 0;
    uint8_t *plain = make_png(7, 300, 200, &plain_len);
    size_t photo_len = 0;
    uint8_t *photo = png_with_metadata(plain, plain_len, &photo_len);
    client_set_avatar(&cs[0], photo, photo_len);
    uint64_t rev = 2;
    CHECK(wait_for(cs, 2, cond_profile_rev, &rev) && cs[1].avatar.has_avatar);
    AvatarPair first = cs[1].avatar;
    CHECK(avatar_pair_equal(&first, &cs[0].avatar));
    check_rendition(cs, &first.small, AVATAR_SMALL_PX);
    check_rendition(cs, &first.large, AVATAR_LARGE_PX);

    // A text-only change: new revision, same avatar digests (nothing to fetch).
    client_set_profile(&cs[0], "", "out to lunch", "");
    rev = 3;
    CHECK(wait_for(cs, 2, cond_profile_rev, &rev) && avatar_pair_equal(&cs[1].avatar, &first));

    // A new picture: new digests, and the old renditions are gone.
    size_t other_len = 0;
    uint8_t *other = make_png(99, 128, 128, &other_len);
    client_set_avatar(&cs[0], other, other_len);
    rev = 4;
    CHECK(wait_for(cs, 2, cond_profile_rev, &rev) && cs[1].avatar.has_avatar);
    CHECK(memcmp(cs[1].avatar.small.sha256, first.small.sha256, ATTACH_SHA256_BYTES) != 0);
    CHECK(memcmp(cs[1].avatar.large.sha256, first.large.sha256, ATTACH_SHA256_BYTES) != 0);
    uint8_t *gone = NULL;
    size_t gone_len = 0;
    fetch_rendition(cs, &first.small, &gone, &gone_len);
    CHECK(gone == NULL && cs[1].last_fetch_error == ERR_NO_SUCH_BLOB);

    // Something that is not a picture is refused and changes nothing.
    uint8_t junk[3000];
    crypto_random_bytes(junk, sizeof(junk));
    uint32_t errors = cs[0].error_count + 1u;
    client_set_avatar(&cs[0], junk, sizeof(junk));
    CHECK(wait_for(cs, 1, cond_error_count, &errors) && cs[0].last_error == ERR_UNSUPPORTED_FORMAT);
    CHECK(cs[1].profile_rev == 4);

    NetCommand clear = {0};
    clear.type = NET_CMD_CLEAR_AVATAR;
    client_command(&cs[0], &clear);
    rev = 5;
    CHECK(wait_for(cs, 2, cond_profile_rev, &rev) && !cs[1].avatar.has_avatar);
    bigbuf_free(plain);
    bigbuf_free(photo);
    bigbuf_free(other);
    client_stop(&cs[0]);
    client_stop(&cs[1]);
    runner_stop(&hub);
}

static bool cond_both_ringing(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    return cs[0].call_rings == 1 && cs[1].call_rings == 1;
}

static bool cond_both_answered(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    return cs[0].call_answered == 1 && cs[1].call_answered == 1;
}

static bool cond_bob_saw_state(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    return cs[1].call_states >= 1 && cs[1].call_peer_muted;
}

static bool cond_both_ended(Client *cs, size_t n, const void *arg) {
    (void)n;
    (void)arg;
    return cs[0].call_ended == 1 && cs[1].call_ended == 1;
}

static void test_call_signaling_and_encrypted_relay(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    uint16_t relay_port = hub_udp_port(hub.hub);
    CHECK(relay_port != 0);

    Client cs[2];
    connect_pair(cs, hub.port);
    uint64_t general = client_channel_named(&cs[0], "general")->id;

    MediaCrypto *mc_alice = NULL;
    MediaCrypto *mc_bob = NULL;
    CHECK(media_crypto_create(CRYPTO_ROLE_CLIENT, &mc_alice) == ERR_OK);
    CHECK(media_crypto_create(CRYPTO_ROLE_SERVER, &mc_bob) == ERR_OK);

    // Alice calls with Relay-Only privacy enabled.
    NetCommand start = {0};
    start.type = NET_CMD_CALL_START;
    start.data.call_start.channel_id = general;
    start.data.call_start.want_video = true;
    start.data.call_start.relay_only = true;
    media_crypto_public_key(mc_alice, start.data.call_start.media_pubkey);
    client_command(&cs[0], &start);
    CHECK(wait_for(cs, 2, cond_both_ringing, NULL));
    CHECK(cs[1].call_id == cs[0].call_id && cs[1].call_id != 0);
    // Privacy invariant: peer IP & port MUST be zeroed in Relay-Only mode.
    CHECK(cs[1].call_relay_only && cs[1].call_peer_ip_be == 0 && cs[1].call_peer_udp_port == 0);
    CHECK(cs[1].call_relay_udp_port == relay_port);

    // Bob accepts.
    NetCommand acc = {0};
    acc.type = NET_CMD_CALL_ACCEPT;
    acc.data.call_accept.call_id = cs[1].call_id;
    acc.data.call_accept.want_video = false;
    acc.data.call_accept.relay_only = false;
    media_crypto_public_key(mc_bob, acc.data.call_accept.media_pubkey);
    client_command(&cs[1], &acc);
    CHECK(wait_for(cs, 2, cond_both_answered, NULL));
    // Caller wanted relay-only, so effective mode MUST stay relay-only with 0 peer IP.
    CHECK(cs[0].call_relay_only && cs[0].call_peer_ip_be == 0 && cs[0].call_peer_udp_port == 0);

    // Both derive MediaCrypto keys and exchange an encrypted UDP packet through the hub relay!
    CHECK(media_crypto_derive(mc_alice, cs[0].call_id, cs[0].call_peer_pubkey) == ERR_OK);
    CHECK(media_crypto_derive(mc_bob, cs[1].call_id, cs[1].call_peer_pubkey) == ERR_OK);

    int fd_a = socket(AF_INET, SOCK_DGRAM, 0);
    int fd_b = socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(fd_a >= 0 && fd_b >= 0);
    struct sockaddr_in relay = {0};
    relay.sin_family = AF_INET;
    relay.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    relay.sin_port = htons(relay_port);

    // Both legs send relay registration keepalive.
    uint8_t reg_a[CALL_UDP_RELAY_HDR_BYTES] = {CALL_UDP_RELAY_MAGIC};
    uint8_t reg_b[CALL_UDP_RELAY_HDR_BYTES] = {CALL_UDP_RELAY_MAGIC};
    memcpy(&reg_a[1], cs[0].call_relay_token, PROTO_RELAY_TOKEN_BYTES);
    memcpy(&reg_b[1], cs[1].call_relay_token, PROTO_RELAY_TOKEN_BYTES);
    CHECK(sendto(fd_a, reg_a, sizeof(reg_a), 0, (struct sockaddr *)&relay, sizeof(relay)) == (ssize_t)sizeof(reg_a));
    CHECK(sendto(fd_b, reg_b, sizeof(reg_b), 0, (struct sockaddr *)&relay, sizeof(relay)) == (ssize_t)sizeof(reg_b));
    sleep_ms(30);

    // Alice seals an encrypted media frame and sends via relay -> Bob receives & decrypts.
    const uint8_t msg[] = "encrypted voice frame via hub relay";
    uint8_t wire[CALL_UDP_MAX_DATAGRAM];
    wire[0] = CALL_UDP_RELAY_MAGIC;
    memcpy(&wire[1], cs[0].call_relay_token, PROTO_RELAY_TOKEN_BYTES);
    size_t sealed_len = 0;
    CHECK(media_crypto_seal(mc_alice, 0, bytes_make(msg, sizeof(msg)),
                            &wire[CALL_UDP_RELAY_HDR_BYTES],
                            sizeof(wire) - CALL_UDP_RELAY_HDR_BYTES, &sealed_len) == ERR_OK);
    CHECK(sendto(fd_a, wire, CALL_UDP_RELAY_HDR_BYTES + sealed_len, 0,
                 (struct sockaddr *)&relay, sizeof(relay)) > 0);

    struct pollfd pfd = {.fd = fd_b, .events = POLLIN};
    CHECK(poll(&pfd, 1, 2000) == 1);
    uint8_t rx[CALL_UDP_MAX_DATAGRAM];
    ssize_t rx_n = recvfrom(fd_b, rx, sizeof(rx), 0, NULL, NULL);
    CHECK(rx_n > (ssize_t)CALL_UDP_RELAY_HDR_BYTES && rx[0] == CALL_UDP_RELAY_MAGIC);
    CHECK(memcmp(&rx[1], cs[1].call_relay_token, PROTO_RELAY_TOKEN_BYTES) == 0);
    uint8_t plain[128];
    size_t plain_len = 0;
    CHECK(media_crypto_open(mc_bob, bytes_make(&rx[CALL_UDP_RELAY_HDR_BYTES],
                                               (size_t)rx_n - CALL_UDP_RELAY_HDR_BYTES),
                            NULL, NULL, plain, sizeof(plain), &plain_len) == ERR_OK);
    CHECK(plain_len == sizeof(msg) && memcmp(plain, msg, sizeof(msg)) == 0);

    // Mute state update + hangup.
    NetCommand mst = {0};
    mst.type = NET_CMD_CALL_MEDIA_STATE;
    mst.data.call_media_state.call_id = cs[0].call_id;
    mst.data.call_media_state.is_muted = true;
    client_command(&cs[0], &mst);
    CHECK(wait_for(cs, 2, cond_bob_saw_state, NULL));

    NetCommand hang = {0};
    hang.type = NET_CMD_CALL_HANGUP;
    hang.data.call_hangup.call_id = cs[0].call_id;
    hang.data.call_hangup.reason = PROTO_CALL_END_NORMAL;
    client_command(&cs[0], &hang);
    CHECK(wait_for(cs, 2, cond_both_ended, NULL));

    close(fd_a);
    close(fd_b);
    media_crypto_destroy(&mc_alice);
    media_crypto_destroy(&mc_bob);
    client_stop(&cs[0]);
    client_stop(&cs[1]);
    runner_stop(&hub);
}

static bool cond_ack_received(Client *cs, size_t n, const void *ctx) {
    uint32_t expected = *(const uint32_t *)ctx;
    return n >= 1 && cs[0].acks_seen >= expected && cs[0].channels[0].received >= expected;
}

static void test_optimistic_send_and_ack(void) {
    HubRunner hub = {0};
    CHECK(runner_start(&hub, 100, 100));
    Client cs[2] = {0};
    client_init(&cs[0], "alice");
    client_init(&cs[1], "bob");
    client_connect(&cs[0], hub.port);
    client_connect(&cs[1], hub.port);
    size_t one_ch = 1;
    CHECK(wait_for(cs, 2, cond_all_synced, &one_ch));

    uint64_t ch_id = cs[0].channels[0].id;
    uint64_t nonce = 0x1122334455667788ull;
    CHECK(transport_send_text(cs[0].transport, ch_id, nonce, str_from_cstr("zero latency!")) == ERR_OK);
    uint32_t want = 1;
    CHECK(wait_for(cs, 2, cond_ack_received, &want));
    CHECK(cs[0].last_ack_nonce == nonce);
    CHECK(cs[0].last_ack_channel_id == ch_id);
    CHECK(cs[0].last_ack_message_id != 0 && cs[0].last_ack_message_id == cs[0].last_message_id);
    // Peer receives the broadcast message without a private ACK.
    CHECK(cs[1].acks_seen == 0);

    client_stop(&cs[0]);
    client_stop(&cs[1]);
    runner_stop(&hub);
}

int main(void) {
    if (crypto_init() != ERR_OK) {
        return 1;
    }
    RUN_TEST(test_register_and_login);
    RUN_TEST(test_optimistic_send_and_ack);
    RUN_TEST(test_login_lockout);
    RUN_TEST(test_tokens_tampered_and_expired);
    RUN_TEST(test_sign_out_revokes_session);
    RUN_TEST(test_token_refresh_slides_expiry);
    RUN_TEST(test_password_reset_with_code);
    RUN_TEST(test_hub_identity_is_pinned);
    RUN_TEST(test_token_reclaims_identity);
    RUN_TEST(test_membership_is_enforced_server_side);
    RUN_TEST(test_direct_messages);
    RUN_TEST(test_presence);
    RUN_TEST(test_rate_limit_per_user);
    RUN_TEST(test_hostile_clients_are_dropped);
    RUN_TEST(test_attachment_upload_and_download);
    RUN_TEST(test_blob_access_control);
    RUN_TEST(test_data_link_rules);
    RUN_TEST(test_custom_emotes);
    RUN_TEST(test_reactions_toggle_and_backfill);
    RUN_TEST(test_profiles_reach_everyone);
    RUN_TEST(test_avatar_cache_invalidation);
    RUN_TEST(test_call_signaling_and_encrypted_relay);
    RUN_TEST(test_offline_client_backfills_without_duplicates);
    RUN_TEST(test_fifty_clients_five_channels);
    return test_finish("hub");
}
