#ifndef CLACK_SERVER_HUB_INTERNAL_H
#define CLACK_SERVER_HUB_INTERNAL_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "storage/blob_store.h"
#include "core/emoji_data.h"
#include "core/profile.h"
#include "crypto/totp.h"
#include "hub/hub.h"
#include "ops/hub_metrics.h"
#include "enterprise/audit_log.h"
#include "hub/hub_worker.h"
#include "net/link.h"
#include "net/protocol.h"
#include "net/tls.h"
#include "platform/plat_net.h"
#include "storage/retention.h"
#include "storage/segment_log.h"
#include "storage/server_db.h"

#define HUB_MAX_USERS          16384u
#define HUB_MAX_CHANNELS       4096u
#define HUB_MAX_CONNS          1000u
#define HUB_CHANNEL_BITS       (HUB_MAX_CHANNELS / 8u)
#define HUB_DEFAULT_CHANNEL    "general"

#define HUB_TX_BUFFER_BYTES    (256u * 1024u)
#define HUB_LIVE_RESERVE_BYTES (64u * 1024u)
#define HUB_SYNC_PAGE_BYTES    (128u * 1024u)
#define HUB_SYNC_PAGE_MESSAGES 256u
#define HUB_MAX_DATA_CONNS_PER_USER 2u
#define HUB_MAX_REACTIONS_PER_MESSAGE 20u
#define HUB_MAX_SESSIONS_PER_USER  20u
#define HUB_DEFAULT_SESSION_TTL_MS (30ll * 24 * 60 * 60 * 1000)
#define HUB_RESET_CODE_TTL_MS      (60ll * 60 * 1000)
#define HUB_FREE_LOGIN_FAILURES    5u
#define HUB_MAX_LOGIN_LOCK_MS      (15ll * 60 * 1000)
#define HUB_REGISTER_BURST         10u
#define HUB_REGISTER_PER_SECOND    2u
#define HUB_MAX_CALLS              128u
#define HUB_CALL_RING_TIMEOUT_MS   45000ll
#define HUB_DEFAULT_USER_BYTE_QUOTA (100ull * 1024ull * 1024ull)
#define HUB_SENDER_KEY_BURST       512u
#define HUB_SENDER_KEY_PER_SECOND  64u
#define HUB_SENDER_KEY_KEEP_EPOCHS 32u
#define HUB_MAX_LISTED_INVITES     100u
#define HUB_BOOTSTRAP_INVITE_TTL_MS (7ll * 24 * 60 * 60 * 1000)
#define HUB_MAINTENANCE_INTERVAL_MS 60000ll
#define HUB_MAX_PINS_PER_CHANNEL   100u
#define HUB_TYPING_INTERVAL_MS     2000ll
#define HUB_READ_CURSOR_BURST      10u
#define HUB_READ_CURSOR_PER_SECOND 2u
#define HUB_BOOT_ROW_BATCH         32u
#define HUB_MAX_SCHEDULED_PER_USER 64u
#define HUB_SCHEDULED_TICK_BATCH   16u
#define HUB_ADMIN_MAX_CONNS        8u
#define HUB_ADMIN_REQUEST_BYTES    8192u
#define HUB_ADMIN_RESPONSE_BYTES   16384u
#define HUB_ADMIN_TIMEOUT_MS       3000ll
#define HUB_MAX_USER_GROUPS        256u
#define HUB_MAX_DEVICE_LINKS       64u
#define HUB_DEVICE_LINK_TTL_MS     (5ll * 60 * 1000)
#define HUB_TOTP_MAX_FAILURES      5u
#define HUB_TOTP_FAIL_WINDOW_MS    (15ll * 60 * 1000)
#define HUB_TOTP_CHALLENGE_MS      (3ll * 60 * 1000)
#define HUB_MAX_DOCS_PER_CHANNEL   64u
#define HUB_MAX_OPS_PER_DOC        20000u
#define HUB_DOC_SYNC_PAGE_OPS      128u
#define HUB_DOC_SYNC_PAGE_BYTES    (96u * 1024u)
#define HUB_MAX_HUDDLES            32u
#define HUB_HUDDLE_MAX_BYTES_PER_SEC (512u * 1024u)
#define HUB_HUDDLE_AUDIO_HEADROOM    (32u * 1024u)
#define HUB_MAX_BARRIERS           64u
#define HUB_ADMIN_PAGE             100u
#define HUB_AUDIT_PAGE_MAX         200u
#define HUB_RETENTION_INTERVAL_MS  (6ll * 60 * 60 * 1000)
#define HUB_SSO_REPLAY_SLOTS       256u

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
    int32_t callee_user_index;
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

