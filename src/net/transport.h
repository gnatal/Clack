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

// Background network thread for the client's connection to the hub.
//
// Threading contract:
//   * transport_send / transport_poll_event never block: safe on the UI thread.
//   * All socket I/O happens on the transport's own thread.
//   * Text buffers inside commands/events are heap-owned. Ownership moves into
//     the transport on a successful transport_send, and to the caller on a
//     successful transport_poll_event. Release with net_*_release().
//
// Attachments (Part 3): blob bytes travel over a SECOND connection to the hub
// (the "data link", AUTH purpose = data), opened on demand by the same
// thread. Chat traffic never queues behind a large upload or download. An
// upload is posted to its channel (SEND_ATTACHMENT on the chat link) once the
// hub has verified the blob's digest.
//
// Authentication (Part 5): the hub signs its hello with its identity key.
// The transport compares that key with the pinned one (NetCredentials) before
// sending anything secret; a different key ends the session with
// ERR_IDENTITY_CHANGED. Then it sends AUTH: the session token, or the
// password (sign-in / new account). A token issued in WELCOME is reported in
// NET_EVT_WELCOME and kept for reconnects; the password is wiped as soon as
// the hub answers, whatever the answer.

#define NET_MAX_HOST_BYTES 255u
// Optional TLS trust anchor file for a hub with a private CA (Part 13).
#define NET_MAX_TLS_CA_PATH_BYTES 512u
// Transfers the transport holds at once (queued + active). Further requests
// are refused with ERR_BUSY and can be retried later.
#define NET_MAX_UPLOADS    16u
#define NET_MAX_DOWNLOADS  32u

typedef enum {
    NET_CMD_CONNECT,         // Dial the hub; retries every few seconds until connected.
    NET_CMD_SEND_TEXT,       // Post a message to a channel.
    NET_CMD_CREATE_CHANNEL,
    NET_CMD_INVITE,
    NET_CMD_SYNC,            // Request channel messages after an id (backfill).
    NET_CMD_DISCONNECT,      // Drop the link and stop reconnecting.
    NET_CMD_UPLOAD,          // Upload a blob, then post it to a channel.
    NET_CMD_FETCH_BLOB,      // Download a blob (verified later by the media worker).
    NET_CMD_REACT,           // Add or remove our reaction on a message.
    NET_CMD_SET_PROFILE,     // Replace our display name, status and bio.
    NET_CMD_CLEAR_AVATAR,    // Remove our avatar (setting one is an UPLOAD).
    NET_CMD_SIGN_OUT,        // Revoke our session on the hub, then disconnect.
    NET_CMD_OPEN_DM,         // Open (or create) direct messages with a user.
    // Part 6: voice and video call signaling.
    NET_CMD_CALL_START,
    NET_CMD_CALL_ACCEPT,
    NET_CMD_CALL_HANGUP,
    NET_CMD_CALL_MEDIA_STATE,
    // Part 9: E2EE identity directory & opaque DM ciphertext.
    NET_CMD_PUBLISH_IDENTITY,
    NET_CMD_SEND_E2EE,
    // Part 10: membership removal & Sender Key distribution.
    NET_CMD_LEAVE_CHANNEL,
    NET_CMD_KICK,
    NET_CMD_SEND_SENDER_KEY,
    // Part 13: workspace invite links.
    NET_CMD_INVITE_LINK_CREATE,
    NET_CMD_INVITE_LINK_REVOKE,
    NET_CMD_INVITE_LINK_LIST,
    // Part 14A: pins, typing and read cursors (best-effort; no send-failed
    // event for TYPING or READ_CURSOR: both are resent on the next change).
    NET_CMD_PIN_SET,
    NET_CMD_TYPING,
    NET_CMD_READ_CURSOR,
    // Part 14B: scheduled E2EE messages and encrypted personal bookmark sync.
    NET_CMD_SCHEDULED_CREATE,
    NET_CMD_SCHEDULED_CANCEL,
    NET_CMD_SCHEDULED_LIST,
    NET_CMD_BOOKMARK_SYNC,
    // Part 15 (v14): presence, user groups and account security.
    NET_CMD_SET_PRESENCE,     // Best-effort: re-sent after every WELCOME.
    NET_CMD_USER_GROUP_SET,
    NET_CMD_CHANGE_PASSWORD,  // SECRET payload.
    NET_CMD_DELETE_ACCOUNT,   // SECRET payload.
    NET_CMD_TOTP,             // SECRET payload.
    NET_CMD_TOTP_VERIFY,      // SECRET. Answers the hub's sign-in challenge (sent before WELCOME).
    NET_CMD_KEY_BACKUP,
    NET_CMD_DEVICE_LINK,
    // Part 16 (v15).
    NET_CMD_CHANNEL_LIST_PUBLIC,
    NET_CMD_CHANNEL_JOIN,
    NET_CMD_CHANNEL_UPDATE,
    NET_CMD_OPEN_GROUP_DM,
    NET_CMD_CONVERT_GROUP_DM,
    NET_CMD_GUEST_INVITE_CREATE,
    NET_CMD_DOC_SYNC,          // Best-effort: re-requested on the next CHANNEL.
    NET_CMD_SIDEBAR_SYNC,
    NET_CMD_DOC_OP,
    // Part 18 (v16): full-history backfill across all joined channels.
    NET_CMD_BACKFILL_ALL,
    // Part 19 (v17): Group Huddles.
    NET_CMD_HUDDLE_START,
    NET_CMD_HUDDLE_JOIN,
    NET_CMD_HUDDLE_LEAVE,
    NET_CMD_HUDDLE_STATE,
    NET_CMD_HUDDLE_KEY,
    // Part 21 (v19).
    NET_CMD_ADMIN,            // One Admin Console request.
    NET_CMD_REPORT_MESSAGE,   // Flag a message for the admins.
} NetCommandType;

