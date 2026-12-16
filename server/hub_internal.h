#ifndef CLACK_SERVER_HUB_INTERNAL_H
#define CLACK_SERVER_HUB_INTERNAL_H

// Shared between hub.c (event loop, connections) and hub_proto.c (packet
// handlers, fan-out). Not part of the public hub API.

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "blob_store.h"
#include "core/emoji_data.h"
#include "core/profile.h"
#include "crypto/totp.h"
#include "hub.h"
#include "hub_metrics.h"
#include "audit_log.h"
#include "hub_worker.h"
#include "net/link.h"
#include "net/protocol.h"
#include "net/tls.h"
#include "platform/plat_net.h"
#include "retention.h"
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
#define HUB_ADMIN_REQUEST_BYTES    8192u   // Part 21: room for SCIM bodies.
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
// Part 16 (protocol v15). Documents per channel, ops per document (key
// shares count against their own pseudo-document 0) and ops per DOC_SYNC
// page. Directory entries are streamed like the bootstrap.
#define HUB_MAX_DOCS_PER_CHANNEL   64u
#define HUB_MAX_OPS_PER_DOC        20000u
#define HUB_DOC_SYNC_PAGE_OPS      128u
#define HUB_DOC_SYNC_PAGE_BYTES    (96u * 1024u)
// Part 19 (protocol v17): Group Huddles SFU relay & per-sender rate limits.
#define HUB_MAX_HUDDLES            32u
#define HUB_HUDDLE_MAX_BYTES_PER_SEC (512u * 1024u)  // Per-sender video/screen cap.
#define HUB_HUDDLE_AUDIO_HEADROOM    (32u * 1024u)   // Extra headroom for audio/control.
// Part 21 (protocol v19): administration, moderation, retention, compliance.
#define HUB_MAX_BARRIERS           64u
#define HUB_ADMIN_PAGE             100u    // Rows per admin listing page.
#define HUB_AUDIT_PAGE_MAX         200u
#define HUB_RETENTION_INTERVAL_MS  (6ll * 60 * 60 * 1000)  // Automatic runs (wall clock).
#define HUB_SSO_REPLAY_SLOTS       256u    // Recently used ID token nonces.

typedef struct {
    bool is_active;
    int32_t user_index;
    uint64_t user_id;
    uint64_t conn_serial;
    uint8_t state_flags;
    uint8_t media_pubkey[PROTO_KEY_BYTES];
    uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
    bool has_udp;
    struct sockaddr_in udp_addr;
    // Per-sender SFU bandwidth cap (prevents 1-to-N video amplification).
    int64_t rate_window_start_ms;
    uint64_t rate_window_bytes;
    uint64_t dropped_packets;
} HubHuddleParticipant;

typedef struct {
    bool is_active;
    uint64_t huddle_id;
    uint64_t channel_id;
    int32_t channel_index;
    uint64_t thread_id;
    uint8_t participant_count;
    HubHuddleParticipant participants[PROTO_HUDDLE_MAX_PARTICIPANTS];
} HubHuddle;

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
    // Part 16: guests see only the people they share a channel with.
    ProtoGuestKind guest_kind;
    // Part 16: the id E2EE binds in shared channels (hub_global_user_id).
    uint64_t global_id;
    // Part 16: a person on a federated hub ("name@label"): no password, no
    // connections; their messages and keys arrive through fed_peer's link.
    bool is_remote;
    uint32_t fed_peer;
    // Part 21: the stored role (MEMBER, ADMIN or OWNER; guests are told
    // apart by guest_kind), an admin ban (reversible), the per-user quota
    // override (0 = the hub default) and whether the account signs in via SSO.
    ProtoRole role;
    bool is_banned;
    uint64_t quota_bytes;
    bool is_sso;
    int64_t created_at_ms;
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
    // Part 16 (protocol v15).
    bool is_group_dm;          // 3..9 fixed members; no name on the wire.
    ProtoVisibility visibility;
    bool is_archived;          // Read-only.
    bool is_deleted;           // Gone: no members, never announced, name freed.
    char topic[PROTO_MAX_TOPIC_BYTES + 1];
    size_t topic_len;
    char description[PROTO_MAX_DESCRIPTION_BYTES + 1];
    size_t description_len;
    int64_t created_at_ms;
    uint32_t member_count;     // Kept by hub_set_membership.
    uint32_t member_epoch;     // Bumped whenever someone leaves or is removed.
    uint64_t docs_rev;         // Highest document op seq (0 = none).
    uint32_t doc_count;        // Documents (key shares' pseudo-document included).
    // Federation: shared with fed_peer's hub; members bind crypto_id.
    bool is_shared;
    uint32_t fed_peer;
    uint64_t crypto_id;
    // Part 21: who may post, and the channel's managers (ascending ids).
    ProtoPostingPolicy posting_policy;
    uint8_t manager_count;
    uint64_t manager_ids[PROTO_MAX_CHANNEL_MANAGERS];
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
    BOOT_HUDDLES,     // Active channel huddles (Part 19).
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
    // Part 16: a federation link to peer fed_peer (never a user session).
    bool is_fed;
    uint32_t fed_peer;
    // Part 16: the public channel directory being streamed (CHANNEL_LIST_PUBLIC).
    bool is_listing_directory;
    bool is_admin_listing;  // Part 21: the listing includes private channels.
    uint32_t list_i;
    uint32_t list_count;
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