typedef struct {
    uint64_t revision;
    char display_name[PROFILE_MAX_DISPLAY_NAME_BYTES + 1];
    size_t display_name_len;
    char status[PROFILE_MAX_STATUS_BYTES + 1];
    size_t status_len;
    char bio[PROFILE_MAX_BIO_BYTES + 1];
    size_t bio_len;
    AvatarPair avatar;
    uint8_t *extras_wire;
    size_t extras_len;
    int64_t status_expires_at_ms;
} HubProfile;

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    size_t name_len;
    uint8_t token_hash[SDB_TOKEN_HASH_BYTES];
    bool has_password;
    uint32_t online_count;
    TokenBucket bucket;
    uint8_t channel_bits[HUB_CHANNEL_BITS];
    HubProfile profile;
    uint32_t failed_logins;
    int64_t locked_until_ms;
    bool is_avatar_pending;
    uint64_t stored_bytes;
    uint64_t pending_upload_bytes;
    bool has_e2ee_key;
    E2eePublicBundle e2ee_key;
    TokenBucket sender_key_bucket;
    ProtoPresence presence;
    bool is_deactivated;
    ProtoGuestKind guest_kind;
    uint64_t global_id;
    bool is_remote;
    uint32_t fed_peer;
    ProtoRole role;
    bool is_banned;
    uint64_t quota_bytes;
    bool is_sso;
    int64_t created_at_ms;
} HubUser;

typedef struct {
    uint64_t id;
    uint64_t creator_id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    size_t name_len;
    uint32_t member_count;
    uint64_t member_ids[PROTO_MAX_GROUP_MEMBERS];
} HubUserGroup;

typedef struct {
    uint64_t link_id;
    int32_t user_index;
    uint64_t requester_serial;
    uint64_t responder_serial;
    int64_t deadline_ms;
} HubDeviceLink;

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    size_t name_len;
    bool is_dm;
    uint64_t dm_user_ids[2];
    uint64_t creator_id;
    bool is_group_dm;
    ProtoVisibility visibility;
    bool is_archived;
    bool is_deleted;
    char topic[PROTO_MAX_TOPIC_BYTES + 1];
    size_t topic_len;
    char description[PROTO_MAX_DESCRIPTION_BYTES + 1];
    size_t description_len;
    int64_t created_at_ms;
    uint32_t member_count;
    uint32_t member_epoch;
    uint64_t docs_rev;
    uint32_t doc_count;
    bool is_shared;
    uint32_t fed_peer;
    uint64_t crypto_id;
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

typedef enum {
    BOOT_USERS,
    BOOT_PROFILES,
    BOOT_IDENTITIES,
    BOOT_SENDER_KEYS,
    BOOT_CHANNELS,
    BOOT_MEMBERS,
    BOOT_PINS,
    BOOT_READ_CURSORS,
    BOOT_BOOKMARKS,
    BOOT_EMOTES,
    BOOT_USER_GROUPS,
    BOOT_HUDDLES,
    BOOT_DONE,
} BootPhase;

