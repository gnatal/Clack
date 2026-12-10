#ifndef CLACK_SERVER_HUB_INTERNAL_H
#define CLACK_SERVER_HUB_INTERNAL_H

// Shared between hub.c (event loop, connections) and hub_proto.c (packet
// handlers, fan-out). Not part of the public hub API.

#include <netinet/in.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "blob_store.h"
#include "core/emoji_data.h"
#include "core/profile.h"
#include "crypto/totp.h"
#include "hub.h"
#include "hub_metrics.h"
#include "hub_worker.h"
#include "net/link.h"
#include "net/protocol.h"
#include "net/tls.h"
#include "segment_log.h"
#include "server_db.h"

// Capacity limits. Every table is allocated once at startup, so memory use is
// bounded and known up front.
#define HUB_MAX_USERS          16384u
// Channels and DMs share this table (v6): one DM per pair that ever talked.
#define HUB_MAX_CHANNELS       4096u
#define HUB_MAX_CONNS          1000u
#define HUB_CHANNEL_BITS       (HUB_MAX_CHANNELS / 8u)
#define HUB_DEFAULT_CHANNEL    "general"

// Per-connection transmit buffer, and how it is shared between kinds of
// traffic. Backfill and bootstrap only use space above HUB_LIVE_RESERVE_BYTES,
// so live messages always have room unless the client stops reading.
#define HUB_TX_BUFFER_BYTES    (256u * 1024u)
#define HUB_LIVE_RESERVE_BYTES (64u * 1024u)
#define HUB_SYNC_PAGE_BYTES    (128u * 1024u)
#define HUB_SYNC_PAGE_MESSAGES 256u
// Data connections (blob transfers) a single user may hold open at once.
#define HUB_MAX_DATA_CONNS_PER_USER 2u
// Distinct reaction names on one message (Part 4). Bounds the reaction row a
// client draws under each message and the work an abusive user can cause.
#define HUB_MAX_REACTIONS_PER_MESSAGE 20u
// Accounts (Part 5). Sessions a user may hold at once (one per device):
// signing in on a 21st device signs the oldest one out.
#define HUB_MAX_SESSIONS_PER_USER  20u
#define HUB_DEFAULT_SESSION_TTL_MS (30ll * 24 * 60 * 60 * 1000)
#define HUB_RESET_CODE_TTL_MS      (60ll * 60 * 1000)  // An operator's reset code lasts an hour.
// Wrong passwords before an account starts to be locked out; each further
// failure doubles the lock, up to HUB_MAX_LOGIN_LOCK_MS.
#define HUB_FREE_LOGIN_FAILURES    5u
#define HUB_MAX_LOGIN_LOCK_MS      (15ll * 60 * 1000)
// New accounts hub-wide (each one costs an Argon2id hash).
#define HUB_REGISTER_BURST         10u
#define HUB_REGISTER_PER_SECOND    2u
// Calls (Part 6).
#define HUB_MAX_CALLS              128u
#define HUB_CALL_RING_TIMEOUT_MS   45000ll
// Storage quotas (Part 8): default 100 MiB per user across messages + blobs.
#define HUB_DEFAULT_USER_BYTE_QUOTA (100ull * 1024ull * 1024ull)
// Sender Keys (Part 10). A rotation sends one key per member, so these get
// their own (larger) bucket instead of the per-message one. The mailbox keeps
// the newest epochs per (channel, sender, recipient) for offline members.
#define HUB_SENDER_KEY_BURST       512u
#define HUB_SENDER_KEY_PER_SECOND  64u
#define HUB_SENDER_KEY_KEEP_EPOCHS 32u
// Self-hosting (Part 13). Invites a member may list at once, and how often
// the hub checks whether its TLS certificate files were renewed on disk.
#define HUB_MAX_LISTED_INVITES     100u
#define HUB_BOOTSTRAP_INVITE_TTL_MS (7ll * 24 * 60 * 60 * 1000)
#define HUB_MAINTENANCE_INTERVAL_MS 60000ll
// Messaging productivity (Part 14A). Pins per channel are capped so the
// bootstrap and the client's pin panel stay bounded. Typing indicators are
// ephemeral: at most one per connection per interval, extra ones are dropped
// silently (never an error, never stored). Read cursors get their own small
// per-connection bucket (clients coalesce them to about one a second).
#define HUB_MAX_PINS_PER_CHANNEL   100u
#define HUB_TYPING_INTERVAL_MS     2000ll
#define HUB_READ_CURSOR_BURST      10u
#define HUB_READ_CURSOR_PER_SECOND 2u
// Rows fetched per database call while bootstrapping pins / read cursors.
#define HUB_BOOT_ROW_BATCH         32u
// Messaging productivity (Part 14B): scheduled E2EE messages & personal sync.
#define HUB_MAX_SCHEDULED_PER_USER 64u
#define HUB_SCHEDULED_TICK_BATCH   16u
// Admin HTTP listener (/healthz, /metrics): a handful of short-lived
// connections with fixed buffers and a hard deadline (no slowloris).
#define HUB_ADMIN_MAX_CONNS        8u
#define HUB_ADMIN_REQUEST_BYTES    2048u
#define HUB_ADMIN_RESPONSE_BYTES   16384u
#define HUB_ADMIN_TIMEOUT_MS       3000ll
// Part 15 (protocol v14). User groups are hub-wide and few; device links
// are short-lived pairings between two connections of one account. 2FA
// allows HUB_TOTP_MAX_FAILURES wrong codes per window and gives a person
// HUB_TOTP_CHALLENGE_MS to type one after the password was accepted.
#define HUB_MAX_USER_GROUPS        256u
#define HUB_MAX_DEVICE_LINKS       64u
#define HUB_DEVICE_LINK_TTL_MS     (5ll * 60 * 1000)
#define HUB_TOTP_MAX_FAILURES      5u
#define HUB_TOTP_FAIL_WINDOW_MS    (15ll * 60 * 1000)
#define HUB_TOTP_CHALLENGE_MS      (3ll * 60 * 1000)

