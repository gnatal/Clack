#ifndef CLACK_SERVER_SERVER_DB_H
#define CLACK_SERVER_SERVER_DB_H

#include <stdbool.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/profile.h"
#include "core/str.h"
#include "crypto/e2ee.h"

#define SDB_TOKEN_HASH_BYTES 32u
#define SDB_PASSWORD_HASH_CHARS 128u
#define SDB_SECRET_HASH_BYTES 32u

typedef struct ServerDb ServerDb;

typedef struct {
    uint64_t id;
    StrSlice name;
    const uint8_t *token_hash;
    bool has_password;
    StrSlice display_name;
    StrSlice status;
    StrSlice bio;
    uint64_t profile_rev;
    AvatarPair avatar;
    bool has_e2ee_key;
    E2eePublicBundle e2ee_key;
    ByteSlice profile_extras;
    bool is_deactivated;
    uint8_t guest_kind;
    uint64_t remote_global_id;
} SdbUser;

typedef struct {
    uint64_t id;
    StrSlice name;
    uint64_t dm_user_ids[2];
    uint64_t creator_id;
    uint8_t kind;
    uint8_t visibility;
    StrSlice topic;
    StrSlice description;
    bool is_archived;
    bool is_deleted;
    uint32_t member_epoch;
    int64_t created_at_ms;
} SdbChannel;

typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t author_id;
    int64_t sent_at_ms;
    StrSlice body;
    bool has_attachment;
    Attachment attachment;
} SdbMessage;

typedef void (*SdbUserVisitor)(const SdbUser *user, void *userdata);
typedef void (*SdbChannelVisitor)(const SdbChannel *channel, void *userdata);
typedef void (*SdbMemberVisitor)(uint64_t channel_id, uint64_t user_id, void *userdata);
typedef bool (*SdbMessageVisitor)(const SdbMessage *msg, void *userdata);

ErrCode sdb_open(const char *path, ServerDb **out_db);
void sdb_close(ServerDb **db);

typedef struct {
    uint64_t id;
    StrSlice name;
    const uint8_t *sha256;
    uint64_t size;
    uint64_t creator_id;
} SdbEmote;

typedef struct {
    uint64_t seq;
    uint64_t message_id;
    uint64_t user_id;
    StrSlice name;
    bool is_active;
} SdbReaction;

typedef void (*SdbEmoteVisitor)(const SdbEmote *emote, void *userdata);
typedef bool (*SdbReactionVisitor)(const SdbReaction *reaction, void *userdata);

ErrCode sdb_meta_get(ServerDb *db, const char *key, uint8_t *out, size_t len, bool *out_found);
ErrCode sdb_meta_set(ServerDb *db, const char *key, ByteSlice value);

typedef struct {
    uint64_t user_id;
    uint8_t secret_hash[SDB_SECRET_HASH_BYTES];
    int64_t expires_at_ms;
} SdbSession;

typedef void (*SdbUserBytesVisitor)(uint64_t user_id, uint64_t total_bytes, void *userdata);

#define SDB_MAX_SENDER_KEY_BYTES 512u

typedef struct {
    uint64_t row_id;
    uint64_t channel_id;
    uint64_t sender_id;
    uint32_t epoch;
    uint8_t ciphertext[SDB_MAX_SENDER_KEY_BYTES];
    size_t ciphertext_len;
} SdbSenderKey;

typedef struct {
    uint64_t message_id;
    uint64_t channel_id;
    uint64_t author_id;
    uint8_t msg_kind;
    uint64_t parent_id;
    uint64_t target_message_id;
    bool broadcast_to_channel;
    uint32_t reply_count;
    int64_t last_reply_at_ms;
    int64_t edited_at_ms;
    bool deleted;
} SdbMessageMeta;

#define SDB_INVITE_HASH_BYTES 32u

typedef struct {
    uint64_t id;
    uint8_t code_hash[SDB_INVITE_HASH_BYTES];
    uint64_t creator_id;
    int64_t created_at_ms;
    int64_t expires_at_ms;
    uint32_t max_uses;
    uint32_t uses_count;
    bool is_revoked;
} SdbInvite;

typedef bool (*SdbInviteVisitor)(const SdbInvite *invite, void *userdata);

ErrCode sdb_ping(ServerDb *db);
ErrCode sdb_begin(ServerDb *db);
ErrCode sdb_commit(ServerDb *db);
void sdb_rollback(ServerDb *db);
ErrCode sdb_backup_to(ServerDb *db, const char *dest_path);
ErrCode sdb_check_integrity(const char *path);