typedef enum {
    NET_AUTH_TOKEN,     // A session token from an earlier WELCOME.
    NET_AUTH_LOGIN,     // Password sign-in.
    NET_AUTH_REGISTER,  // New account (or first password of a pre-v5 one).
    NET_AUTH_RESET,     // New password with an operator-issued reset code.
    NET_AUTH_SSO,       // Part 21: an OIDC ID token from the workspace's identity provider.
} NetAuthMethod;

// Who to sign in as, and which hub to trust. SECRET: wipe after
// transport_start (which copies it) with net_credentials_wipe.
typedef struct {
    char user_name[PROTO_MAX_NAME_BYTES + 1];
    NetAuthMethod method;
    uint8_t token[PROTO_TOKEN_BYTES];         // NET_AUTH_TOKEN.
    char password[PASSWORD_MAX_BYTES + 1];    // LOGIN / REGISTER / RESET.
    size_t password_len;
    char reset_code[RESET_CODE_CHARS];        // RESET: canonical (reset_code_is_valid).
    bool has_legacy_token;                    // REGISTER: claim a pre-v5 account.
    uint8_t legacy_token[PROTO_LEGACY_TOKEN_BYTES];
    // Part 13, REGISTER only: a workspace invite code (canonical, see
    // reset_code_normalize). Wiped with the password once the hub answers.
    bool has_invite;
    char invite_code[PROTO_INVITE_CODE_CHARS];
    // Part 21, SSO only: the nonce sent to the identity provider and the ID
    // token it returned. Wiped with the password once the hub answers.
    char sso_nonce[PROTO_MAX_SSO_NONCE_BYTES + 1];
    char id_token[PROTO_MAX_ID_TOKEN_BYTES];
    size_t id_token_len;
    // The hub identity seen before. Without one, the first hub to answer
    // is trusted and reported in NET_EVT_SECURED for the app to pin.
    bool has_pinned_identity;
    uint8_t pinned_identity[AUTH_IDENTITY_PUBLIC_BYTES];
} NetCredentials;