typedef struct {
    bool is_active;
    bool is_answered;
    uint64_t call_id;
    uint64_t channel_id;
    int32_t channel_index;
    int32_t caller_user_index;
    uint64_t caller_conn_serial;
    int32_t callee_user_index;  // -1 while ringing a named channel.
    uint64_t callee_conn_serial;
    bool want_video;
    bool caller_relay_only;
    bool callee_relay_only;
    uint8_t caller_pubkey[PROTO_KEY_BYTES];
    uint32_t caller_ip_be;
    uint16_t caller_udp_port;
    uint8_t caller_relay_token[PROTO_RELAY_TOKEN_BYTES];
    uint8_t callee_relay_token[PROTO_RELAY_TOKEN_BYTES];
    bool has_caller_udp;
    struct sockaddr_in caller_udp_addr;
    bool has_callee_udp;
    struct sockaddr_in callee_udp_addr;
    int64_t ring_deadline_ms;
} HubCall;

// What the hub announces about a user (PACKET_PROFILE). Validated text only.
typedef struct {
    uint64_t revision;  // Starts at 1; bumped on every change.
    char display_name[PROFILE_MAX_DISPLAY_NAME_BYTES + 1];
    size_t display_name_len;
    char status[PROFILE_MAX_STATUS_BYTES + 1];
    size_t status_len;
    char bio[PROFILE_MAX_BIO_BYTES + 1];
    size_t bio_len;
    AvatarPair avatar;
    // Part 15: the extras in validated wire form (heap-owned; NULL = all
    // defaults) and the status expiry they carry (wall clock, 0 = never).
    uint8_t *extras_wire;
    size_t extras_len;
    int64_t status_expires_at_ms;
} HubProfile;

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    size_t name_len;
    uint8_t token_hash[SDB_TOKEN_HASH_BYTES];  // Pre-v5 claim only.
    bool has_password;
    uint32_t online_count;  // Open authenticated connections.
    TokenBucket bucket;
    uint8_t channel_bits[HUB_CHANNEL_BITS];  // Bit i: member of channels[i].
    HubProfile profile;
    // Login throttling (memory only: a restart forgives, which is fine).
    uint32_t failed_logins;
    int64_t locked_until_ms;  // Monotonic clock.
    bool is_avatar_pending;   // One avatar normalization at a time.
    // Storage DoS quota (Part 8): persisted message + blob bytes and in-flight
    // upload reservations, enforced prior to disk append.
    uint64_t stored_bytes;
    uint64_t pending_upload_bytes;
    // Part 9: published signed E2EE identity bundle.
    bool has_e2ee_key;
    E2eePublicBundle e2ee_key;
    // Part 10: Sender Key relays (separate from the message bucket).
    TokenBucket sender_key_bucket;
    // Part 15: aggregated presence of the user's chat connections, and
    // account deletion (the row and name stay; nobody can sign in).
    ProtoPresence presence;
    bool is_deactivated;
} HubUser;

