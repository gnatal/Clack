#ifndef CLACK_NET_PROTOCOL_H
#define CLACK_NET_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/endian.h"
#include "core/err.h"
#include "core/profile.h"
#include "core/ringbuf.h"
#include "core/str.h"

#define PROTO_VERSION              21u
#define PROTO_MAX_COMMAND_USAGE_BYTES 80u
#define PROTO_MAX_COMMAND_ARGS_BYTES  1024u
#define PROTO_BOT_SIGNATURE_BYTES     32u
#define PROTO_BOT_EVENT_SIGNED_MAX_BYTES 1280u
#define PROTO_MAX_CHANNEL_MANAGERS    16u
#define PROTO_MAX_ADMIN_TEXT_BYTES    128u
#define PROTO_MAX_REPORT_NOTE_BYTES   250u
#define PROTO_MAX_REPORT_SEALED_BYTES 16384u
#define PROTO_MAX_AUDIT_DETAIL_BYTES  200u
#define PROTO_AUDIT_HASH_BYTES        32u
#define PROTO_MAX_ID_TOKEN_BYTES      4096u
#define PROTO_MAX_SSO_NONCE_BYTES     64u
#define PROTO_MAX_SSO_URL_BYTES       200u
#define PROTO_MAX_SSO_CLIENT_ID_BYTES 128u
#define PROTO_POLICY_DOMAIN           "clack-workspace-policy-v1"
#define PROTO_POLICY_DOMAIN_BYTES     25u
#define PROTO_POLICY_SIGNED_MAX_BYTES (PROTO_POLICY_DOMAIN_BYTES + 32u + 1u + PROTO_MAX_WORKSPACE_NAME_BYTES + 1u + 8u)
#define PROTO_HUDDLE_MAX_PARTICIPANTS 16u
#define PROTO_HUDDLE_SEALED_KEY_BYTES 92u
#define PROTO_BACKFILL_MAX_MESSAGES 200u
#define PROTO_RELAY_TOKEN_BYTES    16u
#define PROTO_IP_BYTES             16u
#define PROTO_FRAME_HEADER_BYTES   24u
#define PROTO_MAX_E2EE_BYTES       16384u
#define PROTO_MAX_SENDER_KEY_BYTES 512u
#define CLACK_MAX_FRAME_SIZE       65536u
#define PROTO_OP_HELLO             0x00u
#define PROTO_OP_STREAM_HEADER     0xFEu

typedef enum {
    PROTO_FLAG_NONE       = 0x00u,
    PROTO_FLAG_E2EE       = 0x01u,
    PROTO_FLAG_COMPRESSED = 0x02u,
    PROTO_FLAG_EPHEMERAL  = 0x04u,
    PROTO_FLAG_KNOWN_MASK = 0x07u,
} ProtoFrameFlags;

typedef struct {
    uint32_t payload_len;
    uint8_t opcode;
    uint8_t flags;
    uint16_t reserved;
    uint64_t channel_id;
    uint64_t message_id;
} ProtoFrameHeader;
#define PROTO_MAX_TEXT_BYTES       8192u
#define PROTO_MAX_WORKSPACE_NAME_BYTES 64u
#define PROTO_MAX_SERVER_VERSION_BYTES 32u
#define PROTO_INVITE_CODE_CHARS    RESET_CODE_CHARS
#define PROTO_MAX_INVITE_USES      100000u
#define PROTO_MAX_INVITE_TTL_MS    (366ull * 24ull * 60ull * 60ull * 1000ull)
#define PROTO_MAX_SCHEDULED_AHEAD_MS  (366ll * 24ll * 60ll * 60ll * 1000ll)
#define PROTO_MAX_BOOKMARK_BLOB_BYTES 32000u
#define PROTO_MAX_GROUP_MEMBERS       256u
#define PROTO_TOTP_SECRET_BYTES       20u
#define PROTO_TOTP_RECOVERY_CODES     8u
#define PROTO_TOTP_MAX_CODE           99999999u
#define PROTO_MAX_KEY_BACKUP_BYTES    1024u
#define PROTO_MAX_DEVICE_LINK_BYTES   512u
#define PROTO_DEVICE_LINK_KEY_BYTES   32u
#define PROTO_MAX_TOPIC_BYTES         250u
#define PROTO_MAX_DESCRIPTION_BYTES   500u
#define PROTO_MIN_GROUP_DM_OTHERS     2u
#define PROTO_MAX_GROUP_DM_OTHERS     8u
#define PROTO_MAX_GUEST_CHANNELS      16u
#define PROTO_MAX_SIDEBAR_BLOB_BYTES  16000u
#define PROTO_MAX_FED_BYTES           20000u
#define PROTO_MAX_DOC_OP_BYTES        16384u
#define PROTO_MAX_PEER_LABEL_BYTES    15u
#define PROTO_MAX_NAME_BYTES       32u
#define PROTO_KEY_BYTES            32u
#define PROTO_TOKEN_BYTES          73u
#define PROTO_LEGACY_TOKEN_BYTES   32u
#define PROTO_IDENTITY_BYTES       32u
#define PROTO_SIGNATURE_BYTES      64u
#define PROTO_HELLO_BYTES          (4u + 1u + PROTO_KEY_BYTES)
#define PROTO_HUB_HELLO_BYTES      (PROTO_HELLO_BYTES + PROTO_IDENTITY_BYTES + PROTO_SIGNATURE_BYTES)
#define PROTO_SHA256_BYTES         ATTACH_SHA256_BYTES
#define PROTO_BLOB_CHUNK_BYTES     32768u
#define PROTO_MAX_BLOB_DATA_BYTES  (1u + PROTO_SHA256_BYTES + 8u + 8u + 2u + PROTO_BLOB_CHUNK_BYTES)
#define PROTO_MAX_PACKET_BYTES     PROTO_MAX_BLOB_DATA_BYTES

