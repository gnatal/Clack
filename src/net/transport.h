#ifndef CLACK_NET_TRANSPORT_H
#define CLACK_NET_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/profile.h"
#include "core/slab_ring.h"
#include "core/str.h"
#include "crypto/auth.h"
#include "crypto/crypto.h"
#include "net/protocol.h"

#define NET_MAX_HOST_BYTES 255u
#define NET_MAX_TLS_CA_PATH_BYTES 512u
#define NET_MAX_UPLOADS    16u
#define NET_MAX_DOWNLOADS  32u

typedef enum {
    NET_CMD_CONNECT,
    NET_CMD_SEND_TEXT,
    NET_CMD_CREATE_CHANNEL,
    NET_CMD_INVITE,
    NET_CMD_SYNC,
    NET_CMD_DISCONNECT,
    NET_CMD_UPLOAD,
    NET_CMD_FETCH_BLOB,
    NET_CMD_REACT,
    NET_CMD_SET_PROFILE,
    NET_CMD_CLEAR_AVATAR,
    NET_CMD_SIGN_OUT,
    NET_CMD_OPEN_DM,
    NET_CMD_CALL_START,
    NET_CMD_CALL_ACCEPT,
    NET_CMD_CALL_HANGUP,
    NET_CMD_CALL_MEDIA_STATE,
    NET_CMD_PUBLISH_IDENTITY,
    NET_CMD_SEND_E2EE,
    NET_CMD_LEAVE_CHANNEL,
    NET_CMD_KICK,
    NET_CMD_SEND_SENDER_KEY,
    NET_CMD_INVITE_LINK_CREATE,
    NET_CMD_INVITE_LINK_REVOKE,
    NET_CMD_INVITE_LINK_LIST,
    NET_CMD_PIN_SET,
    NET_CMD_TYPING,
    NET_CMD_READ_CURSOR,
    NET_CMD_SCHEDULED_CREATE,
    NET_CMD_SCHEDULED_CANCEL,
    NET_CMD_SCHEDULED_LIST,
    NET_CMD_BOOKMARK_SYNC,
    NET_CMD_SET_PRESENCE,
    NET_CMD_USER_GROUP_SET,
    NET_CMD_CHANGE_PASSWORD,
    NET_CMD_DELETE_ACCOUNT,
    NET_CMD_TOTP,
    NET_CMD_TOTP_VERIFY,
    NET_CMD_KEY_BACKUP,
    NET_CMD_DEVICE_LINK,
    NET_CMD_CHANNEL_LIST_PUBLIC,
    NET_CMD_CHANNEL_JOIN,
    NET_CMD_CHANNEL_UPDATE,
    NET_CMD_OPEN_GROUP_DM,
    NET_CMD_CONVERT_GROUP_DM,
    NET_CMD_GUEST_INVITE_CREATE,
    NET_CMD_DOC_SYNC,
    NET_CMD_SIDEBAR_SYNC,
    NET_CMD_DOC_OP,
    NET_CMD_BACKFILL_ALL,
    NET_CMD_HUDDLE_START,
    NET_CMD_HUDDLE_JOIN,
    NET_CMD_HUDDLE_LEAVE,
    NET_CMD_HUDDLE_STATE,
    NET_CMD_HUDDLE_KEY,
    NET_CMD_ADMIN,
    NET_CMD_REPORT_MESSAGE,
    NET_CMD_COMMAND_REGISTER,
    NET_CMD_COMMAND_INVOKE,
    NET_CMD_CARD_ACTION,
    NET_CMD_BOT_RESPOND,
} NetCommandType;

typedef enum {
    NET_AUTH_TOKEN,
    NET_AUTH_LOGIN,
    NET_AUTH_REGISTER,
    NET_AUTH_RESET,
    NET_AUTH_SSO,
} NetAuthMethod;

typedef struct {
    char user_name[PROTO_MAX_NAME_BYTES + 1];
    NetAuthMethod method;
    uint8_t token[PROTO_TOKEN_BYTES];
    char password[PASSWORD_MAX_BYTES + 1];
    size_t password_len;
    char reset_code[RESET_CODE_CHARS];
    bool has_legacy_token;
    uint8_t legacy_token[PROTO_LEGACY_TOKEN_BYTES];
    bool has_invite;
    char invite_code[PROTO_INVITE_CODE_CHARS];
    char sso_nonce[PROTO_MAX_SSO_NONCE_BYTES + 1];
    char id_token[PROTO_MAX_ID_TOKEN_BYTES];
    size_t id_token_len;
    bool has_pinned_identity;
    uint8_t pinned_identity[AUTH_IDENTITY_PUBLIC_BYTES];
} NetCredentials;