// Part 15: a named set of users (@group mentions). Only its creator edits it.
typedef struct {
    uint64_t id;
    uint64_t creator_id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    size_t name_len;
    uint32_t member_count;
    uint64_t member_ids[PROTO_MAX_GROUP_MEMBERS];  // Strictly ascending.
} HubUserGroup;

// Part 15: one pairing in flight between two connections of one account.
typedef struct {
    uint64_t link_id;           // 0 = free slot.
    int32_t user_index;
    uint64_t requester_serial;  // The new device.
    uint64_t responder_serial;  // 0 until a device OFFERs.
    int64_t deadline_ms;        // Monotonic.
} HubDeviceLink;

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];  // Empty for a DM.
    size_t name_len;
    // Direct messages (v6): exactly these two users (lower id first; equal
    // for notes to self) are its members, forever. Nobody can be invited.
    bool is_dm;
    uint64_t dm_user_ids[2];
    // Part 10: who created the #channel (0 = the server, e.g. #general).
    // Only the creator may remove other members.
    uint64_t creator_id;
} HubChannel;

typedef struct {
    uint64_t id;
    uint64_t creator_id;
    char name[EMOJI_MAX_NAME_BYTES + 1];
    size_t name_len;
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;
} HubEmote;

// After AUTH the hub streams the initial state in phases, a little at a time
// as the transmit buffer drains (a large directory never blocks the loop).
typedef enum {
    BOOT_USERS,       // Every user, with presence.
    BOOT_PROFILES,    // Every profile that was ever changed (revision > 1).
    BOOT_IDENTITIES,  // Every published signed E2EE public key bundle (Part 9).
    // Sender Keys addressed to this user (Part 10). Before BOOT_CHANNELS so
    // every key arrives before the client can SYNC the channel it decrypts.
    BOOT_SENDER_KEYS,
    BOOT_CHANNELS,    // Channels this user belongs to.
    BOOT_MEMBERS,     // Members of those channels.
    BOOT_PINS,        // Pinned messages of those channels (Part 14A).
    BOOT_READ_CURSORS, // Own read cursors, plus members' shared ones (Part 14A).
    BOOT_BOOKMARKS,   // User's own encrypted Later/Reminders sync blob (Part 14B).
    BOOT_EMOTES,      // Custom emotes (hub-wide).
    BOOT_USER_GROUPS, // User groups (hub-wide, Part 15).
    BOOT_DONE,
} BootPhase;

typedef struct {
    int fd;               // -1 = free slot.
    int64_t deadline_ms;  // Monotonic: the whole exchange must finish by then.
    size_t request_len;
    char request[HUB_ADMIN_REQUEST_BYTES];
    bool is_responding;
    size_t response_len;
    size_t response_sent;
    char response[HUB_ADMIN_RESPONSE_BYTES];
} HubAdminConn;

typedef struct {
    Link *link;
    uint64_t serial;     // Unique per connection: how worker results find it again.
    int32_t user_index;  // -1 until AUTH succeeds. Identity comes ONLY from here.
    // A password is being checked on the worker. The connection is not read
    // meanwhile (no POLLIN), so nothing can be pipelined behind the AUTH.
    bool is_auth_pending;
    uint64_t session_id;  // The session this connection signed in with.
    int64_t auth_deadline_ms;
    bool should_close;   // Closed at the end of the loop iteration (never mid-dispatch).
    ErrCode close_reason;
    BootPhase boot_phase;
    uint32_t boot_i;
    uint32_t boot_j;
    uint64_t boot_sender_key_row;  // BOOT_SENDER_KEYS cursor (mailbox row id).
    uint64_t boot_after_id;  // BOOT_PINS / BOOT_READ_CURSORS cursor within boot_i's channel.
    // Part 14A: per-connection limits for ephemeral and cursor traffic.
    int64_t last_typing_ms;   // Monotonic; 0 = never.
    TokenBucket read_cursor_bucket;
    // Part 15: what this device asked for (ONLINE until it says otherwise),
    // one password check at a time, and the sign-in 2FA challenge (the
    // password was right; user_index stays -1 until the code is too).
    ProtoPresence presence;
    bool is_account_job_pending;
    bool is_totp_pending;
    int32_t totp_user_index;
    // Bit i: this connection finished SYNC for channels[i] and now receives
    // live messages for it. Until then live messages are held back, so every
    // client sees each channel's ids strictly increasing (see docs).
    uint8_t synced_bits[HUB_CHANNEL_BITS];

    // --- Data connections only (AUTH purpose = data, Part 3) ---
    bool is_data;
    BlobWriter *upload;            // Active upload, or NULL.
    uint64_t upload_reserved_bytes; // Quota bytes reserved for active upload.
    int download_fd;               // Active download (-1 = none).
    uint8_t download_sha[ATTACH_SHA256_BYTES];
    uint64_t download_size;
    uint64_t download_offset;
} HubConn;