typedef enum {
    PROTO_DIR_TO_SERVER,
    PROTO_DIR_TO_CLIENT,
} ProtoDirection;

typedef enum {
    PACKET_AUTH            = 0x01,
    PACKET_CREATE_CHANNEL  = 0x02,
    PACKET_INVITE          = 0x03,
    PACKET_SEND_TEXT       = 0x04,
    PACKET_SYNC            = 0x05,
    PACKET_SEND_ATTACHMENT = 0x06,
    PACKET_BLOB_PUT        = 0x07,
    PACKET_BLOB_CHUNK      = 0x08,
    PACKET_BLOB_GET        = 0x09,
    PACKET_REACT           = 0x0A,
    PACKET_EMOTE_ADD       = 0x0B,
    PACKET_SET_PROFILE     = 0x0C,
    PACKET_SET_AVATAR      = 0x0D,
    PACKET_SIGN_OUT        = 0x0E,
    PACKET_OPEN_DM         = 0x0F,
    PACKET_CALL_START      = 0x10,
    PACKET_CALL_ACCEPT     = 0x11,
    PACKET_CALL_HANGUP     = 0x12,
    PACKET_CALL_MEDIA_STATE = 0x13,
    PACKET_PUBLISH_IDENTITY = 0x14,
    PACKET_SEND_E2EE        = 0x15,
    PACKET_LEAVE_CHANNEL    = 0x16,
    PACKET_KICK             = 0x17,
    PACKET_SEND_SENDER_KEY  = 0x18,
    PACKET_INVITE_LINK_CREATE = 0x19,
    PACKET_INVITE_LINK_REVOKE = 0x1A,
    PACKET_INVITE_LINK_LIST   = 0x1B,
    PACKET_PIN_SET            = 0x1C,
    PACKET_TYPING             = 0x1D,
    PACKET_READ_CURSOR        = 0x1E,
    PACKET_SCHEDULED_CREATE   = 0x1F,
    PACKET_SCHEDULED_CANCEL   = 0x20,
    PACKET_SCHEDULED_LIST     = 0x21,
    PACKET_BOOKMARK_SYNC      = 0x22,
    PACKET_SET_PRESENCE       = 0x23,
    PACKET_USER_GROUP_SET     = 0x24,
    PACKET_CHANGE_PASSWORD    = 0x25,
    PACKET_DELETE_ACCOUNT     = 0x26,
    PACKET_TOTP               = 0x27,
    PACKET_TOTP_VERIFY        = 0x28,
    PACKET_KEY_BACKUP         = 0x29,
    PACKET_DEVICE_LINK        = 0x2A,
    PACKET_CHANNEL_LIST_PUBLIC = 0x2B,
    PACKET_CHANNEL_JOIN        = 0x2C,
    PACKET_CHANNEL_UPDATE      = 0x2D,
    PACKET_OPEN_GROUP_DM       = 0x2E,
    PACKET_CONVERT_GROUP_DM    = 0x2F,
    PACKET_GUEST_INVITE_CREATE = 0x30,
    PACKET_DOC_SYNC            = 0x31,
    PACKET_SIDEBAR_SYNC        = 0x32,
    PACKET_DOC_OP              = 0x33,
    PACKET_FED                 = 0x34,
    PACKET_BACKFILL_ALL        = 0x35,
    PACKET_HUDDLE_START        = 0x36,
    PACKET_HUDDLE_JOIN         = 0x37,
    PACKET_HUDDLE_LEAVE        = 0x38,
    PACKET_HUDDLE_STATE        = 0x39,
    PACKET_HUDDLE_KEY          = 0x3A,
    PACKET_ADMIN               = 0x3B,
    PACKET_REPORT_MESSAGE      = 0x3C,
    PACKET_COMMAND_REGISTER    = 0x3D,
    PACKET_COMMAND_INVOKE      = 0x3E,
    PACKET_CARD_ACTION         = 0x3F,
    PACKET_BOT_RESPOND         = 0x40,
    PACKET_WELCOME         = 0x41,
    PACKET_USER            = 0x42,
    PACKET_CHANNEL         = 0x43,
    PACKET_MEMBER          = 0x44,
    PACKET_MESSAGE         = 0x45,
    PACKET_SYNC_DONE       = 0x46,
    PACKET_ERROR           = 0x47,
    PACKET_BLOB_PUT_READY  = 0x48,
    PACKET_BLOB_PUT_DONE   = 0x49,
    PACKET_BLOB_DATA       = 0x4A,
    PACKET_BLOB_ERROR      = 0x4B,
    PACKET_EMOTE           = 0x4C,
    PACKET_REACTION        = 0x4D,
    PACKET_PROFILE         = 0x4E,
    PACKET_CALL_RING       = 0x4F,
    PACKET_CALL_ANSWERED   = 0x50,
    PACKET_CALL_ENDED      = 0x51,
    PACKET_CALL_STATE      = 0x52,
    PACKET_MESSAGE_ACK     = 0x53,
    PACKET_IDENTITY_KEY    = 0x54,
    PACKET_E2EE_MESSAGE    = 0x55,
    PACKET_MEMBER_LEFT     = 0x56,
    PACKET_SENDER_KEY      = 0x57,
    PACKET_WORKSPACE_INFO  = 0x58,
    PACKET_INVITE_LINK     = 0x59,
    PACKET_INVITE_LINK_LIST_DONE = 0x5A,
    PACKET_PIN_UPDATE      = 0x5B,
    PACKET_SCHEDULED_ITEM  = 0x5C,
    PACKET_SCHEDULED_LIST_DONE = 0x5D,
    PACKET_USER_GROUP      = 0x5E,
    PACKET_CHANNEL_DIRECTORY = 0x5F,
    PACKET_CHANNEL_LIST_DONE = 0x60,
    PACKET_CHANNEL_REMOVED   = 0x61,
    PACKET_DOC_SYNC_DONE     = 0x62,
    PACKET_BACKFILL_DONE     = 0x63,
    PACKET_HUDDLE_PARTICIPANTS = 0x64,
    PACKET_ADMIN_RESULT    = 0x65,
    PACKET_ADMIN_USER      = 0x66,
    PACKET_ADMIN_AUDIT     = 0x67,
    PACKET_ADMIN_REPORT    = 0x68,
    PACKET_ADMIN_STATS     = 0x69,
    PACKET_ADMIN_LIST_DONE = 0x6A,
    PACKET_MODERATION      = 0x6B,
    PACKET_COMMAND         = 0x6C,
    PACKET_EPHEMERAL       = 0x6D,
    PACKET_BOT_EVENT       = 0x6E,
    PACKET_ADMIN_BOT       = 0x6F,
    PACKET_ADMIN_WEBHOOK   = 0x70,
    PACKET_ADMIN_DELIVERY  = 0x71,
} PacketType;

