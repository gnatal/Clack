#ifndef CLACK_SERVER_HUB_HUB_MODEL_H
#define CLACK_SERVER_HUB_HUB_MODEL_H

#include <stdbool.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/profile.h"
#include "crypto/e2ee.h"
#include "hub/hub_limits.h"
#include "hub/rate_limit.h"
#include "net/link.h"
#include "net/protocol.h"
#include "storage/blob_store.h"
#include "storage/server_db.h"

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
    bool is_bot;
    uint32_t bot_scopes;
} HubUser;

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
    BOOT_COMMANDS,
    BOOT_WARNINGS,
    BOOT_DONE,
} BootPhase;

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
    TokenBucket signal_bucket;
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

#endif