#define HUB_FED_RELAY_MAP_CAP 256u

typedef struct {
    uint64_t crypto_id;
    uint64_t remote_id;
    uint64_t local_id;
} HubFedRelayEntry;

// Part 16 / Part 20: the state of one federation peer's link.
typedef struct {
    HubConn *conn;        // The live link, or NULL. Borrowed from Hub.conns.
    int dial_fd;          // A connect in progress (-1 = none).
    int64_t next_dial_ms; // Monotonic.
    uint64_t tx_seq;      // Last envelope seq sent (starts at boot wall time * 1000).
    uint64_t rx_seq;      // Last envelope seq accepted.
    bool has_hello_in;    // Their HELLO arrived on conn.
    bool has_hello_out;   // Ours was sent on conn.
    int32_t channel_index;  // Primary shared channel here (-1 until prepared).
    uint64_t crypto_id;     // Primary channel crypto_id.
    // Part 20: multi-channel table (includes primary at index 0).
    int32_t channel_indexes[HUB_MAX_FED_CHANNELS];
    uint64_t crypto_ids[HUB_MAX_FED_CHANNELS];
    uint32_t channel_count;
    // Part 20: remote <-> local message id map for threads, edits, deletes, reactions.
    HubFedRelayEntry relay_map[HUB_FED_RELAY_MAP_CAP];
    uint32_t relay_map_pos;
    uint32_t relay_map_count;
    TlsContext *tls_client_ctx;  // Non-NULL when peer->use_tls is true.
} HubFedLink;

// Part 21: single sign-on state (hub_sso.c).
typedef struct HubSso HubSso;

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

    // Calls (Part 6) & Group Huddles (Part 19).
    HubCall *calls;
    HubHuddle *huddles;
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
    // Part 16: one link per federation peer (config.fed_peers).
    HubFedLink fed[HUB_MAX_FED_PEERS];
    // Part 21 (protocol v19).
    ProtoEmojiPolicy emoji_policy;
    uint32_t retention_default_days;   // 0 = keep forever.
    RetentionRule *retention_rules;    // Per-channel overrides, HUB_MAX_CHANNELS capacity.
    uint32_t retention_rule_count;
    uint64_t barriers[HUB_MAX_BARRIERS][2];  // User group id pairs, lower first.
    uint32_t barrier_count;
    int64_t last_gc_at_ms;
    int64_t scim_denied_audit_ms;  // Wall clock of the last audited bad SCIM token.
    uint64_t last_gc_bytes;
    int64_t next_retention_wall_ms;
    int64_t policy_issued_at_ms;       // When the signed compliance policy was made.
    uint8_t policy_signature[PROTO_SIGNATURE_BYTES];
    HubSso *sso;                       // NULL when SSO is off (hub_sso.c).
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
// Part 16: the one place membership bits change (keeps member_count right).
// Persisting the change is the caller's job.
void hub_set_membership(Hub *hub, int32_t channel_index, int32_t user_index, bool is_member);
// Part 16: a group DM with exactly these members (ascending), or -1.
int32_t hub_find_group_dm(const Hub *hub, const uint64_t *member_ids, size_t count);
ErrCode hub_append_group_dm_channel(Hub *hub, uint64_t id, int32_t *out_index);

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