typedef enum {
    PROTO_ROLE_MEMBER       = 0,
    PROTO_ROLE_ADMIN        = 1,
    PROTO_ROLE_OWNER        = 2,
    PROTO_ROLE_MULTI_GUEST  = 3,
    PROTO_ROLE_SINGLE_GUEST = 4,
} ProtoRole;

typedef enum {
    PROTO_POST_EVERYONE             = 0,
    PROTO_POST_MANAGERS             = 1,
    PROTO_POST_MANAGERS_THREADS_OPEN = 2,
} ProtoPostingPolicy;

typedef enum {
    PROTO_EMOJI_POLICY_EVERYONE = 0,
    PROTO_EMOJI_POLICY_ADMINS   = 1,
} ProtoEmojiPolicy;

typedef enum {
    PROTO_COMPLIANCE_LEGAL_HOLD = 0x01u,
    PROTO_COMPLIANCE_EKM        = 0x02u,
    PROTO_COMPLIANCE_MASK       = 0x03u,
} ProtoComplianceFlags;

#define PROTO_MAX_RETENTION_DAYS     36500u
#define PROTO_RETENTION_KEEP_FOREVER 0xFFFFFFFFu

typedef enum {
    PROTO_ADMIN_LIST_USERS        = 1,
    PROTO_ADMIN_SET_ROLE          = 2,
    PROTO_ADMIN_DEACTIVATE        = 3,
    PROTO_ADMIN_REACTIVATE        = 4,
    PROTO_ADMIN_RESET_CODE        = 5,
    PROTO_ADMIN_REVOKE_SESSIONS   = 6,
    PROTO_ADMIN_CHANNEL_POSTING   = 7,
    PROTO_ADMIN_CHANNEL_MANAGER   = 8,
    PROTO_ADMIN_CHANNEL_ARCHIVE   = 9,
    PROTO_ADMIN_CHANNEL_DELETE    = 10,
    PROTO_ADMIN_LIST_CHANNELS     = 11,
    PROTO_ADMIN_EMOTE_DELETE      = 12,
    PROTO_ADMIN_EMOTE_RENAME      = 13,
    PROTO_ADMIN_SET_EMOJI_POLICY  = 14,
    PROTO_ADMIN_SET_RETENTION     = 15,
    PROTO_ADMIN_AUDIT_QUERY       = 16,
    PROTO_ADMIN_REPORT_LIST       = 17,
    PROTO_ADMIN_REPORT_RESOLVE    = 18,
    PROTO_ADMIN_STORAGE_STATS     = 19,
    PROTO_ADMIN_RUN_RETENTION     = 20,
    PROTO_ADMIN_EXPORT            = 21,
    PROTO_ADMIN_SET_QUOTA         = 22,
    PROTO_ADMIN_BARRIER_SET       = 23,
    PROTO_ADMIN_LIST_BARRIERS     = 24,
    PROTO_ADMIN_BOT_CREATE        = 25,
    PROTO_ADMIN_BOT_LIST          = 26,
    PROTO_ADMIN_BOT_SCOPES        = 27,
    PROTO_ADMIN_BOT_ROTATE        = 28,
    PROTO_ADMIN_BOT_REVOKE        = 29,
    PROTO_ADMIN_BOT_CHANNEL       = 30,
    PROTO_ADMIN_WEBHOOK_CREATE    = 31,
    PROTO_ADMIN_WEBHOOK_LIST      = 32,
    PROTO_ADMIN_WEBHOOK_REVOKE    = 33,
    PROTO_ADMIN_DELIVERY_LIST     = 34,
    PROTO_ADMIN_OP_MAX            = 34,
} ProtoAdminOp;