typedef struct {
    NetCommandType type;
    union {
        struct {
            // A DNS name, an IPv4 literal or an IPv6 literal (no brackets).
            char host[NET_MAX_HOST_BYTES + 1];
            uint16_t port;
            // Part 13: wrap the link in TLS 1.3 (verified against the system
            // roots, or only tls_ca_file when non-empty). The inner hub-key
            // pinning still applies.
            bool use_tls;
            char tls_ca_file[NET_MAX_TLS_CA_PATH_BYTES];
        } connect;
        struct {
            uint64_t expires_in_ms;  // 0 = never.
            uint32_t max_uses;       // 0 = unlimited.
        } invite_link_create;
        struct {
            uint64_t invite_id;
        } invite_link_revoke;
        struct {
            uint64_t channel_id;
            uint64_t client_nonce;  // 0 = no ACK requested; non-zero reconciled via NET_EVT_MESSAGE_ACK.
            char *text;             // Owned (slab or heap), NUL-terminated.
            size_t text_len;
            SlabRing *slab;         // Non-NULL when backed by transport's zero-malloc SlabRing.
            uint32_t slab_offset;
        } send_text;
        struct {
            char name[PROTO_MAX_NAME_BYTES + 1];
            ProtoVisibility visibility;  // v15.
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
            uint64_t channel_id;  // 0 for an emote upload.
            // Non-empty: register the blob as this custom emote (EMOTE_ADD)
            // instead of posting it to a channel.
            char emote_name[PROTO_MAX_NAME_BYTES + 1];
            // Use the blob as our avatar source (SET_AVATAR) instead.
            bool is_avatar;
            // Part 9: post an opaque E2EE DM envelope (PACKET_SEND_E2EE) instead
            // of plaintext SEND_ATTACHMENT once the encrypted blob is uploaded.
            bool is_e2ee;
            uint64_t parent_id;
            bool broadcast_to_channel;
            uint8_t *e2ee_envelope;  // Owned (malloc), e2ee_envelope_len bytes.
            size_t e2ee_envelope_len;
            Attachment attachment;
            uint8_t *bytes;  // Owned (bigbuf); attachment.size bytes whose SHA-256 is attachment.sha256.
        } upload;
        struct {
            // Validated with profile_*_is_valid; NUL-terminated.
            char display_name[PROFILE_MAX_DISPLAY_NAME_BYTES + 1];
            char status[PROFILE_MAX_STATUS_BYTES + 1];
            char bio[PROFILE_MAX_BIO_BYTES + 1];
            ProfileExtrasText extras;  // v14 (profile_extras_is_valid on its view).
        } set_profile;
        struct {
            uint8_t sha256[ATTACH_SHA256_BYTES];
            uint64_t size;  // Expected size (from the message); a mismatch fails the fetch.
        } fetch_blob;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            char name[PROTO_MAX_NAME_BYTES + 1];  // Shortcode or emote name.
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
            uint8_t *ciphertext;  // Owned (malloc), ciphertext_len bytes.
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
            uint8_t *ciphertext;  // Owned (malloc), ciphertext_len bytes.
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
            bool share_receipt;  // Opt-in read receipts preference.
        } read_cursor;
        // Part 14B: scheduled messages and personal bookmark/reminder sync.
        struct {
            uint64_t channel_id;
            int64_t deliver_at_ms;
            uint64_t parent_id;
            bool broadcast_to_channel;
            bool has_blob;
            uint8_t blob_sha256[PROTO_SHA256_BYTES];
            uint64_t blob_size;
            uint8_t *ciphertext;  // Owned (malloc), ciphertext_len bytes.
            size_t ciphertext_len;
        } scheduled_create;
        struct {
            uint64_t scheduled_id;
        } scheduled_cancel;
        struct {
            uint64_t version;
            uint8_t *blob;  // Owned (malloc), blob_len bytes.
            size_t blob_len;
        } bookmark_sync;
        // Part 15 (v14).
        struct {
            ProtoPresence presence;  // ONLINE, AWAY or DND.
        } set_presence;
        struct {
            uint64_t group_id;  // 0 = create.
            bool is_delete;
            char name[PROTO_MAX_NAME_BYTES + 1];
            uint8_t *member_ids_be;  // Owned (malloc): member_count big-endian u64s, strictly ascending.
            size_t member_count;     // 0 (and NULL) when deleting.
        } user_group_set;
        struct {
            // SECRET: wiped by net_command_release.
            char old_password[PASSWORD_MAX_BYTES + 1];
            size_t old_len;
            char new_password[PASSWORD_MAX_BYTES + 1];
            size_t new_len;
        } change_password;
        struct {
            char password[PASSWORD_MAX_BYTES + 1];  // SECRET.
            size_t password_len;
        } delete_account;
        struct {
            ProtoTotpAction action;
            char password[PASSWORD_MAX_BYTES + 1];  // SECRET. BEGIN and DISABLE.
            size_t password_len;
            uint32_t code;  // CONFIRM and DISABLE.
        } totp;
        struct {
            bool is_recovery;
            uint32_t code;
            char recovery_code[RESET_CODE_CHARS];  // SECRET. Canonical (reset_code_normalize).
        } totp_verify;
        struct {
            ProtoKeyBackupOp op;
            uint8_t *blob;  // Owned (malloc), PUT only.
            size_t blob_len;
        } key_backup;
        struct {
            uint64_t link_id;
            ProtoDeviceLinkStep step;
            uint8_t data[PROTO_MAX_DEVICE_LINK_BYTES];
            size_t data_len;
        } device_link;
        // Part 16 (v15).
        struct {
            uint64_t channel_id;
        } channel_join;
        struct {
            uint64_t channel_id;
            ProtoChannelUpdateOp op;
            char text[PROTO_MAX_DESCRIPTION_BYTES + 1];  // NUL-terminated.
            size_t text_len;
            ProtoVisibility visibility;
        } channel_update;
        struct {
            uint64_t member_ids[PROTO_MAX_GROUP_DM_OTHERS];  // Ascending; not ourselves.
            size_t member_count;
            uint8_t wire_ids[PROTO_MAX_GROUP_DM_OTHERS * 8u];  // The same ids, big-endian.
        } open_group_dm;
        struct {
            uint64_t channel_id;
            char name[PROTO_MAX_NAME_BYTES + 1];
        } convert_group_dm;
        struct {
            uint64_t expires_in_ms;
            uint32_t max_uses;
            ProtoGuestKind guest_kind;
            uint64_t channel_ids[PROTO_MAX_GUEST_CHANNELS];  // Ascending.
            size_t channel_count;
            uint8_t wire_ids[PROTO_MAX_GUEST_CHANNELS * 8u];  // The same ids, big-endian.
        } guest_invite_create;
        struct {
            uint64_t channel_id;
            uint64_t after_seq;
        } doc_sync;
        struct {
            uint64_t version;
            uint8_t *blob;  // Owned (malloc), blob_len bytes.
            size_t blob_len;
        } sidebar_sync;
        struct {
            uint64_t channel_id;
            uint64_t doc_id;
            ProtoDocKind doc_kind;
            uint64_t client_nonce;
            uint64_t recipient_id;
            uint32_t key_id;
            uint8_t *ciphertext;  // Owned (malloc), ciphertext_len bytes.
            size_t ciphertext_len;
        } doc_op;
        // Part 18 (v16).
        struct {
            uint64_t cursor_channel_id;
            uint64_t cursor_after_id;
            uint32_t max_messages;
        } backfill_all;
        // Part 19 (v17): Group Huddles.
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
        // Part 21 (v19).
        struct {
            ProtoAdminOp op;
            uint64_t target_id;
            uint64_t target2_id;
            uint32_t value;
            char text[PROTO_MAX_ADMIN_TEXT_BYTES + 1];  // Validated, NUL-terminated.
        } admin;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            ProtoReportReason reason;
            char note[PROTO_MAX_REPORT_NOTE_BYTES + 1];
            uint8_t *sealed;  // Owned (malloc), sealed_len bytes; NULL when empty.
            size_t sealed_len;
        } report_message;
    } data;
} NetCommand;

