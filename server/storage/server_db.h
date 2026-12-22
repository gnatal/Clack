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

ErrCode sdb_load_users(ServerDb *db, SdbUserVisitor visit, void *userdata);
ErrCode sdb_load_channels(ServerDb *db, SdbChannelVisitor visit, void *userdata);
ErrCode sdb_load_members(ServerDb *db, SdbMemberVisitor visit, void *userdata);

ErrCode sdb_insert_user(ServerDb *db, StrSlice name, const uint8_t token_hash[SDB_TOKEN_HASH_BYTES],
                        const char *password_hash, int64_t now_ms, uint64_t *out_id);
ErrCode sdb_insert_channel(ServerDb *db, StrSlice name, uint64_t creator_id, uint8_t visibility, int64_t now_ms,
                           uint64_t *out_id);
ErrCode sdb_insert_member(ServerDb *db, uint64_t channel_id, uint64_t user_id, int64_t now_ms);
ErrCode sdb_insert_dm_channel(ServerDb *db, uint64_t lo, uint64_t hi, uint64_t creator_id, int64_t now_ms,
                              uint64_t *out_id);

ErrCode sdb_record_blob(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,
                        uint64_t owner_id, int64_t now_ms);
ErrCode sdb_blob_owned(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t user_id,
                       bool *out_owned, uint64_t *out_size);
ErrCode sdb_blob_visible(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t user_id,
                         bool *out_visible);

ErrCode sdb_visit_messages_after(ServerDb *db, uint64_t channel_id, uint64_t after_id,
                                 uint32_t limit, SdbMessageVisitor visit, void *userdata);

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

ErrCode sdb_load_emotes(ServerDb *db, SdbEmoteVisitor visit, void *userdata);
ErrCode sdb_insert_emote(ServerDb *db, StrSlice name, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,
                         uint64_t creator_id, int64_t now_ms, uint64_t *out_id);

ErrCode sdb_reaction_is_active(ServerDb *db, uint64_t message_id, uint64_t user_id, StrSlice name,
                               bool *out_active);
ErrCode sdb_reaction_names(ServerDb *db, uint64_t message_id, StrSlice name, uint32_t *out_distinct,
                           bool *out_has_name);
ErrCode sdb_set_reaction(ServerDb *db, uint64_t message_id, uint64_t user_id, StrSlice name,
                         uint64_t channel_id, bool is_active, uint64_t seq);
ErrCode sdb_max_reaction_seq(ServerDb *db, uint64_t *out_seq);
ErrCode sdb_visit_reactions_after(ServerDb *db, uint64_t channel_id, uint64_t after_seq, uint32_t limit,
                                  SdbReactionVisitor visit, void *userdata);

ErrCode sdb_meta_get(ServerDb *db, const char *key, uint8_t *out, size_t len, bool *out_found);
ErrCode sdb_meta_set(ServerDb *db, const char *key, ByteSlice value);

ErrCode sdb_password_hash(ServerDb *db, uint64_t user_id, char out_hash[SDB_PASSWORD_HASH_CHARS], bool *out_has);
ErrCode sdb_set_password_hash(ServerDb *db, uint64_t user_id, const char *password_hash);
ErrCode sdb_set_profile(ServerDb *db, uint64_t user_id, StrSlice display_name, StrSlice status, StrSlice bio,
                        uint64_t revision);
ErrCode sdb_set_avatar(ServerDb *db, uint64_t user_id, const AvatarPair *avatar, uint64_t revision);

typedef struct {
    uint64_t user_id;
    uint8_t secret_hash[SDB_SECRET_HASH_BYTES];
    int64_t expires_at_ms;
} SdbSession;

ErrCode sdb_insert_session(ServerDb *db, uint64_t user_id, const uint8_t secret_hash[SDB_SECRET_HASH_BYTES],
                           int64_t now_ms, int64_t expires_at_ms, uint64_t *out_session_id);
ErrCode sdb_find_session(ServerDb *db, uint64_t session_id, bool *out_found, SdbSession *out_session);
ErrCode sdb_delete_session(ServerDb *db, uint64_t session_id);
ErrCode sdb_prune_sessions(ServerDb *db, uint64_t user_id, int64_t now_ms, uint32_t keep);
ErrCode sdb_refresh_session(ServerDb *db, uint64_t session_id, const uint8_t secret_hash[SDB_SECRET_HASH_BYTES],
                            int64_t expires_at_ms);