typedef enum {
    PROTO_SCOPE_MESSAGES_WRITE  = 0x01u,
    PROTO_SCOPE_MESSAGES_READ   = 0x02u,
    PROTO_SCOPE_REACTIONS_WRITE = 0x04u,
    PROTO_SCOPE_FILES_UPLOAD    = 0x08u,
    PROTO_SCOPE_COMMANDS_HANDLE = 0x10u,
    PROTO_SCOPE_MASK            = 0x1Fu,
} ProtoBotScope;

typedef enum {
    PROTO_BOT_EVENT_COMMAND = 1,
    PROTO_BOT_EVENT_ACTION  = 2,
} ProtoBotEventKind;

typedef enum {
    PROTO_DELIVERY_WEBHOOK  = 1,
    PROTO_DELIVERY_COMMAND  = 2,
    PROTO_DELIVERY_ACTION   = 3,
    PROTO_DELIVERY_RESPONSE = 4,
} ProtoDeliveryKind;

typedef enum {
    PROTO_ADMIN_USER_DEACTIVATED = 0x01u,
    PROTO_ADMIN_USER_BANNED      = 0x02u,
    PROTO_ADMIN_USER_TOTP        = 0x04u,
    PROTO_ADMIN_USER_REMOTE      = 0x08u,
    PROTO_ADMIN_USER_SSO         = 0x10u,
    PROTO_ADMIN_USER_FLAGS_MASK  = 0x1Fu,
} ProtoAdminUserFlags;

#define PROTO_MAX_FED_PEERS 4u

typedef enum {
    PROTO_HEALTH_DB_OK      = 0x01u,
    PROTO_HEALTH_SEGLOG_OK  = 0x02u,
    PROTO_HEALTH_TLS_ON     = 0x04u,
    PROTO_HEALTH_FLAGS_MASK = 0x07u,
} ProtoHealthFlags;

typedef struct {
    bool is_up;
    StrSlice label;
} ProtoFedPeerHealth;

typedef enum {
    PROTO_REPORT_SPAM       = 1,
    PROTO_REPORT_HARASSMENT = 2,
    PROTO_REPORT_ILLEGAL    = 3,
    PROTO_REPORT_OTHER      = 4,
} ProtoReportReason;

typedef enum {
    PROTO_REPORT_OPEN      = 0,
    PROTO_REPORT_RESOLVED  = 1,
} ProtoReportStatus;

typedef enum {
    PROTO_REPORT_DISMISS        = 1,
    PROTO_REPORT_DELETE_MESSAGE = 2,
    PROTO_REPORT_WARN           = 3,
    PROTO_REPORT_KICK           = 4,
    PROTO_REPORT_BAN            = 5,
} ProtoReportAction;

typedef enum {
    PROTO_MODERATION_MESSAGE_REMOVED = 1,
    PROTO_MODERATION_WARNING         = 2,
} ProtoModerationKind;

typedef enum {
    PROTO_HUDDLE_MUTED      = 0x01u,
    PROTO_HUDDLE_VIDEO      = 0x02u,
    PROTO_HUDDLE_SPEAKING   = 0x04u,
    PROTO_HUDDLE_SCREEN     = 0x08u,
    PROTO_HUDDLE_RECORDING  = 0x10u,
    PROTO_HUDDLE_FLAGS_MASK = 0x1Fu,
} ProtoHuddleStateFlags;

typedef struct {
    uint64_t user_id;
    uint8_t state_flags;
    uint8_t media_pubkey[PROTO_KEY_BYTES];
} ProtoHuddleMember;

typedef enum {
    PROTO_PRESENCE_OFFLINE = 0,
    PROTO_PRESENCE_ONLINE  = 1,
    PROTO_PRESENCE_AWAY    = 2,
    PROTO_PRESENCE_DND     = 3,
} ProtoPresence;

typedef enum {
    PROTO_USER_DEACTIVATED = 0x01u,
    PROTO_USER_GUEST       = 0x02u,
    PROTO_USER_REMOTE      = 0x04u,
    PROTO_USER_BOT         = 0x08u,
} ProtoUserFlags;

typedef enum {
    PROTO_ACCOUNT_HAS_IDENTITY   = 0x01u,
    PROTO_ACCOUNT_TOTP_ENABLED   = 0x02u,
    PROTO_ACCOUNT_HAS_KEY_BACKUP = 0x04u,
    PROTO_ACCOUNT_GUEST          = 0x08u,
} ProtoAccountFlags;

typedef enum {
    PROTO_TOTP_BEGIN   = 0,
    PROTO_TOTP_CONFIRM = 1,
    PROTO_TOTP_DISABLE = 2,
} ProtoTotpAction;

typedef enum {
    PROTO_TOTP_STATE_PENDING  = 0,
    PROTO_TOTP_STATE_ENABLED  = 1,
    PROTO_TOTP_STATE_DISABLED = 2,
} ProtoTotpState;

typedef enum {
    PROTO_KEY_BACKUP_PUT    = 0,
    PROTO_KEY_BACKUP_GET    = 1,
    PROTO_KEY_BACKUP_DELETE = 2,
} ProtoKeyBackupOp;

typedef enum {
    PROTO_LINK_REQUEST = 1,
    PROTO_LINK_OFFER   = 2,
    PROTO_LINK_REVEAL  = 3,
    PROTO_LINK_PAYLOAD = 4,
    PROTO_LINK_CANCEL  = 5,
} ProtoDeviceLinkStep;