typedef enum {
    NET_EVT_SECURED,         // Handshake done; AUTH has been sent.
    NET_EVT_WELCOME,         // Authenticated as user_id.
    NET_EVT_USER,            // Directory entry / presence change.
    NET_EVT_CHANNEL,         // We are a member of this channel.
    NET_EVT_MEMBER,          // A user is a member of a channel.
    NET_EVT_MESSAGE,         // A stored chat message (live or backfill).
    NET_EVT_SYNC_DONE,       // One backfill page finished.
    NET_EVT_SERVER_ERROR,    // The hub refused a request.
    NET_EVT_SEND_FAILED,     // A command could not be sent (not connected).
    NET_EVT_DISCONNECTED,    // The link went down (reason may be ERR_OK when requested).
    NET_EVT_TRANSFER_PROGRESS,  // Bytes moved so far (throttled to ~10 per second).
    NET_EVT_UPLOAD_DONE,     // Uploaded, verified by the hub and posted.
    NET_EVT_UPLOAD_FAILED,
    NET_EVT_BLOB_FETCHED,    // Downloaded bytes (NOT yet verified against the digest).
    NET_EVT_BLOB_FAILED,
    NET_EVT_EMOTE,           // A custom emote exists on the hub.
    NET_EVT_REACTION,        // Someone added or removed a reaction.
    NET_EVT_PROFILE,         // A user's profile (bootstrap or a change).
    // Part 6: call signaling.
    NET_EVT_CALL_RING,
    NET_EVT_CALL_ANSWERED,
    NET_EVT_CALL_ENDED,
    NET_EVT_CALL_STATE,
    // Part 7: async optimistic send acknowledgement.
    NET_EVT_MESSAGE_ACK,
    // Part 9: E2EE identity directory & opaque DM ciphertext messages.
    NET_EVT_IDENTITY_KEY,
    NET_EVT_E2EE_MESSAGE,
    // Part 10: membership removal & Sender Key distribution.
    NET_EVT_MEMBER_LEFT,
    NET_EVT_SENDER_KEY,
    // Part 13: workspace metadata (may arrive before WELCOME) and invites.
    NET_EVT_WORKSPACE_INFO,
    NET_EVT_INVITE_LINK,
    NET_EVT_INVITE_LIST_DONE,
    // Part 14A.
    NET_EVT_PIN_UPDATE,
    NET_EVT_TYPING,
    NET_EVT_READ_CURSOR,
    // Part 14B.
    NET_EVT_SCHEDULED_ITEM,
    NET_EVT_SCHEDULED_LIST_DONE,
    NET_EVT_BOOKMARK_SYNC,
    // Part 15 (v14).
    NET_EVT_USER_GROUP,
    NET_EVT_PASSWORD_CHANGED,  // A fresh token (the others were revoked).
    NET_EVT_ACCOUNT_DELETED,   // The hub closes the link next; no reconnect.
    NET_EVT_TOTP,              // 2FA enrollment state (SECRET when PENDING or ENABLED).
    NET_EVT_TOTP_CHALLENGE,    // Before WELCOME: the hub wants a 2FA code.
    NET_EVT_KEY_BACKUP,
    NET_EVT_DEVICE_LINK,
    // Part 16 (v15).
    NET_EVT_CHANNEL_DIRECTORY,  // One public channel (browser answer).
    NET_EVT_CHANNEL_LIST_DONE,
    NET_EVT_CHANNEL_REMOVED,    // A channel we were in was deleted.
    NET_EVT_DOC_OP,             // One encrypted document op (live or backfill).
    NET_EVT_DOC_SYNC_DONE,
    NET_EVT_SIDEBAR_SYNC,
    // Part 18 (v16).
    NET_EVT_BACKFILL_DONE,
    NET_EVT_BLOB_QUOTA,
    // Part 19 (v17): Group Huddles.
    NET_EVT_HUDDLE_PARTICIPANTS,
    NET_EVT_HUDDLE_STATE,
    NET_EVT_HUDDLE_KEY,
    // Part 21 (v19).
    NET_EVT_ADMIN_RESULT,
    NET_EVT_ADMIN_USER,
    NET_EVT_ADMIN_AUDIT,
    NET_EVT_ADMIN_REPORT,
    NET_EVT_ADMIN_STATS,
    NET_EVT_ADMIN_LIST_DONE,
    NET_EVT_MODERATION,
} NetEventType;