typedef struct {
    NetCommandType type;
    union {
        struct {
            char host[NET_MAX_HOST_BYTES + 1];
            uint16_t port;
            bool use_tls;
            char tls_ca_file[NET_MAX_TLS_CA_PATH_BYTES];
        } connect;
        struct {
            uint64_t expires_in_ms;
            uint32_t max_uses;
        } invite_link_create;
        struct {
            uint64_t invite_id;
        } invite_link_revoke;
        struct {
            uint64_t channel_id;
            uint64_t client_nonce;
            char *text;
            size_t text_len;
        } send_text;
        struct {
            char name[PROTO_MAX_NAME_BYTES + 1];
            ProtoVisibility visibility;
        } create_channel;
        struct {
            uint64_t channel_id;
            char user_name[PROTO_MAX_NAME_BYTES + 1];
        } invite;
        struct {
            uint64_t user_id;
        } open_dm;
        struct {
            uint64_t channel_id;
            uint64_t after_id;
            uint64_t after_reaction_seq;
        } sync;
        struct {
            uint64_t channel_id;
            char emote_name[PROTO_MAX_NAME_BYTES + 1];
            bool is_avatar;
            bool is_e2ee;
            uint64_t parent_id;
            bool broadcast_to_channel;
            uint8_t *e2ee_envelope;
            size_t e2ee_envelope_len;
            Attachment attachment;
            uint8_t *bytes;
        } upload;
        struct {
            char display_name[PROFILE_MAX_DISPLAY_NAME_BYTES + 1];
            char status[PROFILE_MAX_STATUS_BYTES + 1];
            char bio[PROFILE_MAX_BIO_BYTES + 1];
            ProfileExtrasText extras;
        } set_profile;
        struct {
            uint8_t sha256[ATTACH_SHA256_BYTES];
            uint64_t size;
        } fetch_blob;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            char name[PROTO_MAX_NAME_BYTES + 1];
            bool is_add;
        } react;
        struct {
            uint64_t channel_id;
            bool want_video;
            bool relay_only;
            uint8_t media_pubkey[PROTO_KEY_BYTES];
            uint32_t local_ip_be;
            uint16_t udp_port;
        } call_start;
        struct {
            uint64_t call_id;
            bool want_video;
            bool relay_only;
            uint8_t media_pubkey[PROTO_KEY_BYTES];
            uint32_t local_ip_be;
            uint16_t udp_port;
        } call_accept;
        struct {
            uint64_t call_id;
            ProtoCallEndReason reason;
        } call_hangup;
        struct {
            uint64_t call_id;
            bool is_muted;
            bool has_video;
            bool is_speaking;
        } call_media_state;
        struct {
            uint8_t ed25519_pk[PROTO_IDENTITY_BYTES];
            uint8_t x25519_pk[PROTO_KEY_BYTES];
            uint8_t signature[PROTO_SIGNATURE_BYTES];
        } publish_identity;
        struct {
            uint64_t channel_id;
            uint64_t client_nonce;
            ProtoMsgKind msg_kind;
            uint64_t parent_id;
            uint64_t target_message_id;
            bool broadcast_to_channel;
            bool has_blob;
            uint8_t blob_sha256[PROTO_SHA256_BYTES];
            uint64_t blob_size;
            uint8_t *ciphertext;
            size_t ciphertext_len;
        } send_e2ee;
        struct {
            uint64_t channel_id;
        } leave_channel;
        struct {
            uint64_t channel_id;
            uint64_t user_id;
        } kick;
        struct {
            uint64_t channel_id;
            uint64_t recipient_id;
            uint32_t epoch;
            uint8_t *ciphertext;
            size_t ciphertext_len;
        } send_sender_key;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            bool is_pinned;
        } pin_set;
        struct {
            uint64_t channel_id;
        } typing;
        struct {
            uint64_t channel_id;
            uint64_t last_read_message_id;
            bool share_receipt;
        } read_cursor;
        struct {
            uint64_t channel_id;
            int64_t deliver_at_ms;
            uint64_t parent_id;
            bool broadcast_to_channel;
            bool has_blob;
            uint8_t blob_sha256[PROTO_SHA256_BYTES];
            uint64_t blob_size;
            uint8_t *ciphertext;
            size_t ciphertext_len;
        } scheduled_create;
        struct {
            uint64_t scheduled_id;
        } scheduled_cancel;
        struct {
            uint64_t version;
            uint8_t *blob;
            size_t blob_len;
        } bookmark_sync;
        struct {
            ProtoPresence presence;
        } set_presence;
        struct {
            uint64_t group_id;
            bool is_delete;
            char name[PROTO_MAX_NAME_BYTES + 1];
            uint8_t *member_ids_be;
            size_t member_count;
        } user_group_set;
        struct {
            char old_password[PASSWORD_MAX_BYTES + 1];
            size_t old_len;
            char new_password[PASSWORD_MAX_BYTES + 1];
            size_t new_len;
        } change_password;
        struct {
            char password[PASSWORD_MAX_BYTES + 1];
            size_t password_len;
        } delete_account;
        struct {
            ProtoTotpAction action;
            char password[PASSWORD_MAX_BYTES + 1];
            size_t password_len;
            uint32_t code;
        } totp;
        struct {
            bool is_recovery;
            uint32_t code;
            char recovery_code[RESET_CODE_CHARS];
        } totp_verify;
        struct {
            ProtoKeyBackupOp op;
            uint8_t *blob;
            size_t blob_len;
        } key_backup;
        struct {
            uint64_t link_id;
            ProtoDeviceLinkStep step;
            uint8_t data[PROTO_MAX_DEVICE_LINK_BYTES];
            size_t data_len;
        } device_link;
        struct {
            uint64_t channel_id;
        } channel_join;
        struct {
            uint64_t channel_id;
            ProtoChannelUpdateOp op;
            char text[PROTO_MAX_DESCRIPTION_BYTES + 1];
            size_t text_len;
            ProtoVisibility visibility;
        } channel_update;
        struct {
            uint64_t member_ids[PROTO_MAX_GROUP_DM_OTHERS];
            size_t member_count;
            uint8_t wire_ids[PROTO_MAX_GROUP_DM_OTHERS * 8u];
        } open_group_dm;
        struct {
            uint64_t channel_id;
            char name[PROTO_MAX_NAME_BYTES + 1];
        } convert_group_dm;
        struct {
            uint64_t expires_in_ms;
            uint32_t max_uses;
            ProtoGuestKind guest_kind;
            uint64_t channel_ids[PROTO_MAX_GUEST_CHANNELS];
            size_t channel_count;
            uint8_t wire_ids[PROTO_MAX_GUEST_CHANNELS * 8u];
        } guest_invite_create;
        struct {
            uint64_t channel_id;
            uint64_t after_seq;
        } doc_sync;
        struct {
            uint64_t version;
            uint8_t *blob;
            size_t blob_len;
        } sidebar_sync;
        struct {
            uint64_t channel_id;
            uint64_t doc_id;
            ProtoDocKind doc_kind;
            uint64_t client_nonce;
            uint64_t recipient_id;
            uint32_t key_id;
            uint8_t *ciphertext;
            size_t ciphertext_len;
        } doc_op;
        struct {
            uint64_t cursor_channel_id;
            uint64_t cursor_after_id;
            uint32_t max_messages;
        } backfill_all;
        struct {
            uint64_t channel_id;
            uint64_t thread_id;
            bool want_video;
            uint8_t media_pubkey[PROTO_KEY_BYTES];
        } huddle_start;
        struct {
            uint64_t huddle_id;
            bool want_video;
            uint8_t media_pubkey[PROTO_KEY_BYTES];
        } huddle_join;
        struct {
            uint64_t huddle_id;
        } huddle_leave;
        struct {
            uint64_t huddle_id;
            uint64_t thread_id;
            uint8_t state_flags;
        } huddle_state;
        struct {
            uint64_t huddle_id;
            uint64_t recipient_id;
            uint32_t epoch;
            uint8_t sealed_key[PROTO_HUDDLE_SEALED_KEY_BYTES];
        } huddle_key;
        struct {
            ProtoAdminOp op;
            uint64_t target_id;
            uint64_t target2_id;
            uint32_t value;
            char text[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
        } admin;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            ProtoReportReason reason;
            char note[PROTO_MAX_REPORT_NOTE_BYTES + 1];
            uint8_t *sealed;
            size_t sealed_len;
        } report_message;
        struct {
            bool is_delete;
            char name[PROTO_MAX_NAME_BYTES + 1];
            char usage[PROTO_MAX_COMMAND_USAGE_BYTES + 1];
            char description[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
        } command_register;
        struct {
            uint64_t channel_id;
            char name[PROTO_MAX_NAME_BYTES + 1];
            char *args;
            size_t args_len;
        } command_invoke;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            uint8_t action_index;
            uint8_t option_index;
        } card_action;
        struct {
            uint64_t interaction_id;
            bool is_public;
            char *text;
            size_t text_len;
        } bot_respond;
    } data;
} NetCommand;