ErrCode sdb_delete_user_sessions(ServerDb *db, uint64_t user_id);

ErrCode sdb_find_user_id(ServerDb *db, StrSlice name, bool *out_found, uint64_t *out_user_id);

ErrCode sdb_set_reset_code(ServerDb *db, uint64_t user_id, const uint8_t code_hash[SDB_SECRET_HASH_BYTES],
                           int64_t now_ms, int64_t expires_at_ms);
ErrCode sdb_take_reset_code(ServerDb *db, uint64_t user_id, const uint8_t code_hash[SDB_SECRET_HASH_BYTES],
                            int64_t now_ms, bool *out_matches);

ErrCode sdb_blob_is_referenced(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], bool *out_referenced);
ErrCode sdb_delete_blob(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES]);

ErrCode sdb_record_channel_blob(ServerDb *db, uint64_t channel_id,
                                const uint8_t sha256[ATTACH_SHA256_BYTES]);
ErrCode sdb_max_message_id(ServerDb *db, uint64_t *out_id);
typedef void (*SdbUserBytesVisitor)(uint64_t user_id, uint64_t total_bytes, void *userdata);
ErrCode sdb_load_user_blob_bytes(ServerDb *db, SdbUserBytesVisitor visit, void *userdata);

ErrCode sdb_set_user_e2ee_key(ServerDb *db, uint64_t user_id, const E2eePublicBundle *bundle);

#define SDB_MAX_SENDER_KEY_BYTES 512u

typedef struct {
    uint64_t row_id;
    uint64_t channel_id;
    uint64_t sender_id;
    uint32_t epoch;
    uint8_t ciphertext[SDB_MAX_SENDER_KEY_BYTES];
    size_t ciphertext_len;
} SdbSenderKey;

ErrCode sdb_remove_member(ServerDb *db, uint64_t channel_id, uint64_t user_id);
ErrCode sdb_put_sender_key(ServerDb *db, uint64_t channel_id, uint64_t sender_id, uint64_t recipient_id,
                           uint32_t epoch, ByteSlice ciphertext, int64_t now_ms, uint32_t keep_epochs);
ErrCode sdb_next_sender_key(ServerDb *db, uint64_t recipient_id, uint64_t after_row_id, bool *out_found,
                            SdbSenderKey *out_key);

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

ErrCode sdb_record_message_meta(ServerDb *db, const SdbMessageMeta *meta);
ErrCode sdb_get_message_meta(ServerDb *db, uint64_t message_id, bool *out_found,
                             SdbMessageMeta *out_meta);
ErrCode sdb_bump_thread_reply(ServerDb *db, uint64_t parent_id, int64_t reply_at_ms);
ErrCode sdb_mark_message_edited(ServerDb *db, uint64_t target_message_id, int64_t edited_at_ms);
ErrCode sdb_mark_message_deleted(ServerDb *db, uint64_t target_message_id);
ErrCode sdb_record_is_redacted(ServerDb *db, uint64_t message_id, bool *out_redacted);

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

bool sdb_invite_is_usable(const SdbInvite *invite, int64_t now_ms);
ErrCode sdb_insert_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint64_t creator_id,
                          int64_t now_ms, int64_t expires_at_ms, uint32_t max_uses, uint64_t *out_id);
ErrCode sdb_find_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], bool *out_found,
                        SdbInvite *out_invite);
ErrCode sdb_redeem_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint64_t user_id,
                          int64_t now_ms, bool *out_redeemed);
ErrCode sdb_revoke_invite(ServerDb *db, uint64_t invite_id, uint64_t creator_id, bool *out_found);
ErrCode sdb_revoke_invite_by_hash(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], bool *out_found);
ErrCode sdb_visit_invites(ServerDb *db, uint64_t creator_id, uint64_t after_id, uint32_t limit,
                          SdbInviteVisitor visit, void *userdata);
ErrCode sdb_blob_totals(ServerDb *db, uint64_t *out_files, uint64_t *out_bytes);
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