typedef struct {
    int fd;
    int64_t deadline_ms;
    size_t request_len;
    char request[HUB_ADMIN_REQUEST_BYTES];
    bool is_responding;
    size_t response_len;
    size_t response_sent;
    char response[HUB_ADMIN_RESPONSE_BYTES];
} HubAdminConn;

typedef struct {
    Link *link;
    uint64_t serial;
    int32_t user_index;
    bool is_auth_pending;
    uint64_t session_id;
    int64_t auth_deadline_ms;
    bool should_close;
    ErrCode close_reason;
    BootPhase boot_phase;
    uint32_t boot_i;
    uint32_t boot_j;
    uint64_t boot_sender_key_row;
    uint64_t boot_after_id;
    int64_t last_typing_ms;
    TokenBucket read_cursor_bucket;
    bool is_fed;
    uint32_t fed_peer;
    bool is_listing_directory;
    bool is_admin_listing;
    uint32_t list_i;
    uint32_t list_count;
    ProtoPresence presence;
    bool is_account_job_pending;
    bool is_totp_pending;
    int32_t totp_user_index;
    uint8_t synced_bits[HUB_CHANNEL_BITS];

    bool is_data;
    BlobWriter *upload;
    uint64_t upload_reserved_bytes;
    int download_fd;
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

typedef struct {
    HubConn *conn;
    int dial_fd;
    int64_t next_dial_ms;
    uint64_t tx_seq;
    uint64_t rx_seq;
    bool has_hello_in;
    bool has_hello_out;
    int32_t channel_index;
    uint64_t crypto_id;
    int32_t channel_indexes[HUB_MAX_FED_CHANNELS];
    uint64_t crypto_ids[HUB_MAX_FED_CHANNELS];
    uint32_t channel_count;
    HubFedRelayEntry relay_map[HUB_FED_RELAY_MAP_CAP];
    uint32_t relay_map_pos;
    uint32_t relay_map_count;
    TlsContext *tls_client_ctx;
} HubFedLink;

typedef struct HubSso HubSso;

struct Hub {
    HubConfig config;
    ServerDb *db;
    BlobStore *blobs;
    int listen_fd;
    int listen_fd_v6;
    uint16_t port;
    int udp_fd;
    uint16_t udp_port;
    int wake_read_fd;
    int wake_write_fd;
    atomic_bool should_stop;

    HubUser *users;
    uint32_t user_count;
    HubChannel *channels;
    uint32_t channel_count;
    HubEmote *emotes;
    uint32_t emote_count;
    uint64_t last_reaction_seq;
    HubConn *conns[HUB_MAX_CONNS];
    uint32_t conn_count;
    uint64_t next_conn_serial;

    LinkIdentity identity;
    uint8_t token_key[AUTH_TOKEN_KEY_BYTES];
    HubWorker *worker;
    TokenBucket register_bucket;

    HubCall *calls;
    HubHuddle *huddles;
    uint64_t next_call_id;

    SegmentLog *seglog;
    uint64_t next_message_id;
    uint8_t *fanout_buf;

    char workspace_name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];
    TlsContext *tls_ctx;
    int64_t tls_cert_mtime_s;
    int64_t tls_key_mtime_s;
    int64_t next_maintenance_ms;
    atomic_bool should_reload;
    int admin_fd;
    uint16_t admin_port;
    HubAdminConn *admin_conns;
    HubMetrics metrics;
    int64_t started_at_mono_ms;
    uint64_t boot_segment_records;
    char seg_dir[HUB_MAX_PATH_BYTES];
    int64_t next_scheduled_wall_ms;
    uint8_t *scratch_blob_buf;
    uint8_t *scratch_ct_buf;
    HubUserGroup *user_groups;
    uint32_t user_group_count;
    HubDeviceLink device_links[HUB_MAX_DEVICE_LINKS];
    int64_t next_status_expiry_ms;
    HubFedLink fed[HUB_MAX_FED_PEERS];
    ProtoEmojiPolicy emoji_policy;
    uint32_t retention_default_days;
    RetentionRule *retention_rules;
    uint32_t retention_rule_count;
    uint64_t barriers[HUB_MAX_BARRIERS][2];
    uint32_t barrier_count;
    int64_t last_gc_at_ms;
    int64_t scim_denied_audit_ms;
    uint64_t last_gc_bytes;
    int64_t next_retention_wall_ms;
    int64_t policy_issued_at_ms;
    uint8_t policy_signature[PROTO_SIGNATURE_BYTES];
    HubSso *sso;
};