typedef enum {
    NET_EVT_SECURED,
    NET_EVT_WELCOME,
    NET_EVT_USER,
    NET_EVT_CHANNEL,
    NET_EVT_MEMBER,
    NET_EVT_MESSAGE,
    NET_EVT_SYNC_DONE,
    NET_EVT_SERVER_ERROR,
    NET_EVT_SEND_FAILED,
    NET_EVT_DISCONNECTED,
    NET_EVT_TRANSFER_PROGRESS,
    NET_EVT_UPLOAD_DONE,
    NET_EVT_UPLOAD_FAILED,
    NET_EVT_BLOB_FETCHED,
    NET_EVT_BLOB_FAILED,
    NET_EVT_EMOTE,
    NET_EVT_REACTION,
    NET_EVT_PROFILE,
    NET_EVT_CALL_RING,
    NET_EVT_CALL_ANSWERED,
    NET_EVT_CALL_ENDED,
    NET_EVT_CALL_STATE,
    NET_EVT_MESSAGE_ACK,
    NET_EVT_IDENTITY_KEY,
    NET_EVT_E2EE_MESSAGE,
    NET_EVT_MEMBER_LEFT,
    NET_EVT_SENDER_KEY,
    NET_EVT_WORKSPACE_INFO,
    NET_EVT_INVITE_LINK,
    NET_EVT_INVITE_LIST_DONE,
    NET_EVT_PIN_UPDATE,
    NET_EVT_TYPING,
    NET_EVT_READ_CURSOR,
    NET_EVT_SCHEDULED_ITEM,
    NET_EVT_SCHEDULED_LIST_DONE,
    NET_EVT_BOOKMARK_SYNC,
    NET_EVT_USER_GROUP,
    NET_EVT_PASSWORD_CHANGED,
    NET_EVT_ACCOUNT_DELETED,
    NET_EVT_TOTP,
    NET_EVT_TOTP_CHALLENGE,
    NET_EVT_KEY_BACKUP,
    NET_EVT_DEVICE_LINK,
    NET_EVT_CHANNEL_DIRECTORY,
    NET_EVT_CHANNEL_LIST_DONE,
    NET_EVT_CHANNEL_REMOVED,
    NET_EVT_DOC_OP,
    NET_EVT_DOC_SYNC_DONE,
    NET_EVT_SIDEBAR_SYNC,
    NET_EVT_BACKFILL_DONE,
    NET_EVT_BLOB_QUOTA,
    NET_EVT_HUDDLE_PARTICIPANTS,
    NET_EVT_HUDDLE_STATE,
    NET_EVT_HUDDLE_KEY,
    NET_EVT_ADMIN_RESULT,
    NET_EVT_ADMIN_USER,
    NET_EVT_ADMIN_AUDIT,
    NET_EVT_ADMIN_REPORT,
    NET_EVT_ADMIN_STATS,
    NET_EVT_ADMIN_LIST_DONE,
    NET_EVT_MODERATION,
    NET_EVT_COMMAND,
    NET_EVT_EPHEMERAL,
    NET_EVT_BOT_EVENT,
    NET_EVT_ADMIN_BOT,
    NET_EVT_ADMIN_WEBHOOK,
    NET_EVT_ADMIN_DELIVERY,
} NetEventType;