ErrCode sdb_count_pins(ServerDb *db, uint64_t channel_id, uint32_t *out_count);
ErrCode sdb_add_pin(ServerDb *db, const SdbPin *pin, bool *out_added);
ErrCode sdb_remove_pin(ServerDb *db, uint64_t channel_id, uint64_t message_id, bool *out_removed);
ErrCode sdb_list_pins(ServerDb *db, uint64_t channel_id, uint64_t after_message_id, SdbPin *out,
                      uint32_t cap, uint32_t *out_count);
ErrCode sdb_set_read_cursor(ServerDb *db, const SdbReadCursor *cursor);
ErrCode sdb_list_read_cursors(ServerDb *db, uint64_t channel_id, uint64_t viewer_id, uint64_t after_user_id,
                              SdbReadCursor *out, uint32_t cap, uint32_t *out_count);
ErrCode sdb_delete_member_cursor(ServerDb *db, uint64_t channel_id, uint64_t user_id);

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

ErrCode sdb_count_user_scheduled(ServerDb *db, uint64_t user_id, uint32_t *out_count);
ErrCode sdb_insert_scheduled(ServerDb *db, const SdbScheduledMeta *meta, ByteSlice ciphertext,
                             uint64_t *out_id);
ErrCode sdb_delete_scheduled_own(ServerDb *db, uint64_t scheduled_id, uint64_t user_id, bool *out_deleted);
ErrCode sdb_delete_scheduled_by_id(ServerDb *db, uint64_t scheduled_id);
ErrCode sdb_list_user_scheduled(ServerDb *db, uint64_t user_id, SdbScheduledMeta *out, uint32_t cap,
                                uint32_t *out_count);
ErrCode sdb_next_scheduled_due_ms(ServerDb *db, int64_t *out_due_ms);
ErrCode sdb_next_due_scheduled(ServerDb *db, int64_t now_ms, SdbScheduledMeta *out_meta, uint8_t *out_ct,
                               size_t ct_cap, bool *out_found);
ErrCode sdb_get_user_bookmarks(ServerDb *db, uint64_t user_id, uint64_t *out_version,
                               int64_t *out_updated_at_ms, uint8_t *out_blob, size_t blob_cap,
                               size_t *out_len, bool *out_found);
ErrCode sdb_set_user_bookmarks(ServerDb *db, uint64_t user_id, uint64_t version, int64_t updated_at_ms,
                               ByteSlice blob);

#define SDB_TOTP_SECRET_BYTES     20u
#define SDB_MAX_GROUP_MEMBER_IDS  256u
#define SDB_MAX_KEY_BACKUP_BYTES  1024u

ErrCode sdb_set_profile_extras(ServerDb *db, uint64_t user_id, ByteSlice extras, uint64_t revision);
ErrCode sdb_deactivate_user(ServerDb *db, uint64_t user_id, const uint8_t new_token_hash[SDB_TOKEN_HASH_BYTES],
                            uint64_t revision, int64_t now_ms);

typedef struct {
    uint64_t id;
    StrSlice name;
    uint64_t creator_id;
    ByteSlice member_ids;
} SdbUserGroup;
typedef void (*SdbUserGroupVisitor)(const SdbUserGroup *group, void *userdata);

ErrCode sdb_load_user_groups(ServerDb *db, SdbUserGroupVisitor visit, void *userdata);
ErrCode sdb_insert_user_group(ServerDb *db, StrSlice name, uint64_t creator_id, int64_t now_ms,
                              ByteSlice member_ids, uint64_t *out_id);
ErrCode sdb_update_user_group(ServerDb *db, uint64_t group_id, StrSlice name, ByteSlice member_ids);
ErrCode sdb_delete_user_group(ServerDb *db, uint64_t group_id);

typedef struct {
    uint8_t secret[SDB_TOTP_SECRET_BYTES];
    bool is_enabled;
    uint64_t last_step;
    uint32_t fail_count;
    int64_t fail_window_ms;
} SdbTotp;

