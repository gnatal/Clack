#ifndef CLACK_DB_DB_H
#define CLACK_DB_DB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/profile.h"
#include "core/str.h"
#include "db/search_query.h"

#define DB_MAX_NAME_BYTES   32u
#define DB_MAX_BODY_BYTES   8192u
#define DB_MAX_SERVER_BYTES 300u
#define DB_LEGACY_TOKEN_BYTES   32u
#define DB_IDENTITY_BYTES       32u
#define DB_E2EE_PK_BYTES        32u
#define DB_E2EE_SIG_BYTES       64u
#define DB_E2EE_SEALED_ID_BYTES 154u

typedef struct DbContext DbContext;

#define DB_CIPHER_PAGE_BYTES    4096u
#define DB_CIPHER_RESERVE_BYTES 40u

typedef bool (*DbPageTransform)(void *ctx, const uint8_t *aad, size_t aad_len, uint8_t *page,
                                size_t page_len);

typedef struct {
    DbPageTransform seal;
    DbPageTransform open;
    void *ctx;
} DbCipher;

typedef struct {
    uint64_t user_id;
    bool has_key;
    uint8_t ed25519_pk[DB_E2EE_PK_BYTES];
    uint8_t x25519_pk[DB_E2EE_PK_BYTES];
    uint8_t signature[DB_E2EE_SIG_BYTES];
    bool has_pin;
    uint8_t pinned_ed25519_pk[DB_E2EE_PK_BYTES];
    bool key_changed;
} DbPeerIdentity;

typedef struct {
    uint64_t id;
    StrSlice name;
    uint64_t profile_rev;
    StrSlice display_name;
    StrSlice status;
    StrSlice bio;
    AvatarPair avatar;
    DbPeerIdentity e2ee;
} DbUser;

typedef struct {
    uint64_t user_id;
    uint64_t revision;
    char display_name[PROFILE_MAX_DISPLAY_NAME_BYTES + 1];
    char status[PROFILE_MAX_STATUS_BYTES + 1];
    char bio[PROFILE_MAX_BIO_BYTES + 1];
    AvatarPair avatar;
} DbProfile;

typedef enum {
    DB_CHANNEL_NORMAL   = 0,
    DB_CHANNEL_DM       = 1,
    DB_CHANNEL_GROUP_DM = 2,
} DbChannelKind;

typedef struct {
    uint64_t id;
    StrSlice name;
    uint64_t last_read_id;
    uint64_t last_message_id;
    uint64_t last_reaction_seq;
    uint32_t unread_count;
    uint64_t dm_peer_id;
    DbChannelKind kind;
} DbChannel;

typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t author_id;
    StrSlice author_name;
    StrSlice body;
    int64_t sent_at_ms;
    bool has_attachment;
    Attachment attachment;
    uint64_t parent_id;
    bool broadcast_to_channel;
    uint32_t reply_count;
    int64_t last_reply_at_ms;
    int64_t edited_at_ms;
    bool is_deleted;
} DbMessage;

typedef struct {
    uint64_t channel_id;
    uint64_t parent_id;
    StrSlice body;
    int64_t updated_at_ms;
} DbDraft;

typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t parent_id;
    bool broadcast_to_channel;
    uint8_t msg_kind;
    uint64_t target_message_id;
    uint64_t client_nonce;
    StrSlice body;
    int64_t created_at_ms;
} DbOutboxItem;

typedef enum {
    DB_PAGE_LATEST,
    DB_PAGE_BEFORE,
    DB_PAGE_AFTER,
} DbPageKind;

typedef struct {
    char server[DB_MAX_SERVER_BYTES + 1];
    char user_name[DB_MAX_NAME_BYTES + 1];
    uint64_t user_id;
    bool has_legacy_token;
    uint8_t legacy_token[DB_LEGACY_TOKEN_BYTES];
    bool has_hub_identity;
    uint8_t hub_identity[DB_IDENTITY_BYTES];
    bool has_e2ee_sealed_identity;
    uint8_t e2ee_sealed_identity[DB_E2EE_SEALED_ID_BYTES];
} DbSession;

typedef struct {
    uint64_t id;
    uint64_t creator_id;
    StrSlice name;
    const uint8_t *sha256;
    uint64_t size;
} DbEmote;

typedef struct {
    uint64_t message_id;
    StrSlice name;
    uint32_t count;
    bool is_mine;
} DbReactionSummary;