typedef struct {
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t pinned_by;
    int64_t pinned_at_ms;
} SdbPin;

typedef struct {
    uint64_t channel_id;
    uint64_t user_id;
    uint64_t last_read_id;
    int64_t read_at_ms;
    bool is_shared;
} SdbReadCursor;

#define SDB_MAX_E2EE_BYTES          16384u
#define SDB_MAX_BOOKMARK_BLOB_BYTES 32000u

typedef struct {
    uint64_t id;
    uint64_t user_id;
    uint64_t channel_id;
    int64_t deliver_at_ms;
    int64_t created_at_ms;
    uint64_t parent_id;
    bool broadcast_to_channel;
    bool has_blob;
    uint8_t blob_sha256[ATTACH_SHA256_BYTES];
    uint64_t blob_size;
    size_t ciphertext_len;
} SdbScheduledMeta;

#define SDB_TOTP_SECRET_BYTES     20u
#define SDB_MAX_GROUP_MEMBER_IDS  256u
#define SDB_MAX_KEY_BACKUP_BYTES  1024u

typedef struct {
    uint64_t id;
    StrSlice name;
    uint64_t creator_id;
    ByteSlice member_ids;
} SdbUserGroup;
typedef void (*SdbUserGroupVisitor)(const SdbUserGroup *group, void *userdata);

typedef struct {
    uint8_t secret[SDB_TOTP_SECRET_BYTES];
    bool is_enabled;
    uint64_t last_step;
    uint32_t fail_count;
    int64_t fail_window_ms;
} SdbTotp;

#define SDB_MAX_DOC_OP_BYTES        16384u
#define SDB_MAX_SIDEBAR_BLOB_BYTES  16000u
#define SDB_MAX_GUEST_CHANNELS      16u

typedef struct {
    uint64_t channel_id;
    uint64_t seq;
    uint64_t doc_id;
    uint8_t doc_kind;
    uint64_t author_id;
    uint64_t recipient_id;
    uint32_t key_id;
    uint64_t client_nonce;
    int64_t sent_at_ms;
    uint32_t member_epoch;
    ByteSlice ciphertext;
} SdbDocOp;

typedef bool (*SdbDocOpVisitor)(const SdbDocOp *op, void *userdata);
typedef void (*SdbChannelDocsVisitor)(uint64_t channel_id, uint32_t doc_count, uint64_t max_seq, void *userdata);

#define SDB_AUDIT_HASH_BYTES        32u
#define SDB_MAX_AUDIT_DETAIL_BYTES  200u
#define SDB_MAX_REPORT_NOTE_BYTES   250u
#define SDB_MAX_REPORT_SEALED_BYTES 16384u
#define SDB_MAX_SSO_SUBJECT_BYTES   255u

typedef struct {
    uint64_t user_id;
    uint8_t role;
    bool is_banned;
    uint64_t quota_bytes;
    StrSlice sso_subject;
    int64_t created_at_ms;
} SdbUserAdmin;

typedef void (*SdbUserAdminVisitor)(const SdbUserAdmin *row, void *userdata);

typedef void (*SdbIdPairVisitor)(uint64_t a, uint64_t b, void *userdata);

typedef struct {
    uint64_t id;
    int64_t at_ms;
    uint64_t actor_id;
    uint16_t action;
    uint8_t target_kind;
    uint64_t target_id;
    StrSlice detail;
    uint8_t prev_hash[SDB_AUDIT_HASH_BYTES];
    uint8_t hash[SDB_AUDIT_HASH_BYTES];
} SdbAuditRow;

typedef bool (*SdbAuditVisitor)(const SdbAuditRow *row, void *userdata);

typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t reporter_id;
    uint64_t author_id;
    uint8_t reason;
    uint8_t status;
    uint8_t action;
    int64_t created_at_ms;
    StrSlice note;
    ByteSlice sealed;
} SdbReport;

typedef bool (*SdbReportVisitor)(const SdbReport *row, void *userdata);

typedef struct {
    uint64_t id;
    uint64_t user_id;
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t by_user_id;
    StrSlice note;
} SdbWarning;

typedef bool (*SdbWarningVisitor)(const SdbWarning *row, void *userdata);

typedef struct {
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;
} SdbBlobRef;

#endif