ErrCode sdb_get_totp(ServerDb *db, uint64_t user_id, bool *out_found, SdbTotp *out_totp);
ErrCode sdb_set_totp_pending(ServerDb *db, uint64_t user_id, const uint8_t secret[SDB_TOTP_SECRET_BYTES]);
ErrCode sdb_update_totp_state(ServerDb *db, uint64_t user_id, const SdbTotp *state);
ErrCode sdb_delete_totp(ServerDb *db, uint64_t user_id);
ErrCode sdb_set_recovery_codes(ServerDb *db, uint64_t user_id, const uint8_t (*hashes)[SDB_SECRET_HASH_BYTES],
                               uint32_t count);
ErrCode sdb_take_recovery_code(ServerDb *db, uint64_t user_id, const uint8_t hash[SDB_SECRET_HASH_BYTES],
                               bool *out_matched);

ErrCode sdb_get_key_backup(ServerDb *db, uint64_t user_id, bool *out_found, int64_t *out_updated_at_ms,
                           uint8_t *out_blob, size_t blob_cap, size_t *out_len);
ErrCode sdb_set_key_backup(ServerDb *db, uint64_t user_id, int64_t updated_at_ms, ByteSlice blob);
ErrCode sdb_delete_key_backup(ServerDb *db, uint64_t user_id);

#define SDB_MAX_DOC_OP_BYTES        16384u
#define SDB_MAX_SIDEBAR_BLOB_BYTES  16000u
#define SDB_MAX_GUEST_CHANNELS      16u

ErrCode sdb_insert_group_dm(ServerDb *db, StrSlice key_name, uint64_t creator_id, int64_t now_ms,
                            const uint64_t *member_ids, size_t count, uint64_t *out_id);
ErrCode sdb_set_channel_name(ServerDb *db, uint64_t channel_id, StrSlice name);
ErrCode sdb_set_channel_topic(ServerDb *db, uint64_t channel_id, StrSlice topic);
ErrCode sdb_set_channel_description(ServerDb *db, uint64_t channel_id, StrSlice description);
ErrCode sdb_set_channel_visibility(ServerDb *db, uint64_t channel_id, uint8_t visibility);
ErrCode sdb_set_channel_archived(ServerDb *db, uint64_t channel_id, int64_t archived_at_ms);
ErrCode sdb_convert_group_dm(ServerDb *db, uint64_t channel_id, StrSlice name, uint64_t creator_id);
ErrCode sdb_delete_channel(ServerDb *db, uint64_t channel_id, int64_t now_ms);
ErrCode sdb_bump_member_epoch(ServerDb *db, uint64_t channel_id);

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

ErrCode sdb_doc_info(ServerDb *db, uint64_t channel_id, uint64_t doc_id, bool *out_found, uint8_t *out_kind,
                     uint32_t *out_op_count);
ErrCode sdb_append_doc_op(ServerDb *db, const SdbDocOp *op, bool is_new_doc);
ErrCode sdb_visit_doc_ops_after(ServerDb *db, uint64_t channel_id, uint64_t after_seq, uint32_t limit,
                                SdbDocOpVisitor visit, void *userdata);
ErrCode sdb_load_channel_docs(ServerDb *db, SdbChannelDocsVisitor visit, void *userdata);

ErrCode sdb_get_user_sidebar(ServerDb *db, uint64_t user_id, uint64_t *out_version, int64_t *out_updated_at_ms,
                             uint8_t *out_blob, size_t blob_cap, size_t *out_len, bool *out_found);
ErrCode sdb_set_user_sidebar(ServerDb *db, uint64_t user_id, uint64_t version, int64_t updated_at_ms,
                             ByteSlice blob);

ErrCode sdb_set_user_guest(ServerDb *db, uint64_t user_id, uint8_t guest_kind);
ErrCode sdb_insert_remote_user(ServerDb *db, StrSlice name, uint64_t global_id,
                               const uint8_t token_hash[SDB_TOKEN_HASH_BYTES], int64_t now_ms, uint64_t *out_id);