typedef void (*DbUserVisitor)(const DbUser *user, void *userdata);
typedef void (*DbChannelVisitor)(const DbChannel *channel, void *userdata);
typedef void (*DbMemberVisitor)(uint64_t channel_id, uint64_t user_id, bool is_key_notice_dismissed,
                                void *userdata);
typedef void (*DbMessageVisitor)(const DbMessage *msg, void *userdata);
typedef void (*DbEmoteVisitor)(const DbEmote *emote, void *userdata);
typedef void (*DbReactionVisitor)(const DbReactionSummary *reaction, void *userdata);
typedef void (*DbDraftVisitor)(const DbDraft *draft, void *userdata);
typedef void (*DbOutboxVisitor)(const DbOutboxItem *item, void *userdata);

ErrCode db_open(const char *path, DbContext **out_db);
ErrCode db_open_encrypted(const char *path, const DbCipher *cipher, DbContext **out_db);
ErrCode db_delete_files(const char *path);

#define DB_SET_ASIDE_SUFFIX ".older-copy"

StrSlice db_file_path(const DbContext *db);
ErrCode db_get_generation(DbContext *db, uint64_t *out_generation);
ErrCode db_is_older_copy(DbContext *db, uint64_t expected_generation, bool *out_is_older);
ErrCode db_advance_generation(DbContext *db, uint64_t min_generation, uint64_t *out_generation);
ErrCode db_set_aside_files(const char *path);
void db_close(DbContext **db);

ErrCode db_begin(DbContext *db);
ErrCode db_commit(DbContext *db);

ErrCode db_upsert_user(DbContext *db, uint64_t id, StrSlice name);
ErrCode db_upsert_channel(DbContext *db, uint64_t id, StrSlice name);
ErrCode db_upsert_dm(DbContext *db, uint64_t id, uint64_t peer_id);
ErrCode db_upsert_group_dm(DbContext *db, uint64_t id);
ErrCode db_insert_member(DbContext *db, uint64_t channel_id, uint64_t user_id);
ErrCode db_insert_message(DbContext *db, const DbMessage *msg, int64_t received_at_ms,
                          bool *out_is_new);
ErrCode db_replace_message(DbContext *db, const DbMessage *msg, bool *out_replaced);
ErrCode db_set_last_read(DbContext *db, uint64_t channel_id, uint64_t message_id);
ErrCode db_set_profile(DbContext *db, const DbProfile *profile);
ErrCode db_set_peer_identity(DbContext *db, const DbPeerIdentity *peer);

ErrCode db_load_users(DbContext *db, DbUserVisitor visit, void *userdata);
ErrCode db_load_channels(DbContext *db, uint64_t self_user_id, DbChannelVisitor visit, void *userdata);
ErrCode db_load_members(DbContext *db, DbMemberVisitor visit, void *userdata);
ErrCode db_load_page(DbContext *db, uint64_t channel_id, DbPageKind kind, uint64_t anchor_id,
                     uint32_t limit, DbMessageVisitor visit, void *userdata);

ErrCode db_upsert_emote(DbContext *db, const DbEmote *emote);
ErrCode db_delete_emote(DbContext *db, uint64_t emote_id);
ErrCode db_load_emotes(DbContext *db, DbEmoteVisitor visit, void *userdata);
ErrCode db_apply_reaction(DbContext *db, uint64_t channel_id, uint64_t message_id, uint64_t user_id,
                          StrSlice name, bool is_active, uint64_t seq);
ErrCode db_load_reactions(DbContext *db, uint64_t channel_id, uint64_t first_id, uint64_t last_id,
                          uint64_t self_user_id, DbReactionVisitor visit, void *userdata);

#define DB_SENDER_CHAIN_BYTES  32u
#define DB_SENDER_KEEP_EPOCHS  32u
#define DB_SEARCH_MAX_QUERY    256u
#define DB_SEARCH_MAX_RESULTS  200u

typedef struct {
    uint64_t channel_id;
    uint64_t sender_id;
    uint32_t epoch;
    uint32_t iteration;
    uint8_t chain_key[DB_SENDER_CHAIN_BYTES];
} DbSenderKey;

typedef void (*DbSenderKeyVisitor)(const DbSenderKey *key, void *userdata);
typedef ErrCode (*DbDmReplayVisitor)(uint64_t replay_key, uint64_t message_id, void *userdata);