bool hub_bit_get(const uint8_t *bits, uint32_t index);
void hub_bit_set(uint8_t *bits, uint32_t index, bool value);

int32_t hub_find_user_by_id(const Hub *hub, uint64_t id);
int32_t hub_find_user_by_name(const Hub *hub, StrSlice name);
int32_t hub_find_channel_by_id(const Hub *hub, uint64_t id);
int32_t hub_find_channel_by_name(const Hub *hub, StrSlice name);
bool hub_is_member(const Hub *hub, int32_t user_index, int32_t channel_index);
void hub_set_membership(Hub *hub, int32_t channel_index, int32_t user_index, bool is_member);
int32_t hub_find_group_dm(const Hub *hub, const uint64_t *member_ids, size_t count);
ErrCode hub_append_group_dm_channel(Hub *hub, uint64_t id, int32_t *out_index);

ErrCode hub_append_user(Hub *hub, uint64_t id, StrSlice name, const uint8_t *token_hash,
                        int32_t *out_index);
ErrCode hub_append_channel(Hub *hub, uint64_t id, StrSlice name, int32_t *out_index);
ErrCode hub_append_dm_channel(Hub *hub, uint64_t id, uint64_t lo, uint64_t hi, int32_t *out_index);
int32_t hub_find_dm(const Hub *hub, uint64_t user_a, uint64_t user_b);

void hub_send(HubConn *conn, const Packet *packet);
void hub_send_raw(HubConn *conn, const ProtoFrameHeader *hdr, ByteSlice encoded_payload);
void hub_close_conn_later(HubConn *conn, ErrCode reason);
void hub_send_error(HubConn *conn, ProtoError code, uint64_t channel_id);
void hub_broadcast_user(Hub *hub, int32_t user_index);
void hub_broadcast(Hub *hub, const Packet *packet);
HubConn *hub_find_conn_by_serial(Hub *hub, uint64_t serial);
bool hub_boot_has_room(const HubConn *conn);
void hub_pump_bootstrap(Hub *hub, HubConn *conn);
ErrCode hub_handle_packet(Hub *hub, HubConn *conn, const Packet *packet);
bool hub_take_token(Hub *hub, HubConn *conn, uint64_t channel_id);
bool hub_quota_allows(const Hub *hub, int32_t user_index, uint64_t add_bytes);
void hub_fan_out_raw(Hub *hub, int32_t channel_index, const ProtoFrameHeader *hdr,
                     ByteSlice encoded_payload);
void hub_fan_out_message(Hub *hub, int32_t channel_index, const Packet *message);
ErrCode hub_persist_and_fan_out_message(Hub *hub, HubConn *sender, int32_t channel_index,
                                        Packet *msg, uint8_t frame_flags, uint64_t client_nonce);