ErrCode sdb_set_invite_guest(ServerDb *db, uint64_t invite_id, uint8_t guest_kind, ByteSlice channel_ids);
ErrCode sdb_invite_guest(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint8_t *out_kind,
                         uint64_t *out_ids, size_t cap, size_t *out_count);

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
ErrCode sdb_load_user_admin(ServerDb *db, SdbUserAdminVisitor visit, void *userdata);
ErrCode sdb_set_user_role(ServerDb *db, uint64_t user_id, uint8_t role);
ErrCode sdb_get_user_role(ServerDb *db, uint64_t user_id, bool *out_found, uint8_t *out_role, bool *out_is_disabled);
ErrCode sdb_set_user_banned(ServerDb *db, uint64_t user_id, int64_t banned_at_ms);
ErrCode sdb_set_user_quota(ServerDb *db, uint64_t user_id, uint64_t quota_bytes);
ErrCode sdb_set_user_sso_subject(ServerDb *db, uint64_t user_id, StrSlice subject);
ErrCode sdb_find_user_by_sso_subject(ServerDb *db, StrSlice subject, bool *out_found, uint64_t *out_user_id);
ErrCode sdb_count_user_sessions(ServerDb *db, uint64_t user_id, int64_t now_ms, uint32_t *out_count);

typedef void (*SdbIdPairVisitor)(uint64_t a, uint64_t b, void *userdata);
ErrCode sdb_load_channel_policies(ServerDb *db, SdbIdPairVisitor visit, void *userdata);
ErrCode sdb_set_channel_posting(ServerDb *db, uint64_t channel_id, uint8_t policy);
ErrCode sdb_load_channel_managers(ServerDb *db, SdbIdPairVisitor visit, void *userdata);
ErrCode sdb_set_channel_manager(ServerDb *db, uint64_t channel_id, uint64_t user_id, bool is_manager);

ErrCode sdb_delete_emote(ServerDb *db, uint64_t emote_id);
ErrCode sdb_rename_emote(ServerDb *db, uint64_t emote_id, StrSlice name);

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
ErrCode sdb_audit_last(ServerDb *db, bool *out_found, uint64_t *out_id, uint8_t out_hash[SDB_AUDIT_HASH_BYTES]);
ErrCode sdb_audit_insert(ServerDb *db, const SdbAuditRow *row);
ErrCode sdb_audit_visit_after(ServerDb *db, uint64_t after_id, uint32_t limit, SdbAuditVisitor visit,
                              void *userdata);
ErrCode sdb_audit_visit_before(ServerDb *db, uint64_t before_id, uint32_t limit, SdbAuditVisitor visit,
                               void *userdata);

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
ErrCode sdb_insert_report(ServerDb *db, const SdbReport *report, int64_t now_ms, uint64_t *out_id);
ErrCode sdb_report_brief(ServerDb *db, uint64_t report_id, bool *out_found, SdbReport *out);
ErrCode sdb_visit_reports(ServerDb *db, bool include_resolved, uint64_t after_id, uint32_t limit,
                          SdbReportVisitor visit, void *userdata);
ErrCode sdb_resolve_report(ServerDb *db, uint64_t report_id, uint8_t action, uint64_t by_user_id, int64_t now_ms);
ErrCode sdb_count_open_reports(ServerDb *db, uint32_t *out_count);

ErrCode sdb_load_retention(ServerDb *db, SdbIdPairVisitor visit, void *userdata);
ErrCode sdb_set_retention(ServerDb *db, uint64_t channel_id, uint32_t days, bool clear);

typedef struct {
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;
} SdbBlobRef;

ErrCode sdb_channel_blob_shas(ServerDb *db, uint64_t channel_id, SdbBlobRef *out, size_t cap, size_t *out_count);
ErrCode sdb_delete_channel_blob(ServerDb *db, uint64_t channel_id, const uint8_t sha256[ATTACH_SHA256_BYTES]);
ErrCode sdb_orphan_blobs(ServerDb *db, int64_t created_before_ms, SdbBlobRef *out, size_t cap, size_t *out_count);
ErrCode sdb_blob_owner_ids(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t *out, size_t cap,
                           size_t *out_count);

ErrCode sdb_load_barriers(ServerDb *db, SdbIdPairVisitor visit, void *userdata);
ErrCode sdb_set_barrier(ServerDb *db, uint64_t group_a, uint64_t group_b, bool is_set, int64_t now_ms);

ErrCode sdb_redact_message(ServerDb *db, uint64_t channel_id, uint64_t message_id, uint64_t author_id);

#endif