typedef struct {
    NetEventType type;
    union {
        struct {
            char safety_code[CRYPTO_SAFETY_CODE_CHARS];
            // The hub's identity (matches the pin, or is newly trusted).
            uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES];
            char fingerprint[AUTH_FINGERPRINT_CHARS];
            bool is_new_identity;  // First use: the app should pin it.
        } secured;
        struct {
            uint64_t user_id;
            bool has_new_token;
            // SECRET: persist, then wipe with net_event_release.
            uint8_t token[PROTO_TOKEN_BYTES];
            uint8_t account_flags;  // v14: ProtoAccountFlags.
        } welcome;
        struct {
            uint64_t user_id;
            ProtoPresence presence;
            bool is_online;  // presence != PROTO_PRESENCE_OFFLINE, kept for convenience.
            bool is_deactivated;
            bool is_guest;   // v15.
            bool is_remote;  // v15: a federated user ("name@peer").
            uint64_t global_id;  // v15: the id E2EE binds in shared channels.
            char name[PROTO_MAX_NAME_BYTES + 1];
            ProtoRole role;      // v19.
        } user;
        struct {
            uint64_t channel_id;
            bool is_dm;
            ProtoChannelKind kind;               // v15 (is_dm == (kind == DM)).
            char name[PROTO_MAX_NAME_BYTES + 1];  // Empty for a DM or group DM.
            uint64_t dm_user_ids[2];             // DM only: lower id first.
            // v15.
            ProtoVisibility visibility;
            uint8_t flags;                        // ProtoChannelFlags.
            uint64_t creator_id;
            char topic[PROTO_MAX_TOPIC_BYTES + 1];
            char *description;                    // Owned (malloc), NUL-terminated; NULL when empty.
            uint64_t docs_rev;
            uint32_t member_epoch;
            uint64_t crypto_id;
            // v19.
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
            char *text;  // Owned (slab or heap), NUL-terminated, validated UTF-8 (may be empty).
            size_t text_len;
            SlabRing *slab;         // Non-NULL when backed by transport's zero-malloc SlabRing.
            uint32_t slab_offset;
            bool has_attachment;
            Attachment attachment;  // Validated (attachment_is_valid).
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
            char name[PROTO_MAX_NAME_BYTES + 1];  // Validated (emote_name_is_valid).
            uint8_t sha256[ATTACH_SHA256_BYTES];
            uint64_t size;
            bool is_deleted;  // v19: an admin removed it.
        } emote;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            uint64_t user_id;
            uint64_t seq;
            char name[PROTO_MAX_NAME_BYTES + 1];  // Validated (emoji_name_is_valid).
            bool is_active;
        } reaction;
        struct {
            uint64_t user_id;
            uint64_t revision;
            char display_name[PROFILE_MAX_DISPLAY_NAME_BYTES + 1];  // Validated.
            char status[PROFILE_MAX_STATUS_BYTES + 1];
            char bio[PROFILE_MAX_BIO_BYTES + 1];
            AvatarPair avatar;
            ProfileExtrasText extras;  // v14.
        } profile;
        struct {
            ErrCode code;
            uint64_t channel_id;
        } server_error;
        struct {
            NetCommandType command;
            ErrCode reason;
            uint64_t client_nonce;  // Non-zero when a SEND_TEXT with optimistic nonce failed.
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
            ErrCode reason;  // ERR_OK for UPLOAD_DONE.
        } transfer;  // UPLOAD_DONE, UPLOAD_FAILED, BLOB_FAILED.
        struct {
            uint8_t sha256[ATTACH_SHA256_BYTES];
            uint8_t *bytes;  // Owned (bigbuf), `size` bytes.
            uint64_t size;
        } blob;  // BLOB_FETCHED.
        struct {
            uint64_t call_id;
            uint64_t channel_id;
            uint64_t caller_id;
            bool want_video;
            bool relay_only;
            uint8_t media_pubkey[PROTO_KEY_BYTES];
            uint32_t peer_ip_be;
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
            uint32_t peer_ip_be;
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
            uint8_t *ciphertext;  // Owned (malloc), ciphertext_len bytes.
            size_t ciphertext_len;
        } e2ee_message;
        struct {
            uint64_t channel_id;
            uint64_t user_id;
            uint64_t by_user_id;  // 0: left on their own.
        } member_left;
        struct {
            uint64_t channel_id;
            uint64_t sender_id;
            uint32_t epoch;
            uint8_t *ciphertext;  // Owned (malloc), ciphertext_len bytes (<= PROTO_MAX_SENDER_KEY_BYTES).
            size_t ciphertext_len;
        } sender_key;
        struct {
            char name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];  // Validated.
            bool has_icon;
            uint8_t icon_sha256[PROTO_SHA256_BYTES];
            uint64_t icon_size;
            char server_version[PROTO_MAX_SERVER_VERSION_BYTES + 1];
            ProtoRegistration registration;
            uint32_t features;
            uint8_t profile_field_count;  // v14: admin-defined custom profile fields.
            char profile_fields[PROFILE_MAX_CUSTOM_FIELDS][PROFILE_MAX_FIELD_LABEL_BYTES + 1];
            // v19. is_policy_verified: the compliance flags carry a valid
            // signature by the pinned hub identity. When false the app must
            // treat the workspace as possibly escrowed (and say so).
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
            bool has_code;  // SECRET when set: show once, then wipe (net_event_release does).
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
        // Part 14B.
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
            uint8_t *blob;  // Owned (malloc), blob_len bytes.
            size_t blob_len;
        } bookmark_sync;
        // Part 15 (v14).
        struct {
            uint64_t group_id;
            uint64_t creator_id;
            char name[PROTO_MAX_NAME_BYTES + 1];
            bool is_deleted;
            uint64_t *member_ids;  // Owned (malloc), ascending; NULL when empty.
            size_t member_count;
        } user_group;
        struct {
            uint8_t token[PROTO_TOKEN_BYTES];  // SECRET: persist, then wipe with net_event_release.
        } password_changed;
        struct {
            ProtoTotpState state;
            uint8_t secret[PROTO_TOTP_SECRET_BYTES];  // SECRET, PENDING only.
            uint8_t recovery_count;                   // ENABLED: codes to show once.
            char recovery_codes[PROTO_TOTP_RECOVERY_CODES][RESET_CODE_CHARS];  // SECRET.
        } totp;
        struct {
            bool is_retry;  // The last code was wrong.
        } totp_challenge;
        struct {
            bool has_backup;
            int64_t updated_at_ms;
            uint8_t *blob;  // Owned (malloc), blob_len bytes.
            size_t blob_len;
        } key_backup;
        struct {
            uint64_t link_id;
            ProtoDeviceLinkStep step;
            uint8_t data[PROTO_MAX_DEVICE_LINK_BYTES];
            size_t data_len;
        } device_link;
        // Part 16 (v15).
        struct {
            uint64_t channel_id;
            char name[PROTO_MAX_NAME_BYTES + 1];
            char topic[PROTO_MAX_TOPIC_BYTES + 1];
            char *description;  // Owned (malloc); NULL when empty.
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
            uint8_t *ciphertext;  // Owned (malloc), ciphertext_len bytes.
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
            uint8_t *blob;  // Owned (malloc), blob_len bytes.
            size_t blob_len;
        } sidebar_sync;
        // Part 18 (v16).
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
        // Part 19 (v17): Group Huddles.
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
        // Part 21 (v19).
        struct {
            uint8_t op;          // ProtoAdminOp (0: answer to REPORT_MESSAGE).
            ErrCode error;       // ERR_OK when done.
            uint64_t target_id;
            uint64_t value;
            char text[PROTO_MAX_ADMIN_TEXT_BYTES + 1];  // RESET_CODE: SECRET (wiped on release).
        } admin_result;
        struct {
            uint64_t user_id;
            ProtoRole role;
            uint8_t flags;       // ProtoAdminUserFlags.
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
            uint8_t *sealed;     // Owned (malloc), sealed_len bytes; NULL when empty.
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
    } data;
} NetEvent;