typedef enum {
    PROTO_SCHED_PENDING   = 0,
    PROTO_SCHED_DELIVERED = 1,
    PROTO_SCHED_CANCELLED = 2,
} ProtoScheduledStatus;

typedef enum {
    PROTO_REGISTRATION_OPEN        = 0,
    PROTO_REGISTRATION_INVITE_ONLY = 1,
    PROTO_REGISTRATION_CLOSED      = 2,
} ProtoRegistration;

typedef enum {
    PROTO_FEATURE_E2EE    = 0x01u,
    PROTO_FEATURE_CALLS   = 0x02u,
    PROTO_FEATURE_TLS     = 0x04u,
    PROTO_FEATURE_INVITES = 0x08u,
    PROTO_FEATURE_TOTP    = 0x10u,
    PROTO_FEATURE_FEDERATION = 0x20u,
    PROTO_FEATURE_ADMIN      = 0x40u,
    PROTO_FEATURE_SSO        = 0x80u,
    PROTO_FEATURE_PASSWORDS_OFF = 0x100u,
} ProtoFeature;

typedef enum {
    PROTO_CALL_END_NORMAL   = 0,
    PROTO_CALL_END_DECLINED = 1,
    PROTO_CALL_END_BUSY     = 2,
    PROTO_CALL_END_TIMEOUT  = 3,
    PROTO_CALL_END_DROPPED  = 4,
} ProtoCallEndReason;

typedef enum {
    PROTO_CHANNEL_NAMED    = 0,
    PROTO_CHANNEL_DM       = 1,
    PROTO_CHANNEL_GROUP_DM = 2,
} ProtoChannelKind;

typedef enum {
    PROTO_VISIBILITY_PUBLIC  = 0,
    PROTO_VISIBILITY_PRIVATE = 1,
} ProtoVisibility;

typedef enum {
    PROTO_CHANNEL_ARCHIVED   = 0x01u,
    PROTO_CHANNEL_SHARED     = 0x02u,
    PROTO_CHANNEL_FLAGS_MASK = 0x03u,
} ProtoChannelFlags;

typedef enum {
    PROTO_CHUPD_RENAME      = 1,
    PROTO_CHUPD_TOPIC       = 2,
    PROTO_CHUPD_DESCRIPTION = 3,
    PROTO_CHUPD_VISIBILITY  = 4,
    PROTO_CHUPD_ARCHIVE     = 5,
    PROTO_CHUPD_UNARCHIVE   = 6,
    PROTO_CHUPD_DELETE      = 7,
} ProtoChannelUpdateOp;

typedef enum {
    PROTO_GUEST_NONE   = 0,
    PROTO_GUEST_SINGLE = 1,
    PROTO_GUEST_MULTI  = 2,
} ProtoGuestKind;

typedef enum {
    PROTO_DOC_KEYS      = 0,
    PROTO_DOC_CANVAS    = 1,
    PROTO_DOC_LIST      = 2,
    PROTO_DOC_BOOKMARKS = 3,
} ProtoDocKind;

typedef enum {
    PROTO_MSG_POST   = 0,
    PROTO_MSG_EDIT   = 1,
    PROTO_MSG_DELETE = 2,
} ProtoMsgKind;

typedef enum {
    PROTO_AUTH_CHAT = 0,
    PROTO_AUTH_DATA = 1,
} ProtoAuthPurpose;

typedef enum {
    PROTO_AUTH_TOKEN    = 0,
    PROTO_AUTH_LOGIN    = 1,
    PROTO_AUTH_REGISTER = 2,
    PROTO_AUTH_RESET    = 3,
    PROTO_AUTH_SSO      = 4,
} ProtoAuthMethod;

typedef enum {
    PROTO_ERR_NAME_TAKEN     = 1,
    PROTO_ERR_AUTH_FAILED    = 2,
    PROTO_ERR_FORBIDDEN      = 3,
    PROTO_ERR_NO_SUCH_USER   = 4,
    PROTO_ERR_CHANNEL_EXISTS = 5,
    PROTO_ERR_RATE_LIMITED   = 6,
    PROTO_ERR_LIMIT_REACHED  = 7,
    PROTO_ERR_BLOB_INVALID   = 8,
    PROTO_ERR_TOO_LARGE      = 9,
    PROTO_ERR_BUSY           = 10,
    PROTO_ERR_NO_SUCH_BLOB   = 11,
    PROTO_ERR_UNKNOWN_EMOJI  = 12,
    PROTO_ERR_EMOTE_EXISTS   = 13,
    PROTO_ERR_SESSION_EXPIRED = 14,
    PROTO_ERR_BAD_IMAGE      = 15,
    PROTO_ERR_CALL_BUSY      = 16,
    PROTO_ERR_NO_SUCH_CALL   = 17,
    PROTO_ERR_PEER_OFFLINE   = 18,
    PROTO_ERR_INVALID_INVITE = 19,
    PROTO_ERR_REGISTRATION_CLOSED = 20,
    PROTO_ERR_ARCHIVED       = 21,
    PROTO_ERR_ACCOUNT_DISABLED  = 22,
    PROTO_ERR_POSTING_RESTRICTED = 23,
    PROTO_ERR_INFO_BARRIER   = 24,
    PROTO_ERR_APP_OFFLINE    = 25,
    PROTO_ERR_NO_SUCH_COMMAND = 26,
    PROTO_ERR_UNAVAILABLE    = 27,
    PROTO_ERR_MAX            = 27,
} ProtoError;