typedef struct {
    NetEventType type;
    union {
        struct {
            char safety_code[CRYPTO_SAFETY_CODE_CHARS];
            uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES];
            char fingerprint[AUTH_FINGERPRINT_CHARS];
            bool is_new_identity;
        } secured;
        struct {
            uint64_t user_id;
            bool has_new_token;
            uint8_t token[PROTO_TOKEN_BYTES];
            uint8_t account_flags;
        } welcome;
        struct {
            uint64_t user_id;
            ProtoPresence presence;
            bool is_online;
            bool is_deactivated;
            bool is_guest;
            bool is_remote;
            bool is_bot;
            uint64_t global_id;
            char name[PROTO_MAX_NAME_BYTES + 1];
            ProtoRole role;
        } user;
        struct {
            uint64_t channel_id;
            bool is_dm;
            ProtoChannelKind kind;
            char name[PROTO_MAX_NAME_BYTES + 1];
            uint64_t dm_user_ids[2];
            ProtoVisibility visibility;
            uint8_t flags;
            uint64_t creator_id;
            char topic[PROTO_MAX_TOPIC_BYTES + 1];
            char *description;
            uint64_t docs_rev;
            uint32_t member_epoch;
            uint64_t crypto_id;
            ProtoPostingPolicy posting_policy;
            uint8_t manager_count;
            uint64_t manager_ids[PROTO_MAX_CHANNEL_MANAGERS];
        } channel;
        struct {
            uint64_t channel_id;
            uint64_t user_id;
        } member;
        struct {
            uint64_t message_id;
            uint64_t channel_id;
            uint64_t author_id;
            int64_t sent_at_ms;
            char *text;
            size_t text_len;
            SlabRing *slab;
            uint32_t slab_offset;
            bool has_attachment;
            Attachment attachment;
        } message;
        struct {
            uint64_t channel_id;
            uint64_t up_to_id;
            uint64_t up_to_reaction_seq;
            bool has_more;
        } sync_done;
        struct {
            uint64_t emote_id;
            uint64_t creator_id;
            char name[PROTO_MAX_NAME_BYTES + 1];
            uint8_t sha256[ATTACH_SHA256_BYTES];
            uint64_t size;
            bool is_deleted;
        } emote;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            uint64_t user_id;
            uint64_t seq;
            char name[PROTO_MAX_NAME_BYTES + 1];
            bool is_active;
        } reaction;
        struct {
            uint64_t user_id;
            uint64_t revision;
            char display_name[PROFILE_MAX_DISPLAY_NAME_BYTES + 1];
            char status[PROFILE_MAX_STATUS_BYTES + 1];
            char bio[PROFILE_MAX_BIO_BYTES + 1];
            AvatarPair avatar;
            ProfileExtrasText extras;
        } profile;
        struct {
            ErrCode code;
            uint64_t channel_id;
        } server_error;
        struct {
            NetCommandType command;
            ErrCode reason;
            uint64_t client_nonce;
        } send_failed;
        struct {
            ErrCode reason;
            bool will_retry;
        } disconnected;
        struct {
            bool is_upload;
            uint8_t sha256[ATTACH_SHA256_BYTES];
            uint64_t done;
            uint64_t total;
        } progress;
        struct {
            uint8_t sha256[ATTACH_SHA256_BYTES];
            ErrCode reason;
        } transfer;
        struct {
            uint8_t sha256[ATTACH_SHA256_BYTES];
            uint8_t *bytes;
            uint64_t size;
        } blob;
        struct {
            uint64_t call_id;
            uint64_t channel_id;
            uint64_t caller_id;
            bool want_video;
            bool relay_only;
            uint8_t media_pubkey[PROTO_KEY_BYTES];
            uint8_t peer_ip[PROTO_IP_BYTES];
            uint16_t peer_udp_port;
            uint16_t relay_udp_port;
            uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
        } call_ring;
        struct {
            uint64_t call_id;
            uint64_t callee_id;
            bool want_video;
            bool relay_only;
            uint8_t media_pubkey[PROTO_KEY_BYTES];
            uint8_t peer_ip[PROTO_IP_BYTES];
            uint16_t peer_udp_port;
            uint16_t relay_udp_port;
            uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
        } call_answered;
        struct {
            uint64_t call_id;
            uint64_t by_user_id;
            ProtoCallEndReason reason;
        } call_ended;
        struct {
            uint64_t call_id;
            uint64_t user_id;
            bool is_muted;
            bool has_video;
            bool is_speaking;
        } call_state;
        struct {
            uint64_t channel_id;
            uint64_t client_nonce;
            uint64_t message_id;
            int64_t sent_at_ms;
        } message_ack;
        struct {
            uint64_t user_id;
            uint8_t ed25519_pk[PROTO_IDENTITY_BYTES];
            uint8_t x25519_pk[PROTO_KEY_BYTES];
            uint8_t signature[PROTO_SIGNATURE_BYTES];
        } identity_key;
        struct {
            uint64_t message_id;
            uint64_t channel_id;
            uint64_t author_id;
            int64_t sent_at_ms;
            ProtoMsgKind msg_kind;
            uint64_t parent_id;
            uint64_t target_message_id;
            bool broadcast_to_channel;
            bool has_blob;
            uint8_t blob_sha256[PROTO_SHA256_BYTES];
            uint64_t blob_size;
            uint8_t *ciphertext;
            size_t ciphertext_len;
        } e2ee_message;
        struct {
            uint64_t channel_id;
            uint64_t user_id;
            uint64_t by_user_id;
        } member_left;
        struct {
            uint64_t channel_id;
            uint64_t sender_id;
            uint32_t epoch;
            uint8_t *ciphertext;
            size_t ciphertext_len;
        } sender_key;
        struct {
            char name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];
            bool has_icon;
            uint8_t icon_sha256[PROTO_SHA256_BYTES];
            uint64_t icon_size;
            char server_version[PROTO_MAX_SERVER_VERSION_BYTES + 1];
            ProtoRegistration registration;
            uint32_t features;
            uint8_t profile_field_count;
            char profile_fields[PROFILE_MAX_CUSTOM_FIELDS][PROFILE_MAX_FIELD_LABEL_BYTES + 1];
            uint8_t compliance_flags;
            bool is_policy_verified;
            int64_t policy_issued_at_ms;
            ProtoEmojiPolicy emoji_policy;
            bool has_sso;
            char sso_authorize_url[PROTO_MAX_SSO_URL_BYTES + 1];
            char sso_token_url[PROTO_MAX_SSO_URL_BYTES + 1];
            char sso_client_id[PROTO_MAX_SSO_CLIENT_ID_BYTES + 1];
        } workspace_info;
        struct {
            uint64_t invite_id;
            uint64_t creator_id;
            int64_t created_at_ms;
            int64_t expires_at_ms;
            uint32_t max_uses;
            uint32_t uses_count;
            bool is_revoked;
            bool has_code;
            char code[PROTO_INVITE_CODE_CHARS + 1];
        } invite_link;
        struct {
            uint32_t count;
        } invite_list_done;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            uint64_t pinned_by;
            int64_t pinned_at_ms;
            bool is_pinned;
        } pin_update;
        struct {
            uint64_t channel_id;
            uint64_t user_id;
        } typing;
        struct {
            uint64_t channel_id;
            uint64_t user_id;
            uint64_t last_read_message_id;
            int64_t read_at_ms;
        } read_cursor;
        struct {
            uint64_t scheduled_id;
            uint64_t channel_id;
            int64_t deliver_at_ms;
            int64_t created_at_ms;
            ProtoScheduledStatus status;
        } scheduled_item;
        struct {
            uint32_t count;
        } scheduled_list_done;
        struct {
            uint64_t version;
            int64_t updated_at_ms;
            uint8_t *blob;
            size_t blob_len;
        } bookmark_sync;
        struct {
            uint64_t group_id;
            uint64_t creator_id;
            char name[PROTO_MAX_NAME_BYTES + 1];
            bool is_deleted;
            uint64_t *member_ids;
            size_t member_count;
        } user_group;
        struct {
            uint8_t token[PROTO_TOKEN_BYTES];
        } password_changed;
        struct {
            ProtoTotpState state;
            uint8_t secret[PROTO_TOTP_SECRET_BYTES];
            uint8_t recovery_count;
            char recovery_codes[PROTO_TOTP_RECOVERY_CODES][RESET_CODE_CHARS];
        } totp;
        struct {
            bool is_retry;
        } totp_challenge;
        struct {
            bool has_backup;
            int64_t updated_at_ms;
            uint8_t *blob;
            size_t blob_len;
        } key_backup;
        struct {
            uint64_t link_id;
            ProtoDeviceLinkStep step;
            uint8_t data[PROTO_MAX_DEVICE_LINK_BYTES];
            size_t data_len;
        } device_link;
        struct {
            uint64_t channel_id;
            char name[PROTO_MAX_NAME_BYTES + 1];
            char topic[PROTO_MAX_TOPIC_BYTES + 1];
            char *description;
            uint8_t flags;
            bool is_member;
            uint32_t member_count;
            uint64_t creator_id;
            int64_t created_at_ms;
        } channel_directory;
        struct {
            uint32_t count;
        } channel_list_done;
        struct {
            uint64_t channel_id;
            uint64_t by_user_id;
        } channel_removed;
        struct {
            uint64_t channel_id;
            uint64_t doc_id;
            ProtoDocKind doc_kind;
            uint64_t client_nonce;
            uint64_t recipient_id;
            uint32_t key_id;
            uint8_t *ciphertext;
            size_t ciphertext_len;
            uint64_t seq;
            uint64_t author_id;
            int64_t sent_at_ms;
            uint32_t member_epoch;
        } doc_op;
        struct {
            uint64_t channel_id;
            uint64_t up_to_seq;
            bool has_more;
        } doc_sync_done;
        struct {
            uint64_t version;
            int64_t updated_at_ms;
            uint8_t *blob;
            size_t blob_len;
        } sidebar_sync;
        struct {
            uint64_t next_channel_id;
            uint64_t next_after_id;
            bool has_more;
            uint32_t channels_done;
            uint32_t total_channels;
        } backfill_done;
        struct {
            uint64_t used_bytes;
            uint64_t limit_bytes;
        } blob_quota;
        struct {
            uint64_t huddle_id;
            uint64_t channel_id;
            uint64_t thread_id;
            uint16_t relay_udp_port;
            uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
            uint8_t count;
            ProtoHuddleMember members[PROTO_HUDDLE_MAX_PARTICIPANTS];
        } huddle_participants;
        struct {
            uint64_t huddle_id;
            uint64_t user_id;
            uint64_t thread_id;
            uint8_t state_flags;
        } huddle_state;
        struct {
            uint64_t huddle_id;
            uint64_t sender_id;
            uint32_t epoch;
            uint8_t sealed_key[PROTO_HUDDLE_SEALED_KEY_BYTES];
        } huddle_key;
        struct {
            uint8_t op;
            ErrCode error;
            uint64_t target_id;
            uint64_t value;
            char text[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
        } admin_result;
        struct {
            uint64_t user_id;
            ProtoRole role;
            uint8_t flags;
            uint32_t session_count;
            uint64_t stored_bytes;
            uint64_t quota_bytes;
            int64_t created_at_ms;
            char name[PROTO_MAX_NAME_BYTES + 1];
        } admin_user;
        struct {
            uint64_t entry_id;
            int64_t at_ms;
            uint64_t actor_id;
            uint16_t action;
            uint8_t target_kind;
            uint64_t target_id;
            char detail[PROTO_MAX_AUDIT_DETAIL_BYTES + 1];
            uint8_t hash[PROTO_AUDIT_HASH_BYTES];
        } admin_audit;
        struct {
            uint64_t report_id;
            uint64_t channel_id;
            uint64_t message_id;
            uint64_t reporter_id;
            uint64_t author_id;
            ProtoReportReason reason;
            ProtoReportStatus status;
            int64_t created_at_ms;
            char note[PROTO_MAX_REPORT_NOTE_BYTES + 1];
            uint8_t *sealed;
            size_t sealed_len;
        } admin_report;
        struct {
            uint64_t db_bytes;
            uint64_t segment_bytes;
            uint64_t segment_records;
            uint64_t blob_bytes;
            uint32_t blob_files;
            uint32_t user_count;
            uint32_t channel_count;
            uint64_t default_quota_bytes;
            uint32_t retention_days;
            uint32_t retention_rules;
            ProtoEmojiPolicy emoji_policy;
            uint32_t open_reports;
            int64_t last_gc_at_ms;
            uint64_t last_gc_bytes;
            bool has_health;
            uint8_t health_flags;
            uint32_t users_online;
            uint32_t connections_active;
            uint32_t huddles_active;
            uint64_t uptime_seconds;
            uint64_t resident_memory_bytes;
            uint64_t sqlite_wal_bytes;
            uint64_t last_backup_unix;
            uint64_t tls_cert_expiry_unix;
            uint8_t fed_peer_count;
            struct {
                bool is_up;
                char label[PROTO_MAX_PEER_LABEL_BYTES + 1];
            } fed_peers[PROTO_MAX_FED_PEERS];
        } admin_stats;
        struct {
            uint8_t op;
            uint32_t count;
            bool has_more;
            uint64_t next_cursor;
        } admin_list_done;
        struct {
            ProtoModerationKind kind;
            uint64_t channel_id;
            uint64_t message_id;
            uint64_t by_user_id;
            char note[PROTO_MAX_REPORT_NOTE_BYTES + 1];
        } moderation;
        struct {
            uint64_t command_id;
            uint64_t bot_id;
            bool is_deleted;
            char name[PROTO_MAX_NAME_BYTES + 1];
            char usage[PROTO_MAX_COMMAND_USAGE_BYTES + 1];
            char description[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
        } command;
        struct {
            uint64_t channel_id;
            uint64_t bot_id;
            int64_t sent_at_ms;
            char *text;
            size_t text_len;
        } ephemeral;
        struct {
            ProtoBotEventKind kind;
            uint64_t interaction_id;
            uint64_t user_id;
            uint64_t channel_id;
            uint64_t message_id;
            int64_t issued_at_ms;
            char name[PROTO_MAX_NAME_BYTES + 1];
            char user_name[PROTO_MAX_NAME_BYTES + 1];
            char *value;
            size_t value_len;
            uint8_t signature[PROTO_BOT_SIGNATURE_BYTES];
        } bot_event;
        struct {
            uint64_t user_id;
            uint32_t scopes;
            bool is_online;
            bool is_revoked;
            uint32_t channel_count;
            uint32_t command_count;
            int64_t created_at_ms;
            char name[PROTO_MAX_NAME_BYTES + 1];
        } admin_bot;
        struct {
            uint64_t webhook_id;
            uint64_t bot_id;
            uint64_t channel_id;
            int64_t created_at_ms;
            int64_t last_used_ms;
            uint32_t delivered;
            uint32_t failed;
            char label[PROTO_MAX_NAME_BYTES + 1];
        } admin_webhook;
        struct {
            int64_t at_ms;
            ProtoDeliveryKind kind;
            uint64_t bot_id;
            uint64_t channel_id;
            char detail[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
        } admin_delivery;
    } data;
} NetEvent;

typedef void (*NetWakeFn)(void *userdata);

typedef struct Transport Transport;

ErrCode transport_start(const NetCredentials *credentials, NetWakeFn wake_fn, void *wake_userdata,
                        Transport **out_transport);
void net_credentials_wipe(NetCredentials *credentials);
void net_credentials_set_sso_probe(NetCredentials *credentials);
bool net_credentials_are_sso_probe(const NetCredentials *credentials);
void transport_stop(Transport **transport);

ErrCode transport_send(Transport *transport, NetCommand *cmd);
bool transport_poll_event(Transport *transport, NetEvent *out_event);

ErrCode net_command_make_send_text(uint64_t channel_id, StrSlice text, NetCommand *out_cmd);
ErrCode net_command_make_send_text_nonce(uint64_t channel_id, uint64_t client_nonce, StrSlice text,
                                         NetCommand *out_cmd);
ErrCode net_command_make_upload(uint64_t channel_id, const Attachment *attachment, uint8_t **bytes,
                                NetCommand *out_cmd);
ErrCode net_command_make_e2ee_upload(uint64_t channel_id,
                                     const uint8_t cipher_sha256[ATTACH_SHA256_BYTES],
                                     uint64_t cipher_size, ByteSlice envelope, uint8_t **bytes,
                                     NetCommand *out_cmd);
ErrCode net_command_make_e2ee_upload_ex(uint64_t channel_id, uint64_t parent_id,
                                        bool broadcast_to_channel,
                                        const uint8_t cipher_sha256[ATTACH_SHA256_BYTES],
                                        uint64_t cipher_size, ByteSlice envelope, uint8_t **bytes,
                                        NetCommand *out_cmd);
ErrCode net_command_make_send_e2ee(uint64_t channel_id, uint64_t client_nonce, ByteSlice ciphertext,
                                   NetCommand *out_cmd);
ErrCode net_command_make_send_e2ee_ex(uint64_t channel_id, uint64_t client_nonce,
                                      ProtoMsgKind msg_kind, uint64_t parent_id,
                                      uint64_t target_message_id, bool broadcast_to_channel,
                                      ByteSlice ciphertext, NetCommand *out_cmd);
ErrCode net_command_make_send_sender_key(uint64_t channel_id, uint64_t recipient_id, uint32_t epoch,
                                         ByteSlice ciphertext, NetCommand *out_cmd);
ErrCode net_command_make_emote_upload(StrSlice name, const Attachment *attachment, uint8_t **bytes,
                                      NetCommand *out_cmd);
ErrCode net_command_make_avatar_upload(const Attachment *attachment, uint8_t **bytes, NetCommand *out_cmd);
ErrCode net_command_make_set_profile(StrSlice display_name, StrSlice status, StrSlice bio, NetCommand *out_cmd);
ErrCode net_command_make_scheduled_create(uint64_t channel_id, int64_t deliver_at_ms, uint64_t parent_id,
                                          bool broadcast_to_channel, ByteSlice ciphertext,
                                          NetCommand *out_cmd);
ErrCode net_command_make_bookmark_sync(uint64_t version, ByteSlice blob, NetCommand *out_cmd);
ErrCode net_command_make_set_profile_ex(StrSlice display_name, StrSlice status, StrSlice bio,
                                        const ProfileExtras *extras, NetCommand *out_cmd);
ErrCode net_command_make_user_group_set(uint64_t group_id, bool is_delete, StrSlice name,
                                        const uint64_t *member_ids, size_t member_count, NetCommand *out_cmd);
ErrCode net_command_make_change_password(StrSlice old_password, StrSlice new_password, NetCommand *out_cmd);
ErrCode net_command_make_delete_account(StrSlice password, NetCommand *out_cmd);
ErrCode net_command_make_totp(ProtoTotpAction action, StrSlice password, uint32_t code, NetCommand *out_cmd);
ErrCode net_command_make_totp_verify(uint32_t code, StrSlice recovery_code, NetCommand *out_cmd);
ErrCode net_command_make_key_backup(ProtoKeyBackupOp op, ByteSlice blob, NetCommand *out_cmd);
ErrCode net_command_make_device_link(uint64_t link_id, ProtoDeviceLinkStep step, ByteSlice data,
                                     NetCommand *out_cmd);
ErrCode net_command_make_channel_update(uint64_t channel_id, ProtoChannelUpdateOp op, StrSlice text,
                                        ProtoVisibility visibility, NetCommand *out_cmd);
ErrCode net_command_make_open_group_dm(const uint64_t *member_ids, size_t count, NetCommand *out_cmd);
ErrCode net_command_make_guest_invite(uint64_t expires_in_ms, uint32_t max_uses, ProtoGuestKind kind,
                                      const uint64_t *channel_ids, size_t count, NetCommand *out_cmd);
ErrCode net_command_make_sidebar_sync(uint64_t version, ByteSlice blob, NetCommand *out_cmd);
ErrCode net_command_make_doc_op(uint64_t channel_id, uint64_t doc_id, ProtoDocKind kind, uint64_t client_nonce,
                                uint64_t recipient_id, uint32_t key_id, ByteSlice ciphertext, NetCommand *out_cmd);
ErrCode net_command_make_admin(ProtoAdminOp op, uint64_t target_id, uint64_t target2_id, uint32_t value,
                               StrSlice text, NetCommand *out_cmd);
ErrCode net_command_make_report(uint64_t channel_id, uint64_t message_id, ProtoReportReason reason, StrSlice note,
                                ByteSlice sealed, NetCommand *out_cmd);
ErrCode net_command_make_command_register(StrSlice name, StrSlice usage, StrSlice description, bool is_delete,
                                          NetCommand *out_cmd);
ErrCode net_command_make_command_invoke(uint64_t channel_id, StrSlice name, StrSlice args, NetCommand *out_cmd);
ErrCode net_command_make_card_action(uint64_t channel_id, uint64_t message_id, uint8_t action_index,
                                     uint8_t option_index, NetCommand *out_cmd);
ErrCode net_command_make_bot_respond(uint64_t interaction_id, bool is_public, StrSlice text, NetCommand *out_cmd);
void net_command_release(NetCommand *cmd);
void net_event_release(NetEvent *evt);

#endif