// Called from the network thread whenever new events are queued. Must be
// thread-safe and cheap (e.g. push an SDL user event). May be NULL.
typedef void (*NetWakeFn)(void *userdata);

typedef struct Transport Transport;

// Copies the credentials (the caller wipes its own copy).
ErrCode transport_start(const NetCredentials *credentials, NetWakeFn wake_fn, void *wake_userdata,
                        Transport **out_transport);
void net_credentials_wipe(NetCredentials *credentials);
// Joins the thread, closes sockets and frees every pending command and event.
void transport_stop(Transport **transport);

// On ERR_OK the command (and any text it owns) now belongs to the transport
// and *cmd is zeroed. On failure the caller still owns it.
ErrCode transport_send(Transport *transport, NetCommand *cmd);
// Returns false when no event is pending.
bool transport_poll_event(Transport *transport, NetEvent *out_event);

// Zero-malloc optimistic send helper: copies `text` into the transport's
// command SlabRing and queues NET_CMD_SEND_TEXT with `client_nonce`.
ErrCode transport_send_text(Transport *transport, uint64_t channel_id, uint64_t client_nonce,
                            StrSlice text);

// Builders / destructors for the owned payloads.
ErrCode net_command_make_send_text(uint64_t channel_id, StrSlice text, NetCommand *out_cmd);
ErrCode net_command_make_send_text_nonce(uint64_t channel_id, uint64_t client_nonce, StrSlice text,
                                         NetCommand *out_cmd);