struct Hub {
    HubConfig config;
    ServerDb *db;
    BlobStore *blobs;
    int listen_fd;
    int listen_fd_v6;  // Part 13: ::1 next to 127.0.0.1 for --local (-1 = none).
    uint16_t port;
    int udp_fd;          // Part 6: encrypted UDP media relay & STUN-lite socket.
    uint16_t udp_port;
    int wake_read_fd;
    int wake_write_fd;
    atomic_bool should_stop;

    HubUser *users;  // Sorted by id (ids only grow), HUB_MAX_USERS capacity.
    uint32_t user_count;
    HubChannel *channels;  // Sorted by id, HUB_MAX_CHANNELS capacity.
    uint32_t channel_count;
    HubEmote *emotes;  // Registration order, EMOTE_MAX_COUNT capacity.
    uint32_t emote_count;
    uint64_t last_reaction_seq;  // Highest reaction seq handed out.
    HubConn *conns[HUB_MAX_CONNS];
    uint32_t conn_count;
    uint64_t next_conn_serial;

    // Accounts (Part 5).
    LinkIdentity identity;  // SECRET: signs every hello.
    uint8_t token_key[AUTH_TOKEN_KEY_BYTES];  // SECRET: signs session tokens.
    HubWorker *worker;
    TokenBucket register_bucket;  // Hub-wide: new accounts per second.

    // Calls (Part 6).
    HubCall *calls;
    uint64_t next_call_id;

    // Append-only mmap segment storage & zero-copy fan-out buffer (Part 8).
    SegmentLog *seglog;
    uint64_t next_message_id;
    uint8_t *fanout_buf;  // PROTO_MAX_PACKET_BYTES, allocated once at startup.

    // Self-hosting (Part 13).
    char workspace_name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];
    TlsContext *tls_ctx;           // Non-NULL: every connection is TLS 1.3.
    int64_t tls_cert_mtime_s;      // Renewal detection (maintenance tick).
    int64_t tls_key_mtime_s;
    int64_t next_maintenance_ms;
    atomic_bool should_reload;     // Set by hub_request_reload (SIGHUP).
    int admin_fd;                  // -1 when there is no admin listener.
    uint16_t admin_port;
    HubAdminConn *admin_conns;     // HUB_ADMIN_MAX_CONNS slots.
    HubMetrics metrics;
    uint64_t boot_segment_records;     // messages_stored_total = now - this.
    char seg_dir[HUB_MAX_PATH_BYTES];  // Resolved segment directory (health, backup).
    // Messaging productivity (Part 14B).
    int64_t next_scheduled_wall_ms;    // 0 when no scheduled messages are pending.
    uint8_t *scratch_blob_buf;         // PROTO_MAX_BOOKMARK_BLOB_BYTES, allocated once.
    uint8_t *scratch_ct_buf;           // PROTO_MAX_E2EE_BYTES, allocated once.
    // Part 15 (protocol v14).
    HubUserGroup *user_groups;  // Sorted by id, HUB_MAX_USER_GROUPS capacity.
    uint32_t user_group_count;
    HubDeviceLink device_links[HUB_MAX_DEVICE_LINKS];
    int64_t next_status_expiry_ms;  // Wall clock; 0 = no status expires.
};