// --- Channels (hub_channels.c, Part 16) ---
// The CHANNEL packet announcing a channel (the topic and description borrow
// the channel's storage).
Packet hub_channel_packet(const Hub *hub, const HubChannel *channel);
// Sends CHANNEL to every member's connections (after a change).
void hub_announce_channel(Hub *hub, int32_t channel_index);
// Gives a user (all their connections) the channel and its member list.
void hub_introduce_channel(Hub *hub, int32_t channel_index, int32_t user_index);
// Adds and persists a member, introduces the channel to them and tells the
// other members (and reveals people to guests on either side).
ErrCode hub_join_member(Hub *hub, int32_t channel_index, int32_t user_index);
ErrCode hub_handle_channel_list_public(Hub *hub, HubConn *conn);
ErrCode hub_handle_channel_join(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_channel_update(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_open_group_dm(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_convert_group_dm(Hub *hub, HubConn *conn, const Packet *packet);
// Streams the public directory while the transmit buffer has room.
void hub_pump_directory(Hub *hub, HubConn *conn);
// True (and an ARCHIVED error sent) when the channel is read-only.
bool hub_refuse_if_archived(Hub *hub, HubConn *conn, int32_t channel_index);
// A member left or was removed: bump and persist the member epoch, then
// re-announce the channel to the remaining members.
ErrCode hub_note_departure(Hub *hub, int32_t channel_index);

// --- Documents & sidebar (hub_docs.c, Part 16) ---
ErrCode hub_handle_doc_op(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_doc_sync(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_sidebar_sync(Hub *hub, HubConn *conn, const Packet *packet);
// Bootstrap: the user's own encrypted sidebar layout (with the bookmarks phase).
void hub_boot_sidebar(Hub *hub, HubConn *conn);
// Startup: per-channel document counts and revisions.
ErrCode hub_load_docs(Hub *hub);

// --- Guests (hub_guest.c, Part 16) ---
// Whether `viewer` may learn about `subject` (directory, profile, keys,
// DMs). Members see everyone; a guest sees themselves and the people they
// share a (not deleted) channel with.
bool hub_user_can_see(const Hub *hub, int32_t viewer_index, int32_t subject_index);
bool hub_user_is_guest(const Hub *hub, int32_t user_index);
// Sends `p` (about `subject_index`) to every chat connection allowed to see it.
void hub_broadcast_about(Hub *hub, int32_t subject_index, const Packet *p);
// Sends `p` to every chat connection of a non-guest account.
void hub_broadcast_to_members_only(Hub *hub, const Packet *p);
// After `user_index` joined a channel: guests on either side learn about the
// people they can now see (USER, PROFILE and identity key).
void hub_guest_reveal_channel(Hub *hub, int32_t channel_index, int32_t user_index);
// Sends USER, PROFILE (if any) and IDENTITY_KEY (if any) of subject to viewer.
void hub_reveal_user(Hub *hub, int32_t viewer_index, int32_t subject_index);
ErrCode hub_handle_guest_invite_create(Hub *hub, HubConn *conn, const Packet *packet);  // hub_invite.c.
// What a spent invite grants: nothing special (kind NONE: #general), or
// guest access to these channels.
typedef struct {
    ProtoGuestKind kind;
    uint64_t channel_ids[PROTO_MAX_GUEST_CHANNELS];
    size_t count;
} HubGuestGrant;
// After a REGISTER spent an invite: a guest invite marks the account a guest
// and stores its memberships (instead of #general). Runs inside the open
// account transaction; memory is updated by the caller after commit.
ErrCode hub_guest_apply_invite(Hub *hub, const uint8_t invite_hash[SDB_INVITE_HASH_BYTES], uint64_t user_id,
                               int64_t now_ms, HubGuestGrant *out_grant);
// Applies a committed grant to the new account in memory and tells the
// channels' members.
void hub_guest_join_granted(Hub *hub, int32_t user_index, const HubGuestGrant *grant);
// The deterministic id E2EE binds for a local user in shared channels.
uint64_t hub_global_user_id(const uint8_t hub_identity[AUTH_IDENTITY_PUBLIC_BYTES], uint64_t user_id);

// --- Profiles (hub_profile.c) ---
ErrCode hub_handle_set_profile(Hub *hub, HubConn *conn, const Packet *packet);
// Stores and broadcasts a SET_PROFILE-shaped change for `user` (no rate limit).
ErrCode hub_profile_apply(Hub *hub, HubUser *user, const Packet *packet);
ErrCode hub_handle_set_avatar(Hub *hub, HubConn *conn, const Packet *packet);
void hub_profile_on_result(Hub *hub, HubJob *job);
void hub_boot_profiles(Hub *hub, HubConn *conn);
Packet hub_profile_packet(const HubUser *user);
Packet hub_identity_packet(const HubUser *user);  // hub_proto.c (Part 9).
Packet hub_user_packet(const HubUser *user);      // hub_proto.c.
Packet hub_member_packet(const Hub *hub, int32_t channel_index, int32_t user_index);  // hub_proto.c.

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
// Part 19: Group Huddles (hub_call.c).
ErrCode hub_handle_huddle_start(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_huddle_join(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_huddle_leave(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_huddle_state(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_huddle_key(Hub *hub, HubConn *conn, const Packet *packet);
void hub_boot_huddles(Hub *hub, HubConn *conn);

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
size_t hub_admin_poll_fds(const Hub *hub, PlatPollFd *fds);
// Handles readiness for the fds hub_admin_poll_fds filled in.
void hub_admin_on_poll(Hub *hub, const PlatPollFd *fds, size_t count, int64_t now_ms);
int64_t hub_admin_next_deadline(const Hub *hub);
// Live gauges for /metrics and /healthz.
void hub_collect_gauges(Hub *hub, HubGauges *out);

// --- Federation (hub_fed.c, Part 16) ---
void hub_fed_init(Hub *hub);
void hub_fed_shutdown(Hub *hub);
ErrCode hub_fed_prepare(Hub *hub);  // Validates the peers; creates/marks the shared channels.
// Pending outbound connects: appended to fds like the admin listener.
size_t hub_fed_poll_fds(const Hub *hub, PlatPollFd *fds);
void hub_fed_on_poll(Hub *hub, const PlatPollFd *fds, size_t count);
// Starts connects that are due; the soonest redial time (INT64_MAX: none).
void hub_fed_tick(Hub *hub, int64_t now_ms);
int64_t hub_fed_next_deadline(const Hub *hub);
// PACKET_FED on any connection (only links ever accept it).
ErrCode hub_fed_on_packet(Hub *hub, HubConn *conn, const Packet *packet);
// The dialing side checks the peer hub's identity once the link is secure.
ErrCode hub_fed_on_secured(Hub *hub, HubConn *conn, const LinkPeer *peer);
void hub_fed_on_conn_close(Hub *hub, const HubConn *conn);
// Hooks from the handlers: a local member joined / left a shared channel,
// posted to it, or sent a Sender Key to a remote member.
void hub_fed_on_member(Hub *hub, int32_t channel_index, int32_t user_index, bool is_member);
void hub_fed_on_message(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t message_id,
                        ByteSlice ciphertext);
void hub_fed_on_thread_reply(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t message_id,
                             uint64_t parent_id, ByteSlice ciphertext);
void hub_fed_on_edit(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t target_id, ByteSlice ciphertext);
void hub_fed_on_delete(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t target_id);
void hub_fed_on_reaction(Hub *hub, int32_t channel_index, int32_t user_index, uint64_t target_id, bool is_add,
                         StrSlice emoji);
void hub_fed_on_attachment(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t message_id,
                           const uint8_t sha256[32], uint64_t size_bytes, ByteSlice ciphertext);
void hub_fed_on_doc_op(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t doc_id, uint8_t doc_kind,
                       uint64_t seq, ByteSlice ciphertext);
void hub_fed_on_key_rotate(Hub *hub, int32_t user_index);
void hub_fed_on_sender_key(Hub *hub, int32_t channel_index, int32_t sender_index, int32_t recipient_index,
                           uint32_t epoch, ByteSlice ciphertext);
// Remote users load from disk with this (name "user@label").
ErrCode hub_append_remote_user(Hub *hub, uint64_t id, StrSlice name, uint64_t global_id, int32_t *out_index);
// hub_group.c: removes a member (any kind), tells everyone, bumps the epoch.
ErrCode hub_remove_member(Hub *hub, int32_t channel_index, int32_t user_index, uint64_t by_user_id);

// --- Roles and administration (hub_rbac.c, Part 21) ---
// Startup: roles, bans, quotas, posting policies, managers, retention rules,
// barriers and the emoji policy; makes sure the workspace has an owner.
ErrCode hub_load_admin_state(Hub *hub);
void hub_admin_free(Hub *hub);
// The role the hub acts on (guest kinds map to the guest roles).
ProtoRole hub_user_effective_role(const HubUser *user);
ProtoRole hub_user_role(const Hub *hub, int32_t user_index);
bool hub_user_is_admin(const Hub *hub, int32_t user_index);
bool hub_is_channel_manager(const HubChannel *channel, uint64_t user_id);
// Rename / visibility / archive (and delete when is_delete) rights over a
// named channel: its creator, a manager (not delete) or a workspace admin.
bool hub_may_manage_channel(const Hub *hub, int32_t user_index, int32_t channel_index, bool is_delete);
uint64_t hub_user_quota(const Hub *hub, int32_t user_index);
ErrCode hub_handle_admin(Hub *hub, HubConn *conn, const Packet *packet);
// A new local account: the first one on a hub without an owner becomes it.
void hub_note_new_account(Hub *hub, int32_t user_index);
// Appends to the audit log; a failure is logged, never fatal.
void hub_audit(Hub *hub, uint64_t actor_id, AuditAction action, AuditTarget target_kind, uint64_t target_id,
               StrSlice detail);
// The signed compliance policy for WORKSPACE_INFO (hub_rbac.c).
void hub_fill_policy(Hub *hub, Packet *workspace_info);

// --- Moderation, bans, posting, barriers, retention (hub_moderation.c, Part 21) ---
ErrCode hub_handle_report_message(Hub *hub, HubConn *conn, const Packet *packet);
// Signs the account out everywhere, removes it from its channels (members
// then rotate Sender Keys) and refuses its sign-ins until reactivated.
ErrCode hub_ban_user(Hub *hub, int32_t user_index, uint64_t by_user_id);
ErrCode hub_unban_user(Hub *hub, int32_t user_index);
// Removes a message for everyone (moderation) and tells the members.
ErrCode hub_moderate_remove_message(Hub *hub, int32_t channel_index, uint64_t message_id, uint64_t author_id,
                                    uint64_t by_user_id);
bool hub_user_may_post(const Hub *hub, int32_t user_index, int32_t channel_index, bool is_thread_reply);
// True (and POSTING_RESTRICTED or INFO_BARRIER sent) when the user may not post.
bool hub_refuse_if_cannot_post(Hub *hub, HubConn *conn, int32_t channel_index, bool is_thread_reply);
bool hub_barrier_blocks(const Hub *hub, int32_t a_index, int32_t b_index);
// A barrier between `user_index` and any member of the channel.
bool hub_barrier_blocks_channel(const Hub *hub, int32_t channel_index, int32_t user_index);
// Runs retention + blob GC now (skipped under legal hold).
ErrCode hub_run_retention(Hub *hub, RetentionReport *out_report);
// Maintenance tick: an automatic run every HUB_RETENTION_INTERVAL_MS.
void hub_retention_tick(Hub *hub, int64_t now_wall_ms);
// Sends MODERATION to one user's connections.
void hub_send_moderation(Hub *hub, int32_t user_index, const Packet *p);

// --- Export (hub_export.c, Part 21) ---
// Writes a Slack-compatible ZIP of the workspace (user_id 0) or of one
// person's data into the export directory; *out_name is the file name.
ErrCode hub_export_run(Hub *hub, uint64_t user_id, char *out_name, size_t name_cap, uint64_t *out_bytes);

// --- Channels, Part 21 additions (hub_channels.c) ---
ErrCode hub_channel_set_archived(Hub *hub, int32_t channel_index, bool is_archived);
ErrCode hub_channel_delete(Hub *hub, int32_t channel_index, uint64_t by_user_id);

// --- Emotes, Part 21 additions (hub_emoji.c) ---
int32_t hub_find_emote_by_id(const Hub *hub, uint64_t emote_id);
ErrCode hub_emote_delete(Hub *hub, int32_t emote_index);
// ERR_ALREADY_EXISTS when the name is taken; ERR_INVALID_ARG when invalid.
ErrCode hub_emote_rename(Hub *hub, int32_t emote_index, StrSlice name);

// --- Single sign-on (hub_sso.c, Part 21) ---
ErrCode hub_sso_init(Hub *hub);
void hub_sso_free(Hub *hub);
// AUTH with method SSO: verifies the ID token and signs the account in.
ErrCode hub_sso_start(Hub *hub, HubConn *conn, const Packet *packet);
// A password-less account bound to an identity-provider subject (OIDC "sub"
// or a SCIM externalId), joined to #general and audited as `action`.
ErrCode hub_provision_external_account(Hub *hub, StrSlice name, StrSlice subject, AuditAction action,
                                       int32_t *out_index);
// Part 21 (hub_scim.c): SCIM 2.0 on the admin listener.
bool hub_scim_is_request(const HubAdminConn *c);
void hub_admin_respond(HubAdminConn *c, int status, const char *reason, const char *content_type,
                       const char *body, size_t body_len);
void hub_admin_respond_text(HubAdminConn *c, int status, const char *reason, const char *text);
bool hub_scim_request_complete(const HubAdminConn *c);
void hub_scim_route(Hub *hub, HubAdminConn *c);
bool hub_sso_is_enabled(const Hub *hub);

#endif