// Takes ownership of *bytes (from bigbuf_alloc) on success (and sets it to NULL).
ErrCode net_command_make_upload(uint64_t channel_id, const Attachment *attachment, uint8_t **bytes,
                                NetCommand *out_cmd);
// Part 9: upload an encrypted blob (whose SHA-256 and size are in `cipher_sha256`
// and `cipher_size`), then post `envelope` via PACKET_SEND_E2EE on the chat link.
ErrCode net_command_make_e2ee_upload(uint64_t channel_id,
                                     const uint8_t cipher_sha256[ATTACH_SHA256_BYTES],
                                     uint64_t cipher_size, ByteSlice envelope, uint8_t **bytes,
                                     NetCommand *out_cmd);
// Part 12 (v11): E2EE upload with optional thread parent_id and broadcast flag.
ErrCode net_command_make_e2ee_upload_ex(uint64_t channel_id, uint64_t parent_id,
                                        bool broadcast_to_channel,
                                        const uint8_t cipher_sha256[ATTACH_SHA256_BYTES],
                                        uint64_t cipher_size, ByteSlice envelope, uint8_t **bytes,
                                        NetCommand *out_cmd);
ErrCode net_command_make_send_e2ee(uint64_t channel_id, uint64_t client_nonce, ByteSlice ciphertext,
                                   NetCommand *out_cmd);
// Part 12 (v11): E2EE post with thread metadata, edit, or delete tombstone.
ErrCode net_command_make_send_e2ee_ex(uint64_t channel_id, uint64_t client_nonce,
                                      ProtoMsgKind msg_kind, uint64_t parent_id,
                                      uint64_t target_message_id, bool broadcast_to_channel,
                                      ByteSlice ciphertext, NetCommand *out_cmd);