ErrCode db_delete_channel(DbContext *db, uint64_t channel_id);
ErrCode db_delete_member(DbContext *db, uint64_t channel_id, uint64_t user_id);
ErrCode db_dismiss_key_notice(DbContext *db, uint64_t channel_id);
ErrCode db_save_sender_key(DbContext *db, const DbSenderKey *key, int64_t installed_at_ms);
ErrCode db_load_sender_keys(DbContext *db, DbSenderKeyVisitor visit, void *userdata);
ErrCode db_delete_sender_keys(DbContext *db, uint64_t channel_id, uint64_t sender_id);
ErrCode db_save_dm_replay(DbContext *db, uint64_t replay_key, uint64_t message_id);
ErrCode db_load_dm_replay(DbContext *db, DbDmReplayVisitor visit, void *userdata);
ErrCode db_search_messages(DbContext *db, StrSlice query, uint32_t limit, DbMessageVisitor visit,
                           void *userdata);
ErrCode db_search_messages_structured(DbContext *db, const SearchQuery *query, uint32_t limit,
                                      DbMessageVisitor visit, void *userdata);
ErrCode db_list_files(DbContext *db, const SearchQuery *filter, uint32_t limit,
                      DbMessageVisitor visit, void *userdata);

ErrCode db_edit_message(DbContext *db, uint64_t message_id, uint64_t author_id, StrSlice new_body,
                        int64_t edited_at_ms, bool *out_updated);
ErrCode db_delete_message(DbContext *db, uint64_t message_id, uint64_t author_id, bool *out_deleted);
ErrCode db_get_message_info(DbContext *db, uint64_t message_id, bool *out_found,
                            uint64_t *out_author_id, uint64_t *out_parent_id, bool *out_deleted);
ErrCode db_load_thread_replies(DbContext *db, uint64_t channel_id, uint64_t parent_id,
                               uint32_t limit, DbMessageVisitor visit, void *userdata);
ErrCode db_load_threads(DbContext *db, uint64_t self_user_id, uint32_t limit,
                        DbMessageVisitor visit, void *userdata);
ErrCode db_follow_thread(DbContext *db, uint64_t channel_id, uint64_t parent_id, bool follow);
ErrCode db_save_draft(DbContext *db, uint64_t channel_id, uint64_t parent_id, StrSlice body,
                      int64_t updated_at_ms);
ErrCode db_load_drafts(DbContext *db, DbDraftVisitor visit, void *userdata);
ErrCode db_outbox_enqueue(DbContext *db, const DbOutboxItem *item, uint64_t *out_id);
ErrCode db_outbox_load(DbContext *db, DbOutboxVisitor visit, void *userdata);
ErrCode db_outbox_remove(DbContext *db, uint64_t client_nonce);

typedef struct {
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t pinned_by;
    int64_t pinned_at_ms;
} DbPin;
typedef void (*DbPinVisitor)(const DbPin *pin, void *userdata);

ErrCode db_set_pin(DbContext *db, const DbPin *pin, bool is_pinned);
ErrCode db_clear_pins(DbContext *db);
ErrCode db_load_pins(DbContext *db, DbPinVisitor visit, void *userdata);
ErrCode db_load_pinned_messages(DbContext *db, uint64_t channel_id, uint32_t limit, DbMessageVisitor visit,
                                void *userdata);
ErrCode db_set_read_cursor(DbContext *db, uint64_t channel_id, uint64_t last_read_id);
ErrCode db_count_unread(DbContext *db, uint64_t channel_id, uint64_t last_read_id, uint64_t self_user_id,
                        uint32_t *out_count);

#define DB_BOOKMARK_PREVIEW_MAX  256u
#define DB_REMINDER_TEXT_MAX     256u
#define DB_REMINDER_STATE_MAX    2u
#define DB_SCHEDULED_BODY_MAX    4096u
#define DB_MAX_BOOKMARKS         256u
#define DB_MAX_REMINDERS         128u
#define DB_MAX_SCHEDULED_DRAFTS  64u

typedef struct {
    uint64_t message_id;
    uint64_t channel_id;
    uint64_t author_id;
    int64_t saved_at_ms;
    int64_t due_at_ms;
    uint8_t status;
    char preview[DB_BOOKMARK_PREVIEW_MAX + 1];
} DbBookmark;

typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t message_id;
    int64_t remind_at_ms;
    int64_t created_at_ms;
    uint8_t state;
    char text[DB_REMINDER_TEXT_MAX + 1];
} DbReminder;

typedef struct {
    uint64_t scheduled_id;
    uint64_t channel_id;
    int64_t deliver_at_ms;
    char body[DB_SCHEDULED_BODY_MAX + 1];
    size_t body_len;
} DbScheduledDraft;

typedef void (*DbBookmarkVisitor)(const DbBookmark *bookmark, void *userdata);
typedef void (*DbReminderVisitor)(const DbReminder *reminder, void *userdata);
typedef void (*DbScheduledDraftVisitor)(const DbScheduledDraft *draft, void *userdata);

ErrCode db_upsert_bookmark(DbContext *db, const DbBookmark *b);
ErrCode db_delete_bookmark(DbContext *db, uint64_t message_id);
ErrCode db_clear_bookmarks(DbContext *db);
ErrCode db_load_bookmarks(DbContext *db, uint32_t limit, DbBookmarkVisitor visit, void *userdata);

ErrCode db_upsert_reminder(DbContext *db, const DbReminder *r);
ErrCode db_delete_reminder(DbContext *db, uint64_t id);
ErrCode db_clear_reminders(DbContext *db);
ErrCode db_load_reminders(DbContext *db, uint32_t limit, DbReminderVisitor visit, void *userdata);

ErrCode db_upsert_scheduled_draft(DbContext *db, const DbScheduledDraft *d);
ErrCode db_delete_scheduled_draft(DbContext *db, uint64_t scheduled_id);
ErrCode db_load_scheduled_drafts(DbContext *db, uint32_t limit, DbScheduledDraftVisitor visit,
                                 void *userdata);

ErrCode db_get_personal_sync_version(DbContext *db, uint64_t *out_version);
ErrCode db_set_personal_sync_version(DbContext *db, uint64_t version);

#define DB_ACTIVITY_PREVIEW_MAX 200u
#define DB_MAX_ACTIVITY         200u
#define DB_NOTIFY_LEVEL_MAX     3u

typedef struct {
    uint64_t channel_id;
    uint8_t notify_level;
    bool is_muted;
} DbChannelPrefs;

typedef enum {
    DB_ACTIVITY_MENTION  = 0,
    DB_ACTIVITY_KEYWORD  = 1,
    DB_ACTIVITY_DM       = 2,
    DB_ACTIVITY_REPLY    = 3,
    DB_ACTIVITY_REACTION = 4,
} DbActivityKind;
#define DB_ACTIVITY_KIND_MAX 4u

typedef struct {
    uint64_t message_id;
    uint64_t channel_id;
    uint64_t author_id;
    uint8_t kind;
    int64_t at_ms;
    bool is_read;
    char preview[DB_ACTIVITY_PREVIEW_MAX + 1];
} DbActivity;

typedef void (*DbChannelPrefsVisitor)(const DbChannelPrefs *prefs, void *userdata);
typedef void (*DbActivityVisitor)(const DbActivity *activity, void *userdata);

ErrCode db_set_channel_prefs(DbContext *db, const DbChannelPrefs *prefs);
ErrCode db_load_channel_prefs(DbContext *db, DbChannelPrefsVisitor visit, void *userdata);
ErrCode db_add_activity(DbContext *db, const DbActivity *activity);
ErrCode db_mark_activity_read(DbContext *db, uint64_t message_id);
ErrCode db_load_activity(DbContext *db, uint32_t limit, DbActivityVisitor visit, void *userdata);

#define DB_MOD_WARNING_NOTE_MAX 250u
#define DB_MAX_MOD_WARNINGS     16u

typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t by_user_id;
    int64_t received_at_ms;
    char note[DB_MOD_WARNING_NOTE_MAX + 1];
} DbModWarning;

typedef void (*DbModWarningVisitor)(const DbModWarning *warning, void *userdata);

ErrCode db_add_moderation_warning(DbContext *db, const DbModWarning *warning);
ErrCode db_delete_moderation_warning(DbContext *db, uint64_t id);
ErrCode db_load_moderation_warnings(DbContext *db, uint32_t limit, DbModWarningVisitor visit, void *userdata);

ErrCode db_load_session(DbContext *db, DbSession *out_session);
ErrCode db_save_session(DbContext *db, const DbSession *session);
ErrCode db_forget_hub_identity(DbContext *db);

#endif