// --- Bit sets ---
bool hub_bit_get(const uint8_t *bits, uint32_t index);
void hub_bit_set(uint8_t *bits, uint32_t index, bool value);

// --- Lookups (return -1 when absent) ---
int32_t hub_find_user_by_id(const Hub *hub, uint64_t id);
int32_t hub_find_user_by_name(const Hub *hub, StrSlice name);
int32_t hub_find_channel_by_id(const Hub *hub, uint64_t id);
int32_t hub_find_channel_by_name(const Hub *hub, StrSlice name);
bool hub_is_member(const Hub *hub, int32_t user_index, int32_t channel_index);

// --- State changes shared by startup and handlers ---
// Appends a user/channel (ids must be larger than every existing id).
ErrCode hub_append_user(Hub *hub, uint64_t id, StrSlice name, const uint8_t *token_hash,
                        int32_t *out_index);
ErrCode hub_append_channel(Hub *hub, uint64_t id, StrSlice name, int32_t *out_index);
// Both users must exist; lo <= hi.
ErrCode hub_append_dm_channel(Hub *hub, uint64_t id, uint64_t lo, uint64_t hi, int32_t *out_index);
// The DM between two users (any order), or -1.
int32_t hub_find_dm(const Hub *hub, uint64_t user_a, uint64_t user_b);

// --- Outbound helpers (hub_proto.c) ---
// Queues a packet; a full buffer marks the connection as a slow consumer.
void hub_send(HubConn *conn, const Packet *packet);
// Zero-copy raw-frame send (pre-encoded payload from fanout_buf or mmap).
void hub_send_raw(HubConn *conn, const ProtoFrameHeader *hdr, ByteSlice encoded_payload);
void hub_close_conn_later(HubConn *conn, ErrCode reason);
void hub_send_error(HubConn *conn, ProtoError code, uint64_t channel_id);
// Presence change or new user: tells every authenticated connection.
void hub_broadcast_user(Hub *hub, int32_t user_index);
// Sends a packet to every authenticated chat connection.
void hub_broadcast(Hub *hub, const Packet *packet);
HubConn *hub_find_conn_by_serial(Hub *hub, uint64_t serial);
// True while bootstrap may queue another packet without eating the live reserve.
bool hub_boot_has_room(const HubConn *conn);
// Streams the next part of the initial state, if any, while buffer room lasts.
void hub_pump_bootstrap(Hub *hub, HubConn *conn);
// Dispatches one packet from an established connection.
ErrCode hub_handle_packet(Hub *hub, HubConn *conn, const Packet *packet);
// Rate limiting shared by every handler: sends RATE_LIMITED and returns false
// when the user's bucket is empty.
bool hub_take_token(Hub *hub, HubConn *conn, uint64_t channel_id);
// Overflow-safe per-user storage byte quota check (Part 8).
bool hub_quota_allows(const Hub *hub, int32_t user_index, uint64_t add_bytes);
// Delivers a pre-encoded frame directly to every synced member connection.
void hub_fan_out_raw(Hub *hub, int32_t channel_index, const ProtoFrameHeader *hdr,
                     ByteSlice encoded_payload);
// Delivers a stored message/reaction to every synced member connection.
void hub_fan_out_message(Hub *hub, int32_t channel_index, const Packet *message);
// Encodes once, checks per-user byte quota, appends to the mmap segment log,
// sends optional MESSAGE_ACK, and fans out zero-copy to synced channel members.
ErrCode hub_persist_and_fan_out_message(Hub *hub, HubConn *sender, int32_t channel_index,
                                        Packet *msg, uint8_t frame_flags, uint64_t client_nonce);