// Part 10: relay one pairwise-sealed Sender Key (1..PROTO_MAX_SENDER_KEY_BYTES) to a member.
ErrCode net_command_make_send_sender_key(uint64_t channel_id, uint64_t recipient_id, uint32_t epoch,
                                         ByteSlice ciphertext, NetCommand *out_cmd);
// Upload, then register as custom emote `name` (emote_name_is_valid, at most
// EMOTE_MAX_BYTES). Same ownership rule for *bytes.
ErrCode net_command_make_emote_upload(StrSlice name, const Attachment *attachment, uint8_t **bytes,
                                      NetCommand *out_cmd);
// Upload, then make it our avatar source (at most AVATAR_MAX_SOURCE_BYTES;
// the hub crops and re-encodes it). Same ownership rule for *bytes.
ErrCode net_command_make_avatar_upload(const Attachment *attachment, uint8_t **bytes, NetCommand *out_cmd);
ErrCode net_command_make_set_profile(StrSlice display_name, StrSlice status, StrSlice bio, NetCommand *out_cmd);
// Part 14B: scheduled E2EE messages and encrypted personal bookmark sync.
ErrCode net_command_make_scheduled_create(uint64_t channel_id, int64_t deliver_at_ms, uint64_t parent_id,
                                          bool broadcast_to_channel, ByteSlice ciphertext,
                                          NetCommand *out_cmd);
ErrCode net_command_make_bookmark_sync(uint64_t version, ByteSlice blob, NetCommand *out_cmd);
// Part 15 (v14). Each validates its input as the encoder would.
ErrCode net_command_make_set_profile_ex(StrSlice display_name, StrSlice status, StrSlice bio,
                                        const ProfileExtras *extras, NetCommand *out_cmd);
ErrCode net_command_make_user_group_set(uint64_t group_id, bool is_delete, StrSlice name,
                                        const uint64_t *member_ids, size_t member_count, NetCommand *out_cmd);
ErrCode net_command_make_change_password(StrSlice old_password, StrSlice new_password, NetCommand *out_cmd);
ErrCode net_command_make_delete_account(StrSlice password, NetCommand *out_cmd);
ErrCode net_command_make_totp(ProtoTotpAction action, StrSlice password, uint32_t code, NetCommand *out_cmd);
// `recovery_code` is any user spelling (normalized here); empty for a code.
ErrCode net_command_make_totp_verify(uint32_t code, StrSlice recovery_code, NetCommand *out_cmd);
ErrCode net_command_make_key_backup(ProtoKeyBackupOp op, ByteSlice blob, NetCommand *out_cmd);
ErrCode net_command_make_device_link(uint64_t link_id, ProtoDeviceLinkStep step, ByteSlice data,
                                     NetCommand *out_cmd);
// Part 16 (v15). Each validates its input as the encoder would.
ErrCode net_command_make_channel_update(uint64_t channel_id, ProtoChannelUpdateOp op, StrSlice text,
                                        ProtoVisibility visibility, NetCommand *out_cmd);
// `member_ids`: the other people, any order, no duplicates, not ourselves.
ErrCode net_command_make_open_group_dm(const uint64_t *member_ids, size_t count, NetCommand *out_cmd);
ErrCode net_command_make_guest_invite(uint64_t expires_in_ms, uint32_t max_uses, ProtoGuestKind kind,
                                      const uint64_t *channel_ids, size_t count, NetCommand *out_cmd);
ErrCode net_command_make_sidebar_sync(uint64_t version, ByteSlice blob, NetCommand *out_cmd);
ErrCode net_command_make_doc_op(uint64_t channel_id, uint64_t doc_id, ProtoDocKind kind, uint64_t client_nonce,
                                uint64_t recipient_id, uint32_t key_id, ByteSlice ciphertext, NetCommand *out_cmd);
// Part 21 (v19). Each validates its input as the encoder would.
ErrCode net_command_make_admin(ProtoAdminOp op, uint64_t target_id, uint64_t target2_id, uint32_t value,
                               StrSlice text, NetCommand *out_cmd);
// `sealed`: the decrypted message sealed to the admins (may be empty).
ErrCode net_command_make_report(uint64_t channel_id, uint64_t message_id, ProtoReportReason reason, StrSlice note,
                                ByteSlice sealed, NetCommand *out_cmd);
void net_command_release(NetCommand *cmd);
void net_event_release(NetEvent *evt);

#endif