typedef struct {
    PacketType type;
    union {
        struct {
            StrSlice name;
            ProtoAuthPurpose purpose;
            ProtoAuthMethod method;
            uint8_t token[PROTO_TOKEN_BYTES];
            StrSlice password;
            bool has_legacy_token;
            uint8_t legacy_token[PROTO_LEGACY_TOKEN_BYTES];
            char reset_code[RESET_CODE_CHARS];
            bool has_invite;
            char invite_code[PROTO_INVITE_CODE_CHARS];
            StrSlice sso_nonce;
            ByteSlice id_token;
        } auth;
        struct {
            StrSlice display_name;
            StrSlice status;
            StrSlice bio;
            ProfileExtras extras;
        } set_profile;
        struct {
            bool has_avatar;
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t size;
        } set_avatar;
        struct {
            uint64_t user_id;
            uint64_t revision;
            StrSlice display_name;
            StrSlice status;
            StrSlice bio;
            AvatarPair avatar;
            ProfileExtras extras;
        } profile;
        struct {
            StrSlice name;
            ProtoVisibility visibility;
        } create_channel;
        struct {
            uint64_t channel_id;
            StrSlice user_name;
        } invite;
        struct {
            uint64_t channel_id;
            uint64_t client_nonce;
            StrSlice text;
        } send_text;
        struct {
            uint64_t channel_id;
            uint64_t after_id;
            uint64_t after_reaction_seq;
        } sync;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            StrSlice name;
            bool is_add;
        } react;
        struct {
            StrSlice name;
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t size;
        } emote_add;
        struct {
            uint64_t emote_id;
            uint64_t creator_id;
            StrSlice name;
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t size;
            bool is_deleted;
        } emote;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            uint64_t user_id;
            uint64_t seq;
            StrSlice name;
            bool is_active;
        } reaction;
        struct {
            uint64_t user_id;
            bool has_token;
            uint8_t token[PROTO_TOKEN_BYTES];
            uint8_t account_flags;
        } welcome;
        struct {
            uint64_t user_id;
            ProtoPresence presence;
            bool is_deactivated;
            bool is_guest;
            bool is_remote;
            bool is_bot;
            StrSlice name;
            uint64_t global_id;
            ProtoRole role;
        } user;
        struct {
            uint64_t channel_id;
            ProtoChannelKind kind;
            StrSlice name;
            uint64_t dm_user_ids[2];
            ProtoVisibility visibility;
            uint8_t flags;
            uint64_t creator_id;
            StrSlice topic;
            StrSlice description;
            uint64_t docs_rev;
            uint32_t member_epoch;
            uint64_t crypto_id;
            ProtoPostingPolicy posting_policy;
            uint8_t manager_count;
            uint64_t manager_ids[PROTO_MAX_CHANNEL_MANAGERS];
        } channel;
        struct {
            uint64_t user_id;
        } open_dm;
        struct {
            uint64_t channel_id;
            uint64_t user_id;
        } member;
        struct {
            uint64_t channel_id;
            StrSlice text;
            Attachment attachment;
        } send_attachment;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t size;
            uint64_t resume_offset;
        } blob_put;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t offset;
            ByteSlice data;
        } blob_chunk;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
        } blob_get;
        struct {
            uint64_t message_id;
            uint64_t channel_id;
            uint64_t author_id;
            int64_t sent_at_ms;
            StrSlice text;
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
            ProtoError code;
            uint64_t channel_id;
        } error;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            bool need_data;
            uint64_t resume_offset;
            uint64_t quota_used_bytes;
            uint64_t quota_limit_bytes;
        } blob_put_ready;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
        } blob_put_done;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t total;
            uint64_t offset;
            ByteSlice data;
        } blob_data;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            ProtoError code;
        } blob_error;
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
            uint8_t ed25519_pk[PROTO_IDENTITY_BYTES];
            uint8_t x25519_pk[PROTO_KEY_BYTES];
            uint8_t signature[PROTO_SIGNATURE_BYTES];
        } publish_identity;
        struct {
            uint64_t user_id;
            uint8_t ed25519_pk[PROTO_IDENTITY_BYTES];
            uint8_t x25519_pk[PROTO_KEY_BYTES];
            uint8_t signature[PROTO_SIGNATURE_BYTES];
        } identity_key;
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
            uint8_t extra_blob_count;
            uint8_t extra_blob_sha256[ATTACH_MAX_PER_MESSAGE - 1u][PROTO_SHA256_BYTES];
            uint64_t extra_blob_size[ATTACH_MAX_PER_MESSAGE - 1u];
            ByteSlice ciphertext;
        } send_e2ee;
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
            uint8_t extra_blob_count;
            uint8_t extra_blob_sha256[ATTACH_MAX_PER_MESSAGE - 1u][PROTO_SHA256_BYTES];
            uint64_t extra_blob_size[ATTACH_MAX_PER_MESSAGE - 1u];
            ByteSlice ciphertext;
        } e2ee_message;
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
            ByteSlice ciphertext;
        } send_sender_key;
        struct {
            uint64_t channel_id;
            uint64_t user_id;
            uint64_t by_user_id;
        } member_left;
        struct {
            uint64_t channel_id;
            uint64_t sender_id;
            uint32_t epoch;
            ByteSlice ciphertext;
        } sender_key;
        struct {
            uint64_t expires_in_ms;
            uint32_t max_uses;
        } invite_link_create;
        struct {
            uint64_t invite_id;
        } invite_link_revoke;
        struct {
            StrSlice name;
            bool has_icon;
            uint8_t icon_sha256[PROTO_SHA256_BYTES];
            uint64_t icon_size;
            StrSlice server_version;
            ProtoRegistration registration;
            uint32_t features;
            uint8_t profile_field_count;
            StrSlice profile_fields[PROFILE_MAX_CUSTOM_FIELDS];
            uint8_t compliance_flags;
            ProtoEmojiPolicy emoji_policy;
            int64_t policy_issued_at_ms;
            uint8_t policy_signature[PROTO_SIGNATURE_BYTES];
            bool has_sso;
            StrSlice sso_authorize_url;
            StrSlice sso_token_url;
            StrSlice sso_client_id;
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
            char code[PROTO_INVITE_CODE_CHARS];
        } invite_link;
        struct {
            uint32_t count;
        } invite_link_list_done;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            bool is_pinned;
        } pin_set;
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
            uint64_t last_read_message_id;
            bool share_receipt;
            uint64_t user_id;
            int64_t read_at_ms;
        } read_cursor;
        struct {
            uint64_t channel_id;
            int64_t deliver_at_ms;
            uint64_t parent_id;
            bool broadcast_to_channel;
            bool has_blob;
            uint8_t blob_sha256[PROTO_SHA256_BYTES];
            uint64_t blob_size;
            ByteSlice ciphertext;
        } scheduled_create;
        struct {
            uint64_t scheduled_id;
        } scheduled_cancel;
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
            bool is_from_server;
            uint64_t version;
            int64_t updated_at_ms;
            ByteSlice blob;
        } bookmark_sync;
        struct {
            ProtoPresence presence;
        } set_presence;
        struct {
            uint64_t group_id;
            bool is_delete;
            StrSlice name;
            ByteSlice member_ids;
        } user_group_set;
        struct {
            uint64_t group_id;
            uint64_t creator_id;
            StrSlice name;
            bool is_deleted;
            ByteSlice member_ids;
        } user_group;
        struct {
            bool is_from_server;
            StrSlice old_password;
            StrSlice new_password;
            uint8_t token[PROTO_TOKEN_BYTES];
        } change_password;
        struct {
            bool is_from_server;
            StrSlice password;
        } delete_account;
        struct {
            bool is_from_server;
            ProtoTotpAction action;
            StrSlice password;
            uint32_t code;
            ProtoTotpState state;
            uint8_t secret[PROTO_TOTP_SECRET_BYTES];
            uint8_t recovery_count;
            char recovery_codes[PROTO_TOTP_RECOVERY_CODES][RESET_CODE_CHARS];
        } totp;
        struct {
            bool is_from_server;
            bool is_retry;
            bool is_recovery;
            uint32_t code;
            char recovery_code[RESET_CODE_CHARS];
        } totp_verify;
        struct {
            bool is_from_server;
            ProtoKeyBackupOp op;
            bool has_backup;
            int64_t updated_at_ms;
            ByteSlice blob;
        } key_backup;
        struct {
            uint64_t link_id;
            ProtoDeviceLinkStep step;
            ByteSlice data;
        } device_link;
        struct {
            uint64_t channel_id;
        } channel_join;
        struct {
            uint64_t channel_id;
            ProtoChannelUpdateOp op;
            StrSlice text;
            ProtoVisibility visibility;
        } channel_update;
        struct {
            ByteSlice member_ids;
        } open_group_dm;
        struct {
            uint64_t channel_id;
            StrSlice name;
        } convert_group_dm;
        struct {
            uint64_t expires_in_ms;
            uint32_t max_uses;
            ProtoGuestKind guest_kind;
            ByteSlice channel_ids;
        } guest_invite_create;
        struct {
            uint64_t channel_id;
            uint64_t after_seq;
        } doc_sync;
        struct {
            bool is_from_server;
            uint64_t version;
            int64_t updated_at_ms;
            ByteSlice blob;
        } sidebar_sync;
        struct {
            ByteSlice envelope;
        } fed;
        struct {
            bool is_from_server;
            uint64_t channel_id;
            uint64_t doc_id;
            ProtoDocKind doc_kind;
            uint64_t client_nonce;
            uint64_t recipient_id;
            uint32_t key_id;
            ByteSlice ciphertext;
            uint64_t seq;
            uint64_t author_id;
            int64_t sent_at_ms;
            uint32_t member_epoch;
        } doc_op;
        struct {
            uint64_t channel_id;
            StrSlice name;
            StrSlice topic;
            StrSlice description;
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
            uint64_t up_to_seq;
            bool has_more;
        } doc_sync_done;
        struct {
            uint64_t cursor_channel_id;
            uint64_t cursor_after_id;
            uint32_t max_messages;
        } backfill_all;
        struct {
            uint64_t next_channel_id;
            uint64_t next_after_id;
            bool has_more;
            uint32_t channels_done;
            uint32_t total_channels;
        } backfill_done;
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
            uint64_t user_id;
            uint64_t thread_id;
            uint8_t state_flags;
        } huddle_state;
        struct {
            uint64_t huddle_id;
            uint64_t peer_user_id;
            uint32_t epoch;
            uint8_t sealed_key[PROTO_HUDDLE_SEALED_KEY_BYTES];
        } huddle_key;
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
            ProtoAdminOp op;
            uint64_t target_id;
            uint64_t target2_id;
            uint32_t value;
            StrSlice text;
        } admin;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            ProtoReportReason reason;
            StrSlice note;
            ByteSlice sealed;
        } report_message;
        struct {
            uint8_t op;
            uint8_t error;
            uint64_t target_id;
            uint64_t value;
            StrSlice text;
        } admin_result;
        struct {
            uint64_t user_id;
            ProtoRole role;
            uint8_t flags;
            uint32_t session_count;
            uint64_t stored_bytes;
            uint64_t quota_bytes;
            int64_t created_at_ms;
            StrSlice name;
        } admin_user;
        struct {
            uint64_t entry_id;
            int64_t at_ms;
            uint64_t actor_id;
            uint16_t action;
            uint8_t target_kind;
            uint64_t target_id;
            StrSlice detail;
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
            StrSlice note;
            ByteSlice sealed;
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
            ProtoFedPeerHealth fed_peers[PROTO_MAX_FED_PEERS];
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
            StrSlice note;
        } moderation;
        struct {
            bool is_delete;
            StrSlice name;
            StrSlice usage;
            StrSlice description;
        } command_register;
        struct {
            uint64_t channel_id;
            StrSlice name;
            StrSlice args;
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
            StrSlice text;
        } bot_respond;
        struct {
            uint64_t command_id;
            uint64_t bot_id;
            bool is_deleted;
            StrSlice name;
            StrSlice usage;
            StrSlice description;
        } command;
        struct {
            uint64_t channel_id;
            uint64_t bot_id;
            int64_t sent_at_ms;
            StrSlice text;
        } ephemeral;
        struct {
            ProtoBotEventKind kind;
            uint64_t interaction_id;
            uint64_t user_id;
            uint64_t channel_id;
            uint64_t message_id;
            int64_t issued_at_ms;
            StrSlice name;
            StrSlice user_name;
            StrSlice value;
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
            StrSlice name;
        } admin_bot;
        struct {
            uint64_t webhook_id;
            uint64_t bot_id;
            uint64_t channel_id;
            int64_t created_at_ms;
            int64_t last_used_ms;
            uint32_t delivered;
            uint32_t failed;
            StrSlice label;
        } admin_webhook;
        struct {
            int64_t at_ms;
            ProtoDeliveryKind kind;
            uint64_t bot_id;
            uint64_t channel_id;
            StrSlice detail;
        } admin_delivery;
    } data;
} Packet;