ErrCode hub_handle_leave_channel(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_kick(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_send_sender_key(Hub *hub, HubConn *conn, const Packet *packet);
void hub_boot_sender_keys(Hub *hub, HubConn *conn);
void hub_send_to_user(Hub *hub, int32_t user_index, const Packet *p);
void hub_send_to_members(Hub *hub, int32_t channel_index, const Packet *p);

ErrCode hub_handle_pin_set(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_typing(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_read_cursor(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_scheduled_create(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_scheduled_cancel(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_scheduled_list(Hub *hub, HubConn *conn);
ErrCode hub_handle_bookmark_sync(Hub *hub, HubConn *conn, const Packet *packet);
void hub_boot_pins(Hub *hub, HubConn *conn);
void hub_boot_read_cursors(Hub *hub, HubConn *conn);
void hub_boot_bookmarks(Hub *hub, HubConn *conn);
void hub_scheduled_refresh_next(Hub *hub);
void hub_scheduled_tick(Hub *hub);
void hub_productivity_init_conn(HubConn *conn, int64_t now_ms);

ErrCode hub_load_emotes(Hub *hub);
ErrCode hub_handle_emote_add(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_react(Hub *hub, HubConn *conn, const Packet *packet);
void hub_boot_emotes(Hub *hub, HubConn *conn);
ErrCode hub_sync_reactions(Hub *hub, HubConn *conn, uint64_t channel_id, uint64_t after_seq, size_t budget,
                           uint64_t *out_last_seq, bool *out_has_more);

ErrCode hub_load_keys(Hub *hub);
ErrCode hub_handle_auth(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_sign_out(Hub *hub, HubConn *conn);
void hub_auth_on_result(Hub *hub, HubJob *job);
void hub_user_load_profile(HubUser *user, const SdbUser *row);
void hub_accept_with_password(Hub *hub, HubConn *conn, int32_t index);
void hub_close_user_conns(Hub *hub, int32_t index, const HubConn *keep);
ErrCode hub_issue_session(Hub *hub, int32_t index, uint8_t out_token[AUTH_TOKEN_BYTES], uint64_t *out_session_id);
void hub_note_failed_login(Hub *hub, uint64_t user_id);
void hub_refuse(Hub *hub, HubConn *conn, ErrCode err);

ErrCode hub_handle_set_presence(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_user_group_set(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_change_password(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_delete_account(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_totp(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_key_backup(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_device_link(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_totp_verify(Hub *hub, HubConn *conn, const Packet *packet);
bool hub_totp_challenge_if_enabled(Hub *hub, HubConn *conn, int32_t index);
uint8_t hub_account_flags(Hub *hub, int32_t index);
void hub_refresh_presence(Hub *hub, int32_t index, const HubConn *joining, const HubConn *leaving);
ErrCode hub_load_user_groups(Hub *hub);
void hub_boot_user_groups(Hub *hub, HubConn *conn);
bool hub_user_group_name_taken(const Hub *hub, StrSlice name);
void hub_account_on_result(Hub *hub, HubJob *job);
void hub_account_tick(Hub *hub, int64_t now_mono_ms);
void hub_account_on_conn_close(Hub *hub, const HubConn *conn);
void hub_note_status_expiry(Hub *hub, int64_t expires_at_ms);
void hub_account_free(Hub *hub);
void hub_user_groups_forget_user(Hub *hub, uint64_t user_id);

Packet hub_channel_packet(const Hub *hub, const HubChannel *channel);
void hub_announce_channel(Hub *hub, int32_t channel_index);
void hub_introduce_channel(Hub *hub, int32_t channel_index, int32_t user_index);
ErrCode hub_join_member(Hub *hub, int32_t channel_index, int32_t user_index);
ErrCode hub_handle_channel_list_public(Hub *hub, HubConn *conn);
ErrCode hub_handle_channel_join(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_channel_update(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_open_group_dm(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_convert_group_dm(Hub *hub, HubConn *conn, const Packet *packet);
void hub_pump_directory(Hub *hub, HubConn *conn);
bool hub_refuse_if_archived(Hub *hub, HubConn *conn, int32_t channel_index);
ErrCode hub_note_departure(Hub *hub, int32_t channel_index);

ErrCode hub_handle_doc_op(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_doc_sync(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_sidebar_sync(Hub *hub, HubConn *conn, const Packet *packet);
void hub_boot_sidebar(Hub *hub, HubConn *conn);
ErrCode hub_load_docs(Hub *hub);

bool hub_user_can_see(const Hub *hub, int32_t viewer_index, int32_t subject_index);
bool hub_user_is_guest(const Hub *hub, int32_t user_index);
void hub_broadcast_about(Hub *hub, int32_t subject_index, const Packet *p);
void hub_broadcast_to_members_only(Hub *hub, const Packet *p);
void hub_guest_reveal_channel(Hub *hub, int32_t channel_index, int32_t user_index);
void hub_reveal_user(Hub *hub, int32_t viewer_index, int32_t subject_index);
ErrCode hub_handle_guest_invite_create(Hub *hub, HubConn *conn, const Packet *packet);
typedef struct {
    ProtoGuestKind kind;
    uint64_t channel_ids[PROTO_MAX_GUEST_CHANNELS];
    size_t count;
} HubGuestGrant;
ErrCode hub_guest_apply_invite(Hub *hub, const uint8_t invite_hash[SDB_INVITE_HASH_BYTES], uint64_t user_id,
                               int64_t now_ms, HubGuestGrant *out_grant);
void hub_guest_join_granted(Hub *hub, int32_t user_index, const HubGuestGrant *grant);
uint64_t hub_global_user_id(const uint8_t hub_identity[AUTH_IDENTITY_PUBLIC_BYTES], uint64_t user_id);

ErrCode hub_handle_set_profile(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_profile_apply(Hub *hub, HubUser *user, const Packet *packet);
ErrCode hub_handle_set_avatar(Hub *hub, HubConn *conn, const Packet *packet);
void hub_profile_on_result(Hub *hub, HubJob *job);
void hub_boot_profiles(Hub *hub, HubConn *conn);
Packet hub_profile_packet(const HubUser *user);
Packet hub_identity_packet(const HubUser *user);
Packet hub_user_packet(const HubUser *user);
Packet hub_member_packet(const Hub *hub, int32_t channel_index, int32_t user_index);

ErrCode hub_handle_blob_packet(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_send_attachment(Hub *hub, HubConn *conn, const Packet *packet);
void hub_pump_download(Hub *hub, HubConn *conn);
bool hub_conn_has_download_work(const HubConn *conn);
void hub_conn_release_transfers(Hub *hub, HubConn *conn);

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
ErrCode hub_handle_huddle_start(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_huddle_join(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_huddle_leave(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_huddle_state(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_huddle_key(Hub *hub, HubConn *conn, const Packet *packet);
void hub_boot_huddles(Hub *hub, HubConn *conn);

int64_t hub_wall_clock_ms(void);

void hub_send_workspace_info(Hub *hub, HubConn *conn);
ErrCode hub_handle_invite_link_create(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_invite_link_revoke(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_invite_link_list(Hub *hub, HubConn *conn);
ErrCode hub_check_registration(Hub *hub, StrSlice name, bool has_invite, const char *invite_code);

ErrCode hub_ops_init(Hub *hub);
void hub_reload(Hub *hub);
void hub_maintenance(Hub *hub, int64_t now_ms);

ErrCode hub_open_tcp_listener(const char *host, uint16_t port, int backlog, int *out_fd, uint16_t *out_port);

ErrCode hub_admin_open(Hub *hub);
void hub_admin_close(Hub *hub);
size_t hub_admin_poll_fds(const Hub *hub, PlatPollFd *fds);
void hub_admin_on_poll(Hub *hub, const PlatPollFd *fds, size_t count, int64_t now_ms);
int64_t hub_admin_next_deadline(const Hub *hub);
void hub_collect_gauges(Hub *hub, HubGauges *out);

void hub_fed_init(Hub *hub);
void hub_fed_shutdown(Hub *hub);
ErrCode hub_fed_prepare(Hub *hub);
size_t hub_fed_poll_fds(const Hub *hub, PlatPollFd *fds);
void hub_fed_on_poll(Hub *hub, const PlatPollFd *fds, size_t count);
void hub_fed_tick(Hub *hub, int64_t now_ms);
int64_t hub_fed_next_deadline(const Hub *hub);
ErrCode hub_fed_on_packet(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_fed_on_secured(Hub *hub, HubConn *conn, const LinkPeer *peer);
void hub_fed_on_conn_close(Hub *hub, const HubConn *conn);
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
ErrCode hub_append_remote_user(Hub *hub, uint64_t id, StrSlice name, uint64_t global_id, int32_t *out_index);
ErrCode hub_remove_member(Hub *hub, int32_t channel_index, int32_t user_index, uint64_t by_user_id);

ErrCode hub_load_admin_state(Hub *hub);
void hub_admin_free(Hub *hub);
ProtoRole hub_user_effective_role(const HubUser *user);
ProtoRole hub_user_role(const Hub *hub, int32_t user_index);
bool hub_user_is_admin(const Hub *hub, int32_t user_index);
bool hub_is_channel_manager(const HubChannel *channel, uint64_t user_id);
bool hub_may_manage_channel(const Hub *hub, int32_t user_index, int32_t channel_index, bool is_delete);
uint64_t hub_user_quota(const Hub *hub, int32_t user_index);
ErrCode hub_handle_admin(Hub *hub, HubConn *conn, const Packet *packet);
void hub_note_new_account(Hub *hub, int32_t user_index);
void hub_audit(Hub *hub, uint64_t actor_id, AuditAction action, AuditTarget target_kind, uint64_t target_id,
               StrSlice detail);
void hub_fill_policy(Hub *hub, Packet *workspace_info);

ErrCode hub_handle_report_message(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_ban_user(Hub *hub, int32_t user_index, uint64_t by_user_id);
ErrCode hub_unban_user(Hub *hub, int32_t user_index);
ErrCode hub_moderate_remove_message(Hub *hub, int32_t channel_index, uint64_t message_id, uint64_t author_id,
                                    uint64_t by_user_id);
bool hub_user_may_post(const Hub *hub, int32_t user_index, int32_t channel_index, bool is_thread_reply);
bool hub_refuse_if_cannot_post(Hub *hub, HubConn *conn, int32_t channel_index, bool is_thread_reply);
bool hub_barrier_blocks(const Hub *hub, int32_t a_index, int32_t b_index);
bool hub_barrier_blocks_channel(const Hub *hub, int32_t channel_index, int32_t user_index);
ErrCode hub_run_retention(Hub *hub, RetentionReport *out_report);
void hub_retention_tick(Hub *hub, int64_t now_wall_ms);
void hub_send_moderation(Hub *hub, int32_t user_index, const Packet *p);

ErrCode hub_export_run(Hub *hub, uint64_t user_id, char *out_name, size_t name_cap, uint64_t *out_bytes);

ErrCode hub_channel_set_archived(Hub *hub, int32_t channel_index, bool is_archived);
ErrCode hub_channel_delete(Hub *hub, int32_t channel_index, uint64_t by_user_id);

int32_t hub_find_emote_by_id(const Hub *hub, uint64_t emote_id);
ErrCode hub_emote_delete(Hub *hub, int32_t emote_index);
ErrCode hub_emote_rename(Hub *hub, int32_t emote_index, StrSlice name);

ErrCode hub_sso_init(Hub *hub);
void hub_sso_free(Hub *hub);
ErrCode hub_sso_start(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_provision_external_account(Hub *hub, StrSlice name, StrSlice subject, AuditAction action,
                                       int32_t *out_index);
bool hub_scim_is_request(const HubAdminConn *c);
void hub_admin_respond(HubAdminConn *c, int status, const char *reason, const char *content_type,
                       const char *body, size_t body_len);
void hub_admin_respond_text(HubAdminConn *c, int status, const char *reason, const char *text);
bool hub_scim_request_complete(const HubAdminConn *c);
void hub_scim_route(Hub *hub, HubAdminConn *c);
bool hub_sso_is_enabled(const Hub *hub);

#endif