// --- Membership removal & Sender Keys (hub_group.c, Part 10) ---
ErrCode hub_handle_leave_channel(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_kick(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_send_sender_key(Hub *hub, HubConn *conn, const Packet *packet);
// Bootstrap phase BOOT_SENDER_KEYS.
void hub_boot_sender_keys(Hub *hub, HubConn *conn);
// Sends to every authenticated chat connection of one user.
void hub_send_to_user(Hub *hub, int32_t user_index, const Packet *p);
// Sends to every authenticated chat connection of the channel's members.
void hub_send_to_members(Hub *hub, int32_t channel_index, const Packet *p);

// --- Pins, typing, read cursors, scheduled messages & bookmarks (hub_productivity.c, Part 14) ---
ErrCode hub_handle_pin_set(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_typing(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_read_cursor(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_scheduled_create(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_scheduled_cancel(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_scheduled_list(Hub *hub, HubConn *conn);
ErrCode hub_handle_bookmark_sync(Hub *hub, HubConn *conn, const Packet *packet);
// Bootstrap phases BOOT_PINS, BOOT_READ_CURSORS, and BOOT_BOOKMARKS.
void hub_boot_pins(Hub *hub, HubConn *conn);
void hub_boot_read_cursors(Hub *hub, HubConn *conn);
void hub_boot_bookmarks(Hub *hub, HubConn *conn);
// Scheduled delivery timer tick & startup refresh.
void hub_scheduled_refresh_next(Hub *hub);
void hub_scheduled_tick(Hub *hub);
// Starts a connection's read-cursor bucket full.
void hub_productivity_init_conn(HubConn *conn, int64_t now_ms);

// --- Emotes and reactions (hub_emoji.c) ---
ErrCode hub_load_emotes(Hub *hub);
ErrCode hub_handle_emote_add(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_react(Hub *hub, HubConn *conn, const Packet *packet);
// Bootstrap phase BOOT_EMOTES.
void hub_boot_emotes(Hub *hub, HubConn *conn);
// Sends reaction changes in a channel after `after_seq` within `budget`
// bytes. Returns the last seq sent (or after_seq) and whether more remain.
ErrCode hub_sync_reactions(Hub *hub, HubConn *conn, uint64_t channel_id, uint64_t after_seq, size_t budget,
                           uint64_t *out_last_seq, bool *out_has_more);

// --- Accounts (hub_auth.c) ---
// Loads the identity and token keys, creating them on first start.
ErrCode hub_load_keys(Hub *hub);
ErrCode hub_handle_auth(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_sign_out(Hub *hub, HubConn *conn);
// A password job came back from the worker.
void hub_auth_on_result(Hub *hub, HubJob *job);
// Applies a pending profile change for the appended user (startup).
void hub_user_load_profile(HubUser *user, const SdbUser *row);
// Signs `index` in on `conn` after its password (and 2FA code) were accepted.
void hub_accept_with_password(Hub *hub, HubConn *conn, int32_t index);
// Revokes the session-holding connections of a user except `keep`.
void hub_close_user_conns(Hub *hub, int32_t index, const HubConn *keep);
// A new session row and its signed token.
ErrCode hub_issue_session(Hub *hub, int32_t index, uint8_t out_token[AUTH_TOKEN_BYTES], uint64_t *out_session_id);
void hub_note_failed_login(Hub *hub, uint64_t user_id);
// Refuses a sign-in: ERROR, then close.
void hub_refuse(Hub *hub, HubConn *conn, ErrCode err);

// --- Presence, groups and account security (hub_account.c, Part 15) ---
ErrCode hub_handle_set_presence(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_user_group_set(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_change_password(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_delete_account(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_totp(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_key_backup(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_device_link(Hub *hub, HubConn *conn, const Packet *packet);
// A sign-in that passed the password: TOTP_VERIFY from a parked connection.
ErrCode hub_handle_totp_verify(Hub *hub, HubConn *conn, const Packet *packet);
// After a correct password: true when the account needs a 2FA code first
// (the challenge has been sent and the connection is parked).
bool hub_totp_challenge_if_enabled(Hub *hub, HubConn *conn, int32_t index);
// ProtoAccountFlags for WELCOME.
uint8_t hub_account_flags(Hub *hub, int32_t index);
// Recomputes a user's presence from their chat connections, counting
// `joining` (not yet signed in) and ignoring `leaving` (either may be NULL);
// broadcasts USER when it changed.
void hub_refresh_presence(Hub *hub, int32_t index, const HubConn *joining, const HubConn *leaving);
ErrCode hub_load_user_groups(Hub *hub);
void hub_boot_user_groups(Hub *hub, HubConn *conn);
// A group with this name exists (user names and group names never collide).
bool hub_user_group_name_taken(const Hub *hub, StrSlice name);
// Account-scoped worker jobs (CHANGE_PASSWORD, VERIFY_FOR_ACTION).
void hub_account_on_result(Hub *hub, HubJob *job);
// Clears statuses whose time has come (maintenance tick) and frees links past their deadline.
void hub_account_tick(Hub *hub, int64_t now_mono_ms);
void hub_account_on_conn_close(Hub *hub, const HubConn *conn);
// Recomputes hub->next_status_expiry_ms after a profile change.
void hub_note_status_expiry(Hub *hub, int64_t expires_at_ms);
void hub_account_free(Hub *hub);
// A deleted account leaves every group; groups it created are deleted.
void hub_user_groups_forget_user(Hub *hub, uint64_t user_id);

// --- Profiles (hub_profile.c) ---
ErrCode hub_handle_set_profile(Hub *hub, HubConn *conn, const Packet *packet);
// Stores and broadcasts a SET_PROFILE-shaped change for `user` (no rate limit).
ErrCode hub_profile_apply(Hub *hub, HubUser *user, const Packet *packet);
ErrCode hub_handle_set_avatar(Hub *hub, HubConn *conn, const Packet *packet);
void hub_profile_on_result(Hub *hub, HubJob *job);
void hub_boot_profiles(Hub *hub, HubConn *conn);
Packet hub_profile_packet(const HubUser *user);

// --- Blobs (hub_blob.c) ---
ErrCode hub_handle_blob_packet(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_send_attachment(Hub *hub, HubConn *conn, const Packet *packet);
// Streams the active download while the transmit buffer has room.
void hub_pump_download(Hub *hub, HubConn *conn);
bool hub_conn_has_download_work(const HubConn *conn);
// Aborts any upload and closes any download (connection teardown).
void hub_conn_release_transfers(Hub *hub, HubConn *conn);

// --- Calls and UDP relay (hub_call.c, Part 6) ---
ErrCode hub_call_open_udp(Hub *hub);
void hub_call_on_udp_readable(Hub *hub);
ErrCode hub_handle_call_start(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_call_accept(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_call_hangup(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_call_media_state(Hub *hub, HubConn *conn, const Packet *packet);
void hub_call_on_conn_close(Hub *hub, const HubConn *conn);
void hub_call_check_deadlines(Hub *hub, int64_t now);
int64_t hub_call_next_deadline(const Hub *hub);
void hub_call_cleanup_all(Hub *hub);

int64_t hub_wall_clock_ms(void);

// --- Workspace info & invites (hub_invite.c, Part 13) ---
void hub_send_workspace_info(Hub *hub, HubConn *conn);
ErrCode hub_handle_invite_link_create(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_invite_link_revoke(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_invite_link_list(Hub *hub, HubConn *conn);
// Registration policy for a new account named `name` with an optional
// invite (canonical code). ERR_OK, ERR_REGISTRATION_CLOSED or
// ERR_INVALID_INVITE. Read-only: the invite is spent in hub_create_account.
ErrCode hub_check_registration(Hub *hub, StrSlice name, bool has_invite, const char *invite_code);

// --- Live settings, TLS, maintenance (hub_ops.c, Part 13) ---
// Validates the workspace name and loads TLS (no silent plaintext fallback).
ErrCode hub_ops_init(Hub *hub);
// SIGHUP: asks the config's reload_fn for new live settings and applies them.
void hub_reload(Hub *hub);
// Once a minute: picks up renewed TLS certificate files.
void hub_maintenance(Hub *hub, int64_t now_ms);

// --- Listening sockets (hub.c, Part 13) ---
// Binds host:port ("::" = IPv6 dual-stack with IPV6_V6ONLY off; IPv4, IPv6
// literals and names resolved with getaddrinfo), non-blocking, listening.
ErrCode hub_open_tcp_listener(const char *host, uint16_t port, int backlog, int *out_fd, uint16_t *out_port);

// --- Admin HTTP listener (hub_admin.c, Part 13) ---
ErrCode hub_admin_open(Hub *hub);
void hub_admin_close(Hub *hub);
// Appends the admin listener and live admin connections to fds; returns the count.
nfds_t hub_admin_poll_fds(const Hub *hub, struct pollfd *fds);
// Handles readiness for the fds hub_admin_poll_fds filled in.
void hub_admin_on_poll(Hub *hub, const struct pollfd *fds, nfds_t count, int64_t now_ms);
int64_t hub_admin_next_deadline(const Hub *hub);
// Live gauges for /metrics and /healthz.
void hub_collect_gauges(Hub *hub, HubGauges *out);

#endif