ErrCode proto_frame_encode_header(const ProtoFrameHeader *hdr,
                                  uint8_t out_header[PROTO_FRAME_HEADER_BYTES]);
ErrCode proto_frame_decode_header(const uint8_t in_header[PROTO_FRAME_HEADER_BYTES],
                                  ProtoFrameHeader *out_hdr);

ErrCode proto_frame_parse(ByteSlice buffer, ProtoFrameHeader *out_hdr, ByteSlice *out_payload,
                          size_t *out_consumed);

ErrCode proto_ringbuf_read_frame(RingBuf *rb, ProtoFrameHeader *out_hdr, uint8_t *wrap_scratch,
                                 size_t scratch_cap, ByteSlice *out_payload, bool *out_ready);

ProtoFrameHeader proto_packet_frame_header(const Packet *packet, size_t wire_payload_len,
                                           uint8_t flags);

typedef struct {
    uint8_t key[PROTO_KEY_BYTES];
    bool has_identity;
    uint8_t identity[PROTO_IDENTITY_BYTES];
    uint8_t signature[PROTO_SIGNATURE_BYTES];
} ProtoHello;

ErrCode proto_hello_encode(const ProtoHello *hello, uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode proto_hello_decode(ByteSlice payload, ProtoHello *out_hello);

ErrCode proto_packet_encode(const Packet *packet, uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode proto_packet_decode(ByteSlice payload, ProtoDirection direction, Packet *out_packet);

bool proto_user_name_is_valid(StrSlice name);
bool proto_channel_name_is_valid(StrSlice name);
bool proto_text_is_valid(StrSlice text);
bool proto_caption_is_valid(StrSlice text);
bool proto_workspace_name_is_valid(StrSlice name);
bool proto_server_version_is_valid(StrSlice version);
bool proto_group_name_is_valid(StrSlice name);
#define PROTO_MAX_PROFILE_EXTRAS_BYTES 1280u
ErrCode proto_profile_extras_encode(const ProfileExtras *extras, uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode proto_profile_extras_decode(ByteSlice in, ProfileExtras *out);
bool proto_topic_is_valid(StrSlice topic);
bool proto_description_is_valid(StrSlice description);
bool proto_peer_label_is_valid(StrSlice label);
bool proto_remote_user_name_is_valid(StrSlice name);
uint64_t proto_ids_at(ByteSlice ids, size_t index);
size_t proto_ids_count(ByteSlice ids);
void proto_ids_write(const uint64_t *ids, size_t count, uint8_t *out);

ErrCode proto_policy_signed_bytes(const uint8_t identity[PROTO_IDENTITY_BYTES], StrSlice workspace_name,
                                  uint8_t compliance_flags, int64_t issued_at_ms, uint8_t *out, size_t cap,
                                  size_t *out_len);
bool proto_admin_text_is_valid(StrSlice text, size_t max_len);
bool proto_command_name_is_valid(StrSlice name);
ErrCode proto_bot_event_signed_bytes(const Packet *p, uint64_t bot_id, uint8_t *out, size_t cap, size_t *out_len);

ErrCode proto_error_to_err(ProtoError code);
ProtoError proto_error_from_err(ErrCode err);

#endif
