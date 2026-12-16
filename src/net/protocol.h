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

// Wire protocol v19 (Part 21) adds workspace roles (USER), channel posting
// policies and managers (CHANNEL), emote deletion (EMOTE), the hub-signed
// compliance policy and SSO descriptor (WORKSPACE_INFO), OIDC sign-in
// (AUTH method SSO), the Admin Console (PACKET_ADMIN and its ADMIN_* answers),
// message reports and moderation notices (documentation/protocol_v19.md).
// Wire protocol v18 (Part 20) extends PACKET_FED envelopes to carry threads,
// edits/deletes, reactions, encrypted attachment references, channel documents,
// multi-channel sync with history scope, and immediate remote identity-key
// rotation notices, and extends Bookmarks Bar DOC_OP items with folders and
// file/canvas targets (documentation/protocol_v18.md).
// Wire protocol v17 (Part 19) adds Group Huddles (drop-in channel/group-DM
// rooms with SFU-style encrypted media relay, pairwise X25519 group media key
// distribution and rotation, huddle threads, screen-share track flag, and
// recording disclosure) (documentation/protocol_v17.md).
// Wire protocol v16 (Part 18) adds multi-attachment E2EE messages (1..10
// attachments + caption), resumable blob uploads (resume_offset + quota
// reporting on BLOB_PUT / BLOB_PUT_READY), and paginated full-history
// backfill (PACKET_BACKFILL_ALL / PACKET_BACKFILL_DONE) for local FTS5
// indexing (documentation/protocol_v16.md).
// Wire protocol v15 (Part 16) adds public/private channels and their
// lifecycle (topic, description, rename, archive, delete), the channel
// browser and self-join, group DMs, guest accounts, an encrypted personal
// sidebar layout and E2EE channel documents (Canvases, Lists and the
// Bookmarks bar) (documentation/protocol_v15.md).
// Wire protocol v14 (Part 15) adds presence (away / do not disturb), rich
// profiles, user groups, password change, account deletion, TOTP 2FA,
// encrypted key backup and device linking (documentation/protocol_v14.md).
// Wire protocol v13 (Part 14A) adds channel pins, ephemeral typing
// indicators and read cursors (documentation/protocol_v13.md).
// Wire protocol v12 (Part 13) adds workspace metadata, invite links and an
// invite code on REGISTER (documentation/protocol_v12.md). It builds on
// wire protocol v8 (Part 7 / wire protocol v2): extends v7 with packed 24-byte
// fixed binary frame headers (payload_len, opcode, flags, channel_id,
// message_id) read directly from socket ring buffers, plus optimistic send
// client_nonce and asynchronous PACKET_MESSAGE_ACK reconciliation (see
// documentation/wire_protocol_v2.md).
// Every function here is pure: no sockets, no allocation, no globals.
// Frame headers are little-endian via explicit alignment-safe readers; packet
// bodies preserve big-endian encoding.

#define PROTO_VERSION              19u
// Part 21 (v19): administration, moderation, compliance and SSO.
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
// What the hub signs about its compliance mode (see proto_policy_signed_bytes).
#define PROTO_POLICY_DOMAIN           "clack-workspace-policy-v1"
#define PROTO_POLICY_DOMAIN_BYTES     25u
#define PROTO_POLICY_SIGNED_MAX_BYTES (PROTO_POLICY_DOMAIN_BYTES + 32u + 1u + PROTO_MAX_WORKSPACE_NAME_BYTES + 1u + 8u)
#define PROTO_HUDDLE_MAX_PARTICIPANTS 16u
#define PROTO_HUDDLE_SEALED_KEY_BYTES 92u
#define PROTO_BACKFILL_MAX_MESSAGES 200u
#define PROTO_RELAY_TOKEN_BYTES    16u
#define PROTO_FRAME_HEADER_BYTES   24u
#define PROTO_MAX_E2EE_BYTES       16384u
// Part 10: one pairwise-sealed Sender Key distribution (SKDM) ciphertext.
#define PROTO_MAX_SENDER_KEY_BYTES 512u
// Hard cap checked BEFORE advancing ring-buffer read pointers or buffering
// payload bytes (CLAUDE.md §1, Part 7 Security Risks).
#define CLACK_MAX_FRAME_SIZE       65536u
// Handshake frame opcodes (outside the PacketType ranges 0x01..0x62).
#define PROTO_OP_HELLO             0x00u
#define PROTO_OP_STREAM_HEADER     0xFEu

// Bit flags carried in ProtoFrameHeader.flags (wire protocol v2).
typedef enum {
    PROTO_FLAG_NONE       = 0x00u,
    PROTO_FLAG_E2EE       = 0x01u,
    PROTO_FLAG_COMPRESSED = 0x02u,
    PROTO_FLAG_EPHEMERAL  = 0x04u,
    PROTO_FLAG_KNOWN_MASK = 0x07u,
} ProtoFrameFlags;

// Packed 24-byte fixed binary frame header decoded with explicit byte readers:
//   [0..3]   uint32_t payload_len  (1..CLACK_MAX_FRAME_SIZE)
//   [4]      uint8_t  opcode       (PacketType or handshake opcode)
//   [5]      uint8_t  flags        (ProtoFrameFlags bitmask)
//   [6..7]   uint16_t reserved     (must be 0)
//   [8..15]  uint64_t channel_id   (routing channel id, or 0)
//   [16..23] uint64_t message_id   (server message id or client_nonce, or 0)
typedef struct {
    uint32_t payload_len;
    uint8_t opcode;
    uint8_t flags;
    uint16_t reserved;
    uint64_t channel_id;
    uint64_t message_id;
} ProtoFrameHeader;
#define PROTO_MAX_TEXT_BYTES       8192u
// Workspace metadata and invites (v12).
#define PROTO_MAX_WORKSPACE_NAME_BYTES 64u
#define PROTO_MAX_SERVER_VERSION_BYTES 32u
// Invite codes share the reset-code alphabet and length (100 random bits).
#define PROTO_INVITE_CODE_CHARS    RESET_CODE_CHARS
#define PROTO_MAX_INVITE_USES      100000u
#define PROTO_MAX_INVITE_TTL_MS    (366ull * 24ull * 60ull * 60ull * 1000ull)
// Scheduled messages & personal bookmark/reminder sync (v13, Part 14B).
#define PROTO_MAX_SCHEDULED_AHEAD_MS  (366ll * 24ll * 60ll * 60ll * 1000ll)
#define PROTO_MAX_BOOKMARK_BLOB_BYTES 32000u
// Part 15 (v14): user groups, TOTP, key backup and device linking.
#define PROTO_MAX_GROUP_MEMBERS       256u
#define PROTO_TOTP_SECRET_BYTES       20u   // RFC 4226 recommends 160 bits.
#define PROTO_TOTP_RECOVERY_CODES     8u    // Each RESET_CODE_CHARS symbols (100 bits).
#define PROTO_TOTP_MAX_CODE           99999999u  // At most 8 digits.
#define PROTO_MAX_KEY_BACKUP_BYTES    1024u
#define PROTO_MAX_DEVICE_LINK_BYTES   512u
#define PROTO_DEVICE_LINK_KEY_BYTES   32u
// Part 16 (v15): channel metadata, group DMs, guests, sidebar and documents.
#define PROTO_MAX_TOPIC_BYTES         250u
#define PROTO_MAX_DESCRIPTION_BYTES   500u
#define PROTO_MIN_GROUP_DM_OTHERS     2u    // A group DM has 3..9 people,
#define PROTO_MAX_GROUP_DM_OTHERS     8u    // the opener included.
#define PROTO_MAX_GUEST_CHANNELS      16u
#define PROTO_MAX_SIDEBAR_BLOB_BYTES  16000u
#define PROTO_MAX_FED_BYTES           20000u  // One signed envelope (an E2EE message + headers).
#define PROTO_MAX_DOC_OP_BYTES        16384u
// Federated (remote) user names are "name@peer": the local part is a user
// name, the peer label 1..15 bytes of [a-z0-9-], 32 bytes in all.
#define PROTO_MAX_PEER_LABEL_BYTES    15u
// User names and channel names share this cap.
#define PROTO_MAX_NAME_BYTES       32u
#define PROTO_KEY_BYTES            32u
// A signed session token (see crypto/auth.h; the layout is opaque here).
#define PROTO_TOKEN_BYTES          73u
// The random token pre-v5 hubs issued: only used to claim such an account.
#define PROTO_LEGACY_TOKEN_BYTES   32u
#define PROTO_IDENTITY_BYTES       32u
#define PROTO_SIGNATURE_BYTES      64u
// Client hello: magic + version + key-exchange key.
#define PROTO_HELLO_BYTES          (4u + 1u + PROTO_KEY_BYTES)
// Hub hello: the same, then its identity key and a signature over the
// key-exchange key, proving the hub holds the identity's secret key.
#define PROTO_HUB_HELLO_BYTES      (PROTO_HELLO_BYTES + PROTO_IDENTITY_BYTES + PROTO_SIGNATURE_BYTES)
#define PROTO_SHA256_BYTES         ATTACH_SHA256_BYTES
// Payload bytes per BLOB_CHUNK / BLOB_DATA packet. Small enough that one
// encrypted packet stays far below the frame cap.
#define PROTO_BLOB_CHUNK_BYTES     32768u
// Attachment on the wire: sha + size + kind + width + height + duration + name.
#define PROTO_ATTACHMENT_MAX_BYTES (PROTO_SHA256_BYTES + 8u + 1u + 2u + 2u + 4u + 1u + ATTACH_MAX_NAME_BYTES)
// BLOB_DATA: type + sha + total + offset + len + data. The largest packet.
#define PROTO_MAX_BLOB_DATA_BYTES  (1u + PROTO_SHA256_BYTES + 8u + 8u + 2u + PROTO_BLOB_CHUNK_BYTES)
#define PROTO_MAX_PACKET_BYTES     PROTO_MAX_BLOB_DATA_BYTES

// Which side may send a packet. Decoders are told which direction they are
// reading, so a client cannot send server-only packets and vice versa.
typedef enum {
    PROTO_DIR_TO_SERVER,
    PROTO_DIR_TO_CLIENT,
} ProtoDirection;

typedef enum {
    // Client -> server
    PACKET_AUTH            = 0x01,  // First packet: token, password, or new account.
    PACKET_CREATE_CHANNEL  = 0x02,
    PACKET_INVITE          = 0x03,  // Add a user (by name) to a channel.
    PACKET_SEND_TEXT       = 0x04,
    PACKET_SYNC            = 0x05,  // Ask for channel messages after an id.
    PACKET_SEND_ATTACHMENT = 0x06,  // Post a blob you uploaded (chat connection).
    PACKET_BLOB_PUT        = 0x07,  // Start an upload (data connection).
    PACKET_BLOB_CHUNK      = 0x08,  // Next piece of the upload (data connection).
    PACKET_BLOB_GET        = 0x09,  // Download a blob (data connection).
    PACKET_REACT           = 0x0A,  // Add or remove your reaction to a message.
    PACKET_EMOTE_ADD       = 0x0B,  // Register an uploaded image as a :name: emote.
    PACKET_SET_PROFILE     = 0x0C,  // Replace your display name, status and bio.
    PACKET_SET_AVATAR      = 0x0D,  // Use an uploaded image as your avatar (or none).
    PACKET_SIGN_OUT        = 0x0E,  // Revoke this connection's session token.
    PACKET_OPEN_DM         = 0x0F,  // Open (or create) the direct messages with a user.
    PACKET_CALL_START      = 0x10,  // Start a voice/video call in a channel or DM (v7).
    PACKET_CALL_ACCEPT     = 0x11,  // Accept an incoming ringing call (v7).
    PACKET_CALL_HANGUP     = 0x12,  // End or decline a call (v7).
    PACKET_CALL_MEDIA_STATE = 0x13, // Report mute/video/speaking state to peer (v7).
    PACKET_PUBLISH_IDENTITY = 0x14, // Publish user's signed Ed25519+X25519 public bundle (v9).
    PACKET_SEND_E2EE        = 0x15, // Send opaque E2EE ciphertext frame (v9).
    PACKET_LEAVE_CHANNEL    = 0x16, // Leave a named channel (v10).
    PACKET_KICK             = 0x17, // Remove a member from a channel you created (v10).
    PACKET_SEND_SENDER_KEY  = 0x18, // Relay a pairwise-sealed Sender Key to one member (v10).
    PACKET_INVITE_LINK_CREATE = 0x19, // Create a workspace invite code (v12).
    PACKET_INVITE_LINK_REVOKE = 0x1A, // Revoke an invite you created (v12).
    PACKET_INVITE_LINK_LIST   = 0x1B, // List the invites you created (v12).
    PACKET_PIN_SET            = 0x1C, // Pin or unpin a message in a channel (v13).
    // TYPING and READ_CURSOR travel both ways (v13): the server->client form
    // adds the user it is about. TYPING always carries PROTO_FLAG_EPHEMERAL.
    PACKET_TYPING             = 0x1D, // Someone is typing in a channel (v13).
    PACKET_READ_CURSOR        = 0x1E, // Read watermark of a (user, channel) (v13).
    PACKET_SCHEDULED_CREATE   = 0x1F, // Queue an E2EE frame for future delivery (v13, Part 14B).
    PACKET_SCHEDULED_CANCEL   = 0x20, // Cancel a pending scheduled message (v13, Part 14B).
    PACKET_SCHEDULED_LIST     = 0x21, // List your pending scheduled messages (v13, Part 14B).
    PACKET_BOOKMARK_SYNC      = 0x22, // Bidirectional encrypted personal Later/Reminders blob (v13, Part 14B).
    // Part 15 (v14). Every one from CHANGE_PASSWORD on travels both ways:
    // the server->client form is the answer (or, for TOTP_VERIFY, the
    // challenge, and for DEVICE_LINK the relay).
    PACKET_SET_PRESENCE       = 0x23, // Manual away / active / do-not-disturb.
    PACKET_USER_GROUP_SET     = 0x24, // Create, replace or delete an @group.
    PACKET_CHANGE_PASSWORD    = 0x25, // Old + new password; answered with a new token.
    PACKET_DELETE_ACCOUNT     = 0x26, // Deactivate your account (password re-entry).
    PACKET_TOTP               = 0x27, // Enroll, confirm or disable TOTP two-factor auth.
    PACKET_TOTP_VERIFY        = 0x28, // Second factor during sign-in (before WELCOME).
    PACKET_KEY_BACKUP         = 0x29, // Store / fetch / delete the sealed identity backup.
    PACKET_DEVICE_LINK        = 0x2A, // SAS device pairing, relayed between your devices.
    // Part 16 (v15).
    PACKET_CHANNEL_LIST_PUBLIC = 0x2B, // Ask for the public channel directory.
    PACKET_CHANNEL_JOIN        = 0x2C, // Join a public channel yourself.
    PACKET_CHANNEL_UPDATE      = 0x2D, // Rename, topic, description, visibility, archive, delete.
    PACKET_OPEN_GROUP_DM       = 0x2E, // Open (or create) a DM with 2..8 other people.
    PACKET_CONVERT_GROUP_DM    = 0x2F, // Turn a group DM into a private channel.
    PACKET_GUEST_INVITE_CREATE = 0x30, // An invite that creates a guest account.
    PACKET_DOC_SYNC            = 0x31, // Ask for a channel's document ops after a seq.
    // SIDEBAR_SYNC and DOC_OP travel both ways: the server->client form
    // adds what the hub stamped (version time; seq, author, time, epoch).
    PACKET_SIDEBAR_SYNC        = 0x32, // Encrypted personal sidebar layout.
    PACKET_DOC_OP              = 0x33, // One encrypted Canvas / List / Bookmarks / key-share op.
    // Hub to hub only (both ways on a federation link): one signed FED_*
    // envelope (net/fed.h). Clients never send it; a hub refuses it from them.
    PACKET_FED                 = 0x34,
    // Part 18 (v16).
    PACKET_BACKFILL_ALL        = 0x35, // Paginated full-history fetch across all joined channels.
    // Part 19 (v17): Group Huddles (HUDDLE_STATE and HUDDLE_KEY are bidirectional).
    PACKET_HUDDLE_START        = 0x36, // Start (or join) a channel/group-DM huddle.
    PACKET_HUDDLE_JOIN         = 0x37, // Join an active huddle by id.
    PACKET_HUDDLE_LEAVE        = 0x38, // Leave an active huddle.
    PACKET_HUDDLE_STATE        = 0x39, // Participant mute/video/speaking/screen/recording state.
    PACKET_HUDDLE_KEY          = 0x3A, // Pairwise-sealed Group Media Key relay.
    // Part 21 (v19): every ADMIN op is authorized on the hub from the
    // session's role; the client's view of its own role is never trusted.
    PACKET_ADMIN               = 0x3B, // One Admin Console request (ProtoAdminOp).
    PACKET_REPORT_MESSAGE      = 0x3C, // Flag a message for the workspace admins.
    // Server -> client
    PACKET_WELCOME         = 0x41,  // Auth accepted (+ newly issued token).
    PACKET_USER            = 0x42,  // Directory entry and presence.
    PACKET_CHANNEL         = 0x43,  // You are a member of this channel.
    PACKET_MEMBER          = 0x44,  // A user is a member of a channel.
    PACKET_MESSAGE         = 0x45,  // One stored chat message.
    PACKET_SYNC_DONE       = 0x46,  // End of one SYNC page.
    PACKET_ERROR           = 0x47,  // A request was refused.
    PACKET_BLOB_PUT_READY  = 0x48,  // Upload accepted; says whether bytes are needed.
    PACKET_BLOB_PUT_DONE   = 0x49,  // Upload stored and its digest verified.
    PACKET_BLOB_DATA       = 0x4A,  // One piece of a download.
    PACKET_BLOB_ERROR      = 0x4B,  // An upload or download was refused.
    PACKET_EMOTE           = 0x4C,  // A custom emote exists (bootstrap and live).
    PACKET_REACTION        = 0x4D,  // A reaction was added or removed.
    PACKET_PROFILE         = 0x4E,  // A user's profile (bootstrap and live).
    PACKET_CALL_RING       = 0x4F,  // Call created / incoming ring with relay info (v7).
    PACKET_CALL_ANSWERED   = 0x50,  // Callee accepted; carries peer key and UDP/relay info (v7).
    PACKET_CALL_ENDED      = 0x51,  // Call ended, declined, timed out or peer disconnected (v7).
    PACKET_CALL_STATE      = 0x52,  // Peer mute/video/speaking update (v7).
    PACKET_MESSAGE_ACK     = 0x53,  // Reconciles optimistic client_nonce -> server message_id (v8).
    PACKET_IDENTITY_KEY    = 0x54,  // User's signed Ed25519+X25519 public bundle (v9).
    PACKET_E2EE_MESSAGE    = 0x55,  // Stored/fanned-out opaque E2EE ciphertext message (v9).
    PACKET_MEMBER_LEFT     = 0x56,  // A user left or was removed from a channel (v10).
    PACKET_SENDER_KEY      = 0x57,  // A pairwise-sealed Sender Key addressed to you (v10).
    PACKET_WORKSPACE_INFO  = 0x58,  // Workspace name, policy, features; sent once secured (v12).
    PACKET_INVITE_LINK     = 0x59,  // One invite (created: carries its code once; listed: never) (v12).
    PACKET_INVITE_LINK_LIST_DONE = 0x5A,  // End of an INVITE_LINK_LIST answer (v12).
    PACKET_PIN_UPDATE      = 0x5B,  // A message was pinned or unpinned (bootstrap and live) (v13).
    PACKET_SCHEDULED_ITEM  = 0x5C,  // Metadata for a scheduled message (pending/delivered/cancelled) (v13, Part 14B).
    PACKET_SCHEDULED_LIST_DONE = 0x5D, // End of a SCHEDULED_LIST answer (v13, Part 14B).
    PACKET_USER_GROUP      = 0x5E,  // An @group's name and members (bootstrap and live) (v14).
    PACKET_CHANNEL_DIRECTORY = 0x5F, // One public channel (answer to CHANNEL_LIST_PUBLIC) (v15).
    PACKET_CHANNEL_LIST_DONE = 0x60, // End of a CHANNEL_LIST_PUBLIC answer (v15).
    PACKET_CHANNEL_REMOVED   = 0x61, // A channel you were in was deleted (v15).
    PACKET_DOC_SYNC_DONE     = 0x62, // End of one DOC_SYNC page (v15).
    PACKET_BACKFILL_DONE     = 0x63, // End of one BACKFILL_ALL page with next cursor (v16).
    PACKET_HUDDLE_PARTICIPANTS = 0x64, // Active huddle snapshot & per-receiver UDP relay token (v17).
    // Part 21 (v19): Admin Console answers (only ever sent to Owners/Admins,
    // except ADMIN_RESULT, which answers whoever asked) and moderation.
    PACKET_ADMIN_RESULT    = 0x65,  // Outcome of one PACKET_ADMIN or REPORT_MESSAGE.
    PACKET_ADMIN_USER      = 0x66,  // One account as the admin sees it.
    PACKET_ADMIN_AUDIT     = 0x67,  // One hash-chained audit log entry.
    PACKET_ADMIN_REPORT    = 0x68,  // One moderation queue entry.
    PACKET_ADMIN_STATS     = 0x69,  // Storage, quota and retention dashboard.
    PACKET_ADMIN_LIST_DONE = 0x6A,  // End of a listing (users, channels, audit, reports).
    PACKET_MODERATION      = 0x6B,  // A message was removed by an admin, or a warning.
} PacketType;

// Part 21 (v19): workspace roles. OWNER, ADMIN and MEMBER are stored on the
// hub; the two guest roles follow the account's guest kind (Part 16).
typedef enum {
    PROTO_ROLE_MEMBER       = 0,
    PROTO_ROLE_ADMIN        = 1,
    PROTO_ROLE_OWNER        = 2,
    PROTO_ROLE_MULTI_GUEST  = 3,
    PROTO_ROLE_SINGLE_GUEST = 4,
} ProtoRole;

// Who may post top-level messages in a channel (v19).
typedef enum {
    PROTO_POST_EVERYONE             = 0,
    PROTO_POST_MANAGERS             = 1,  // Announcement-only: managers, admins, owners.
    PROTO_POST_MANAGERS_THREADS_OPEN = 2, // As MANAGERS, but anyone may reply in threads.
} ProtoPostingPolicy;

// Who may add workspace emotes (v19).
typedef enum {
    PROTO_EMOJI_POLICY_EVERYONE = 0,
    PROTO_EMOJI_POLICY_ADMINS   = 1,
} ProtoEmojiPolicy;

// WORKSPACE_INFO compliance flags (v19). Zero is pure zero-knowledge E2EE.
// Any other value means an organization can recover content: clients show a
// permanent shield badge and refuse to hide it.
typedef enum {
    PROTO_COMPLIANCE_LEGAL_HOLD = 0x01u,  // Legal hold / eDiscovery is enabled.
    PROTO_COMPLIANCE_EKM        = 0x02u,  // Org-held escrow / KMS key (Enterprise Key Management).
    PROTO_COMPLIANCE_MASK       = 0x03u,
} ProtoComplianceFlags;

#define PROTO_MAX_RETENTION_DAYS     36500u
#define PROTO_RETENTION_KEEP_FOREVER 0xFFFFFFFFu

// What a PACKET_ADMIN asks for. Values are part of the wire format.
typedef enum {
    PROTO_ADMIN_LIST_USERS        = 1,  // text: name prefix; target_id: after this id.
    PROTO_ADMIN_SET_ROLE          = 2,  // target_id user, value ProtoRole (MEMBER/ADMIN/OWNER).
    PROTO_ADMIN_DEACTIVATE        = 3,  // Ban hub-wide: sign out, leave channels, no sign-in.
    PROTO_ADMIN_REACTIVATE        = 4,
    PROTO_ADMIN_RESET_CODE        = 5,  // Answer text: a one-time password reset code. SECRET.
    PROTO_ADMIN_REVOKE_SESSIONS   = 6,
    PROTO_ADMIN_CHANNEL_POSTING   = 7,  // target_id channel, value ProtoPostingPolicy.
    PROTO_ADMIN_CHANNEL_MANAGER   = 8,  // target_id channel, target2_id user, value 1 add / 0 remove.
    PROTO_ADMIN_CHANNEL_ARCHIVE   = 9,  // target_id channel, value 1 archive / 0 unarchive.
    PROTO_ADMIN_CHANNEL_DELETE    = 10, // target_id channel.
    PROTO_ADMIN_LIST_CHANNELS     = 11, // Every public, private and archived #channel (CHANNEL_DIRECTORY).
    PROTO_ADMIN_EMOTE_DELETE      = 12, // target_id emote.
    PROTO_ADMIN_EMOTE_RENAME      = 13, // target_id emote, text: the new name.
    PROTO_ADMIN_SET_EMOJI_POLICY  = 14, // value ProtoEmojiPolicy.
    // target_id channel (0 = workspace). value: days to keep, at most
    // PROTO_MAX_RETENTION_DAYS. 0 = workspace: keep forever / channel: follow
    // the workspace rule. PROTO_RETENTION_KEEP_FOREVER: this channel never expires.
    PROTO_ADMIN_SET_RETENTION     = 15,
    PROTO_ADMIN_AUDIT_QUERY       = 16, // target_id: before this entry (0 = newest), value: limit.
    PROTO_ADMIN_REPORT_LIST       = 17, // value 1: include resolved reports.
    PROTO_ADMIN_REPORT_RESOLVE    = 18, // target_id report, value ProtoReportAction, text: note.
    PROTO_ADMIN_STORAGE_STATS     = 19, // Answered with ADMIN_STATS.
    PROTO_ADMIN_RUN_RETENTION     = 20, // Run retention and blob GC now.
    PROTO_ADMIN_EXPORT            = 21, // target_id user (0 = whole workspace) -> export directory.
    PROTO_ADMIN_SET_QUOTA         = 22, // target_id user (0 = default), value MiB (0 = default).
    PROTO_ADMIN_BARRIER_SET       = 23, // target_id, target2_id: user groups; value 1 set / 0 clear.
    PROTO_ADMIN_LIST_BARRIERS     = 24, // Answered with ADMIN_RESULT rows (target_id, value = group b).
    PROTO_ADMIN_OP_MAX            = 24,
} ProtoAdminOp;

// ADMIN_USER flags (v19).
typedef enum {
    PROTO_ADMIN_USER_DEACTIVATED = 0x01u,  // Deleted by its owner (permanent).
    PROTO_ADMIN_USER_BANNED      = 0x02u,  // Deactivated by an admin (reversible).
    PROTO_ADMIN_USER_TOTP        = 0x04u,  // Two-factor authentication is on.
    PROTO_ADMIN_USER_REMOTE      = 0x08u,  // A federated person.
    PROTO_ADMIN_USER_SSO         = 0x10u,  // Signs in through the identity provider.
    PROTO_ADMIN_USER_FLAGS_MASK  = 0x1Fu,
} ProtoAdminUserFlags;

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

// What an admin does with a report (v19).
typedef enum {
    PROTO_REPORT_DISMISS        = 1,
    PROTO_REPORT_DELETE_MESSAGE = 2,
    PROTO_REPORT_WARN           = 3,  // The author gets a MODERATION warning with the note.
    PROTO_REPORT_KICK           = 4,  // The author is removed from the channel.
    PROTO_REPORT_BAN            = 5,  // The author is deactivated hub-wide.
} ProtoReportAction;

typedef enum {
    PROTO_MODERATION_MESSAGE_REMOVED = 1,
    PROTO_MODERATION_WARNING         = 2,
} ProtoModerationKind;

// Part 19 (v17): Huddle participant state flags (wire bitmask).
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

// Presence (v14). Values are part of the wire format. OFFLINE is only ever
// sent by the hub: a client sets ONLINE, AWAY or DND.
typedef enum {
    PROTO_PRESENCE_OFFLINE = 0,
    PROTO_PRESENCE_ONLINE  = 1,
    PROTO_PRESENCE_AWAY    = 2,
    PROTO_PRESENCE_DND     = 3,
} ProtoPresence;

// USER flags (v14).
typedef enum {
    PROTO_USER_DEACTIVATED = 0x01u,  // The account was deleted; its name stays reserved.
    PROTO_USER_GUEST       = 0x02u,  // v15: a single- or multi-channel guest.
    PROTO_USER_REMOTE      = 0x04u,  // v15: lives on a federated hub ("name@peer").
} ProtoUserFlags;

// WELCOME account flags (v14): what this account already has on the hub.
typedef enum {
    PROTO_ACCOUNT_HAS_IDENTITY   = 0x01u,  // An E2EE identity is published (link, do not replace).
    PROTO_ACCOUNT_TOTP_ENABLED   = 0x02u,
    PROTO_ACCOUNT_HAS_KEY_BACKUP = 0x04u,
    PROTO_ACCOUNT_GUEST          = 0x08u,  // v15: a guest; most workspace actions are refused.
} ProtoAccountFlags;

typedef enum {
    PROTO_TOTP_BEGIN   = 0,  // Password -> a fresh pending secret.
    PROTO_TOTP_CONFIRM = 1,  // First code from the authenticator -> enabled + recovery codes.
    PROTO_TOTP_DISABLE = 2,  // Password + a current code -> disabled.
} ProtoTotpAction;

typedef enum {
    PROTO_TOTP_STATE_PENDING  = 0,  // Carries the secret to show as a QR code.
    PROTO_TOTP_STATE_ENABLED  = 1,  // Carries the one-time recovery codes.
    PROTO_TOTP_STATE_DISABLED = 2,
} ProtoTotpState;

typedef enum {
    PROTO_KEY_BACKUP_PUT    = 0,
    PROTO_KEY_BACKUP_GET    = 1,
    PROTO_KEY_BACKUP_DELETE = 2,
} ProtoKeyBackupOp;

// SAS device pairing steps (documentation/protocol_v14.md section 6).
typedef enum {
    PROTO_LINK_REQUEST = 1,  // New device: commitment H(pk_new).
    PROTO_LINK_OFFER   = 2,  // Existing device: pk_old.
    PROTO_LINK_REVEAL  = 3,  // New device: pk_new.
    PROTO_LINK_PAYLOAD = 4,  // Existing device: identity sealed under the SAS key.
    PROTO_LINK_CANCEL  = 5,
} ProtoDeviceLinkStep;

// Status values carried by PACKET_SCHEDULED_ITEM (v13, Part 14B).
typedef enum {
    PROTO_SCHED_PENDING   = 0,
    PROTO_SCHED_DELIVERED = 1,
    PROTO_SCHED_CANCELLED = 2,
} ProtoScheduledStatus;

// Who may create an account on the hub (v12). Values are part of the wire
// format. The hub library's zero value is OPEN (explicit tests); the shipped
// clack_server binary defaults to INVITE_ONLY (server/config.c).
typedef enum {
    PROTO_REGISTRATION_OPEN        = 0,
    PROTO_REGISTRATION_INVITE_ONLY = 1,
    PROTO_REGISTRATION_CLOSED      = 2,
} ProtoRegistration;

// WORKSPACE_INFO feature bits (v12). Unknown bits are ignored by clients.
typedef enum {
    PROTO_FEATURE_E2EE    = 0x01u,
    PROTO_FEATURE_CALLS   = 0x02u,
    PROTO_FEATURE_TLS     = 0x04u,  // The hub also listens with native TLS 1.3.
    PROTO_FEATURE_INVITES = 0x08u,  // Members may create invite links in-app.
    PROTO_FEATURE_TOTP    = 0x10u,  // v14: the hub can verify TOTP codes (2FA).
    PROTO_FEATURE_FEDERATION = 0x20u,  // v15: shared channels with other hubs exist.
    PROTO_FEATURE_ADMIN      = 0x40u,  // v19: the Admin Console and message reports.
    PROTO_FEATURE_SSO        = 0x80u,  // v19: OIDC sign-in (the descriptor is in WORKSPACE_INFO).
    PROTO_FEATURE_PASSWORDS_OFF = 0x100u,  // v19: SSO only; password sign-in is refused.
} ProtoFeature;

// Why a call ended. Values are part of the wire format.
typedef enum {
    PROTO_CALL_END_NORMAL   = 0,  // User hung up.
    PROTO_CALL_END_DECLINED = 1,  // Callee declined the ring.
    PROTO_CALL_END_BUSY     = 2,  // Callee already on another call.
    PROTO_CALL_END_TIMEOUT  = 3,  // Unanswered ring timed out.
    PROTO_CALL_END_DROPPED  = 4,  // Peer disconnected from hub.
} ProtoCallEndReason;

// What a CHANNEL packet describes. Values are part of the wire format.
typedef enum {
    PROTO_CHANNEL_NAMED    = 0,  // A #channel: has a name, members are invited (or join, if public).
    PROTO_CHANNEL_DM       = 1,  // Direct messages: no name, exactly the two users it names.
    PROTO_CHANNEL_GROUP_DM = 2,  // v15: no name, 3..9 fixed members (MEMBER packets).
} ProtoChannelKind;

// v15. Group DMs and DMs are always private.
typedef enum {
    PROTO_VISIBILITY_PUBLIC  = 0,  // Listed in the channel browser; anyone (but guests) may join.
    PROTO_VISIBILITY_PRIVATE = 1,  // Invite only; the lock icon.
} ProtoVisibility;

// CHANNEL / CHANNEL_DIRECTORY flags (v15).
typedef enum {
    PROTO_CHANNEL_ARCHIVED   = 0x01u,  // Read-only: history stays, nothing new is accepted.
    PROTO_CHANNEL_SHARED     = 0x02u,  // Bridged with a federated hub (crypto_id is set).
    PROTO_CHANNEL_FLAGS_MASK = 0x03u,
} ProtoChannelFlags;

// What a CHANNEL_UPDATE changes (v15). Values are part of the wire format.
typedef enum {
    PROTO_CHUPD_RENAME      = 1,  // Creator: text is the new name.
    PROTO_CHUPD_TOPIC       = 2,  // Any member: text is the topic (may be empty).
    PROTO_CHUPD_DESCRIPTION = 3,  // Any member: text is the description (may be empty).
    PROTO_CHUPD_VISIBILITY  = 4,  // Creator: public <-> private.
    PROTO_CHUPD_ARCHIVE     = 5,  // Creator.
    PROTO_CHUPD_UNARCHIVE   = 6,  // Creator.
    PROTO_CHUPD_DELETE      = 7,  // Creator: removes it for everyone.
} ProtoChannelUpdateOp;

// Guest accounts (v15).
typedef enum {
    PROTO_GUEST_NONE   = 0,
    PROTO_GUEST_SINGLE = 1,  // Exactly one channel, forever.
    PROTO_GUEST_MULTI  = 2,  // The invite's channels, plus any a channel creator adds.
} ProtoGuestKind;

// What a DOC_OP belongs to (v15). Every kind shares one per-channel log.
typedef enum {
    PROTO_DOC_KEYS      = 0,  // A document key, sealed for one member (doc_id 0, recipient set).
    PROTO_DOC_CANVAS    = 1,
    PROTO_DOC_LIST      = 2,
    PROTO_DOC_BOOKMARKS = 3,  // The channel's bookmarks bar (one per channel).
} ProtoDocKind;

// Operation carried by an E2EE message envelope (protocol v11, Part 12).
// Values are part of the wire format and bound into AEAD AAD.
typedef enum {
    PROTO_MSG_POST   = 0,  // New post or thread reply (optional parent_id + broadcast).
    PROTO_MSG_EDIT   = 1,  // Author edit replacing target_message_id's body.
    PROTO_MSG_DELETE = 2,  // Author deletion tombstone for target_message_id.
} ProtoMsgKind;

// What an authenticated connection is for. A user's chat connection carries
// everything except blob bytes; a data connection carries ONLY blob packets,
// so a large transfer never delays chat messages (separate TCP stream).
typedef enum {
    PROTO_AUTH_CHAT = 0,
    PROTO_AUTH_DATA = 1,  // Requires a session token (PROTO_AUTH_TOKEN).
} ProtoAuthPurpose;

// How an AUTH proves who it is.
typedef enum {
    PROTO_AUTH_TOKEN    = 0,  // A session token from an earlier WELCOME.
    PROTO_AUTH_LOGIN    = 1,  // The account's password.
    // Create an account with this password. With a legacy token it instead
    // sets the first password of a pre-v5 account the token belongs to.
    PROTO_AUTH_REGISTER = 2,
    // Choose a new password with a one-time reset code from the hub's
    // operator (v6). Revokes every other session of the account.
    PROTO_AUTH_RESET    = 3,
    // v19: an OpenID Connect ID token from the workspace's identity provider,
    // with the nonce the client put in its authorization request. The name
    // is only used when the hub provisions a new account.
    PROTO_AUTH_SSO      = 4,
} ProtoAuthMethod;

// Refusal reasons carried by PACKET_ERROR. Values are part of the wire format
// and must never be renumbered.
typedef enum {
    PROTO_ERR_NAME_TAKEN     = 1,  // REGISTER for a name that exists.
    PROTO_ERR_AUTH_FAILED    = 2,  // Wrong password, or a bad/revoked token.
    PROTO_ERR_FORBIDDEN      = 3,  // Not a member (or no such channel: same reply).
    PROTO_ERR_NO_SUCH_USER   = 4,  // INVITE target does not exist.
    PROTO_ERR_CHANNEL_EXISTS = 5,
    PROTO_ERR_RATE_LIMITED   = 6,
    PROTO_ERR_LIMIT_REACHED  = 7,  // Server capacity (users, channels...).
    PROTO_ERR_BLOB_INVALID   = 8,  // Digest/size mismatch or out-of-order chunk.
    PROTO_ERR_TOO_LARGE      = 9,  // Blob over ATTACH_MAX_BYTES.
    PROTO_ERR_BUSY           = 10, // One upload and one download per connection.
    PROTO_ERR_NO_SUCH_BLOB   = 11, // Unknown, or not visible to you (same reply).
    PROTO_ERR_UNKNOWN_EMOJI  = 12, // Reaction name is no standard emoji or emote.
    PROTO_ERR_EMOTE_EXISTS   = 13, // Emote name already registered.
    PROTO_ERR_SESSION_EXPIRED = 14, // Authentic token past its expiry.
    PROTO_ERR_BAD_IMAGE      = 15, // Avatar source is no image we decode.
    PROTO_ERR_CALL_BUSY      = 16, // Caller or callee is already in a call.
    PROTO_ERR_NO_SUCH_CALL   = 17, // Call id unknown or already ended.
    PROTO_ERR_PEER_OFFLINE   = 18, // Target user is not currently online.
    PROTO_ERR_INVALID_INVITE = 19, // v12: unknown, expired, used-up or revoked invite code.
    PROTO_ERR_REGISTRATION_CLOSED = 20, // v12: the hub accepts no new accounts.
    PROTO_ERR_ARCHIVED       = 21, // v15: the channel is archived (read-only).
    PROTO_ERR_ACCOUNT_DISABLED  = 22, // v19: an admin deactivated this account.
    PROTO_ERR_POSTING_RESTRICTED = 23, // v19: only channel managers may post here.
    PROTO_ERR_INFO_BARRIER   = 24, // v19: an information barrier separates these people.
} ProtoError;

// Decoded packets hold slices that point INTO the decoded buffer; copy them
// before the buffer is reused. Ids are never 0 (0 means "none").
typedef struct {
    PacketType type;
    union {
        struct {
            StrSlice name;
            ProtoAuthPurpose purpose;  // DATA allows only PROTO_AUTH_TOKEN.
            ProtoAuthMethod method;
            uint8_t token[PROTO_TOKEN_BYTES];  // TOKEN only. SECRET.
            StrSlice password;                 // LOGIN/REGISTER/RESET (the new one). SECRET.
            bool has_legacy_token;             // REGISTER only.
            uint8_t legacy_token[PROTO_LEGACY_TOKEN_BYTES];
            char reset_code[RESET_CODE_CHARS]; // RESET only: canonical, not NUL-terminated. SECRET.
            // v12, REGISTER only: a workspace invite code (canonical). SECRET.
            bool has_invite;
            char invite_code[PROTO_INVITE_CODE_CHARS];
            // v19, SSO only: the OIDC nonce (printable ASCII) and ID token
            // (a compact JWS). The token is verified by the hub, not here. SECRET.
            StrSlice sso_nonce;
            ByteSlice id_token;
        } auth;
        struct {
            StrSlice display_name;  // profile_display_name_is_valid; may be empty.
            StrSlice status;
            StrSlice bio;
            ProfileExtras extras;   // v14.
        } set_profile;
        struct {
            bool has_avatar;  // false: remove the avatar.
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t size;    // 1..AVATAR_MAX_SOURCE_BYTES
        } set_avatar;
        struct {
            uint64_t user_id;
            uint64_t revision;  // Per user, strictly increasing.
            StrSlice display_name;
            StrSlice status;
            StrSlice bio;
            AvatarPair avatar;
            ProfileExtras extras;   // v14.
        } profile;
        struct {
            StrSlice name;
            ProtoVisibility visibility;  // v15.
        } create_channel;
        struct {
            uint64_t channel_id;
            StrSlice user_name;
        } invite;
        struct {
            uint64_t channel_id;
            uint64_t client_nonce;  // 0 = no optimistic ACK requested; non-zero echoed in MESSAGE_ACK.
            StrSlice text;
        } send_text;
        struct {
            uint64_t channel_id;
            uint64_t after_id;  // 0 = from the beginning.
            // Reaction changes already seen in this channel (0 = none).
            uint64_t after_reaction_seq;
        } sync;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            StrSlice name;  // emoji_name_is_valid: a shortcode or emote name.
            bool is_add;    // false = remove.
        } react;
        struct {
            StrSlice name;  // emote_name_is_valid.
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t size;  // 1..EMOTE_MAX_BYTES
        } emote_add;
        struct {
            uint64_t emote_id;
            uint64_t creator_id;
            StrSlice name;
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t size;
            bool is_deleted;  // v19: an admin removed it (the name is free again).
        } emote;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            uint64_t user_id;
            uint64_t seq;   // Per-hub, strictly increasing: dedupe and sync watermark.
            StrSlice name;
            bool is_active; // false: the user removed it.
        } reaction;
        struct {
            uint64_t user_id;
            bool has_token;  // After a LOGIN or REGISTER: the new session token.
            uint8_t token[PROTO_TOKEN_BYTES];
            uint8_t account_flags;  // v14: ProtoAccountFlags.
        } welcome;
        struct {
            uint64_t user_id;
            ProtoPresence presence;  // v14 (was a bool).
            bool is_deactivated;     // v14.
            bool is_guest;           // v15.
            bool is_remote;          // v15: name is proto_remote_user_name_is_valid.
            StrSlice name;
            // v15: the id E2EE binds in shared (federated) channels; the
            // same on every hub that knows this user. Never 0.
            uint64_t global_id;
            ProtoRole role;          // v19.
        } user;
        struct {
            uint64_t channel_id;
            ProtoChannelKind kind;
            StrSlice name;  // PROTO_CHANNEL_NAMED only.
            // PROTO_CHANNEL_DM only: the two users, lower id first. Equal
            // ids are a user's notes to self.
            uint64_t dm_user_ids[2];
            // v15 tail. DMs and group DMs are PRIVATE without topic or
            // description.
            ProtoVisibility visibility;
            uint8_t flags;            // ProtoChannelFlags.
            uint64_t creator_id;      // 0 = the server (#general).
            StrSlice topic;           // proto_topic_is_valid.
            StrSlice description;     // proto_description_is_valid.
            uint64_t docs_rev;        // Highest document op seq (0 = none).
            uint32_t member_epoch;    // Bumped whenever someone leaves or is removed.
            uint64_t crypto_id;       // SHARED only: the id E2EE binds (else 0).
            // v19 tail: who may post, and the channel's managers (ascending).
            ProtoPostingPolicy posting_policy;
            uint8_t manager_count;    // 0..PROTO_MAX_CHANNEL_MANAGERS.
            uint64_t manager_ids[PROTO_MAX_CHANNEL_MANAGERS];
        } channel;
        struct {
            uint64_t user_id;  // Who to talk to (may be yourself).
        } open_dm;
        struct {
            uint64_t channel_id;
            uint64_t user_id;
        } member;
        struct {
            uint64_t channel_id;
            StrSlice text;  // Caption; may be empty.
            Attachment attachment;
        } send_attachment;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t size;
            uint64_t resume_offset;  // v16: 0 for fresh/probe, or last verified byte offset.
        } blob_put;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t offset;
            ByteSlice data;  // 1..PROTO_BLOB_CHUNK_BYTES
        } blob_chunk;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
        } blob_get;
        struct {
            uint64_t message_id;
            uint64_t channel_id;
            uint64_t author_id;
            int64_t sent_at_ms;  // Server clock.
            StrSlice text;       // May be empty only when has_attachment.
            bool has_attachment;
            Attachment attachment;
        } message;
        struct {
            uint64_t channel_id;
            uint64_t up_to_id;  // Last id in this page (or the request's after_id).
            uint64_t up_to_reaction_seq;  // Reactions sent up to here.
            bool has_more;
        } sync_done;
        struct {
            ProtoError code;
            uint64_t channel_id;  // Context; 0 when not channel-related.
        } error;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            bool need_data;          // false: the hub already holds it for you.
            uint64_t resume_offset;  // v16: byte offset the hub expects the next BLOB_CHUNK at.
            uint64_t quota_used_bytes;  // v16: user's stored bytes on this hub.
            uint64_t quota_limit_bytes; // v16: user's configured byte quota (0 = unlimited).
        } blob_put_ready;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
        } blob_put_done;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            uint64_t total;   // Whole blob size (1..ATTACH_MAX_BYTES).
            uint64_t offset;  // offset + data.len <= total.
            ByteSlice data;
        } blob_data;
        struct {
            uint8_t sha256[PROTO_SHA256_BYTES];
            ProtoError code;
        } blob_error;
        // Part 6 (v7): call signaling.
        struct {
            uint64_t channel_id;
            bool want_video;
            bool relay_only;  // Privacy mode: hide IP; hub relays encrypted UDP.
            uint8_t media_pubkey[PROTO_KEY_BYTES];
            uint32_t local_ip_be;  // 0 when relay_only.
            uint16_t udp_port;     // 0 when relay_only.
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
            uint32_t peer_ip_be;      // 0 when either side requires relay_only.
            uint16_t peer_udp_port;   // 0 when either side requires relay_only.
            uint16_t relay_udp_port;  // Hub UDP relay port.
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
            uint64_t by_user_id;  // 0 when ended by the hub (timeout/disconnect).
            ProtoCallEndReason reason;
        } call_ended;
        struct {
            uint64_t call_id;
            uint64_t user_id;
            bool is_muted;
            bool has_video;
            bool is_speaking;
        } call_state;
        // Part 7 (v8): async ACK for optimistic local send.
        struct {
            uint64_t channel_id;
            uint64_t client_nonce;  // Non-zero nonce from SEND_TEXT.
            uint64_t message_id;    // Server-assigned authoritative message id.
            int64_t sent_at_ms;     // Server clock.
        } message_ack;
        // Part 9 (v9): E2EE identity directory & opaque ciphertext messages.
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
            uint64_t client_nonce;  // 0 = no ACK; non-zero echoed in MESSAGE_ACK.
            ProtoMsgKind msg_kind;  // v11: POST, EDIT, or DELETE.
            uint64_t parent_id;     // v11: 0 = top-level; non-zero = thread reply (POST only).
            uint64_t target_message_id;  // v11: non-zero for EDIT/DELETE; 0 for POST.
            bool broadcast_to_channel;   // v11: "Also send to #channel" (POST reply only).
            bool has_blob;
            uint8_t blob_sha256[PROTO_SHA256_BYTES];
            uint64_t blob_size;     // 1..ATTACH_MAX_BYTES when has_blob.
            // v16: optional additional attachments [1..extra_blob_count] (up to 9).
            uint8_t extra_blob_count;
            uint8_t extra_blob_sha256[ATTACH_MAX_PER_MESSAGE - 1u][PROTO_SHA256_BYTES];
            uint64_t extra_blob_size[ATTACH_MAX_PER_MESSAGE - 1u];
            ByteSlice ciphertext;   // 1..PROTO_MAX_E2EE_BYTES opaque bytes.
        } send_e2ee;
        struct {
            uint64_t message_id;
            uint64_t channel_id;
            uint64_t author_id;
            int64_t sent_at_ms;
            ProtoMsgKind msg_kind;  // v11: POST, EDIT, or DELETE.
            uint64_t parent_id;
            uint64_t target_message_id;
            bool broadcast_to_channel;
            bool has_blob;
            uint8_t blob_sha256[PROTO_SHA256_BYTES];
            uint64_t blob_size;
            uint8_t extra_blob_count;
            uint8_t extra_blob_sha256[ATTACH_MAX_PER_MESSAGE - 1u][PROTO_SHA256_BYTES];
            uint64_t extra_blob_size[ATTACH_MAX_PER_MESSAGE - 1u];
            ByteSlice ciphertext;   // 1..PROTO_MAX_E2EE_BYTES opaque bytes.
        } e2ee_message;
        // Part 10 (v10): membership removal and Sender Key distribution.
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
            uint32_t epoch;         // Non-zero; must match the epoch sealed inside.
            ByteSlice ciphertext;   // 1..PROTO_MAX_SENDER_KEY_BYTES opaque bytes.
        } send_sender_key;
        struct {
            uint64_t channel_id;
            uint64_t user_id;
            uint64_t by_user_id;    // 0 when the user left on their own.
        } member_left;
        struct {
            uint64_t channel_id;
            uint64_t sender_id;
            uint32_t epoch;
            ByteSlice ciphertext;   // 1..PROTO_MAX_SENDER_KEY_BYTES opaque bytes.
        } sender_key;
        // Part 13 (v12): workspace metadata and invite links.
        struct {
            uint64_t expires_in_ms;  // 0 = never; else 1..PROTO_MAX_INVITE_TTL_MS.
            uint32_t max_uses;       // 0 = unlimited; else 1..PROTO_MAX_INVITE_USES.
        } invite_link_create;
        struct {
            uint64_t invite_id;
        } invite_link_revoke;
        struct {
            StrSlice name;            // proto_workspace_name_is_valid.
            bool has_icon;
            uint8_t icon_sha256[PROTO_SHA256_BYTES];
            uint64_t icon_size;       // 1..AVATAR_MAX_SOURCE_BYTES when has_icon.
            StrSlice server_version;  // proto_server_version_is_valid.
            ProtoRegistration registration;
            uint32_t features;        // ProtoFeature bits.
            // v14: admin-defined profile field labels (profile_field_label_is_valid).
            uint8_t profile_field_count;
            StrSlice profile_fields[PROFILE_MAX_CUSTOM_FIELDS];
            // v19: the compliance mode, signed by the hub's identity key over
            // proto_policy_signed_bytes (clients verify it against the pin).
            uint8_t compliance_flags;     // ProtoComplianceFlags.
            ProtoEmojiPolicy emoji_policy;
            int64_t policy_issued_at_ms;
            uint8_t policy_signature[PROTO_SIGNATURE_BYTES];
            // v19: where the client starts an OIDC sign-in (https URLs).
            bool has_sso;
            StrSlice sso_authorize_url;
            StrSlice sso_token_url;
            StrSlice sso_client_id;
        } workspace_info;
        struct {
            uint64_t invite_id;
            uint64_t creator_id;      // 0 = created by the operator (CLI).
            int64_t created_at_ms;
            int64_t expires_at_ms;    // 0 = never.
            uint32_t max_uses;        // 0 = unlimited.
            uint32_t uses_count;
            bool is_revoked;
            bool has_code;            // Only in the answer to CREATE. SECRET.
            char code[PROTO_INVITE_CODE_CHARS];
        } invite_link;
        struct {
            uint32_t count;
        } invite_link_list_done;
        // Part 14A (v13): pins, typing and read cursors.
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            bool is_pinned;
        } pin_set;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            uint64_t pinned_by;      // Who pinned (or unpinned) it.
            int64_t pinned_at_ms;    // Hub clock.
            bool is_pinned;
        } pin_update;
        struct {
            uint64_t channel_id;
            uint64_t user_id;        // 0 on the wire to the server; non-zero to clients.
        } typing;
        struct {
            uint64_t channel_id;
            uint64_t last_read_message_id;  // 0 = nothing read. May move backward.
            bool share_receipt;      // To server only: show this cursor to members.
            uint64_t user_id;        // 0 to the server; non-zero to clients.
            int64_t read_at_ms;      // To clients only (hub clock).
        } read_cursor;
        // Part 14B (v13): scheduled messages and encrypted personal bookmark/reminder sync.
        struct {
            uint64_t channel_id;
            int64_t deliver_at_ms;
            uint64_t parent_id;
            bool broadcast_to_channel;
            bool has_blob;
            uint8_t blob_sha256[PROTO_SHA256_BYTES];
            uint64_t blob_size;
            ByteSlice ciphertext;   // 1..PROTO_MAX_E2EE_BYTES opaque bytes.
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
            bool is_from_server;     // False: client->server layout; true: server->client layout.
            uint64_t version;        // >= 1.
            int64_t updated_at_ms;   // Server->client only (hub clock).
            ByteSlice blob;          // 1..PROTO_MAX_BOOKMARK_BLOB_BYTES opaque ciphertext.
        } bookmark_sync;
        // Part 15 (v14).
        struct {
            ProtoPresence presence;  // ONLINE, AWAY or DND.
        } set_presence;
        struct {
            uint64_t group_id;       // 0 = create.
            bool is_delete;          // Then name and members are empty.
            StrSlice name;           // proto_group_name_is_valid.
            // count * 8 bytes of big-endian user ids, strictly increasing
            // (read with proto_ids_at). 1..PROTO_MAX_GROUP_MEMBERS ids.
            ByteSlice member_ids;
        } user_group_set;
        struct {
            uint64_t group_id;
            uint64_t creator_id;
            StrSlice name;
            bool is_deleted;         // Then member_ids is empty.
            ByteSlice member_ids;    // As in user_group_set.
        } user_group;
        struct {
            bool is_from_server;
            StrSlice old_password;   // To server. SECRET.
            StrSlice new_password;   // To server. SECRET.
            uint8_t token[PROTO_TOKEN_BYTES];  // To client: the new session. SECRET.
        } change_password;
        struct {
            bool is_from_server;     // To client: done; the hub closes the link next.
            StrSlice password;       // To server. SECRET.
        } delete_account;
        struct {
            bool is_from_server;
            ProtoTotpAction action;  // To server.
            StrSlice password;       // To server: BEGIN and DISABLE. SECRET.
            uint32_t code;           // To server: CONFIRM and DISABLE.
            ProtoTotpState state;    // To client.
            uint8_t secret[PROTO_TOTP_SECRET_BYTES];  // To client, PENDING. SECRET.
            uint8_t recovery_count;  // To client, ENABLED: 0..PROTO_TOTP_RECOVERY_CODES.
            char recovery_codes[PROTO_TOTP_RECOVERY_CODES][RESET_CODE_CHARS];  // SECRET.
        } totp;
        struct {
            bool is_from_server;
            bool is_retry;           // To client: the last code was wrong.
            bool is_recovery;        // To server: a recovery code instead of a TOTP code.
            uint32_t code;
            char recovery_code[RESET_CODE_CHARS];  // Canonical. SECRET.
        } totp_verify;
        struct {
            bool is_from_server;
            ProtoKeyBackupOp op;     // To server.
            bool has_backup;         // To client.
            int64_t updated_at_ms;   // To client (hub clock).
            ByteSlice blob;          // PUT and a client answer with has_backup: opaque.
        } key_backup;
        struct {
            uint64_t link_id;        // Random, chosen by the new device.
            ProtoDeviceLinkStep step;
            ByteSlice data;          // Step-specific size (see protocol_v14.md).
        } device_link;
        // Part 16 (v15). CHANNEL_LIST_PUBLIC has an empty body.
        struct {
            uint64_t channel_id;
        } channel_join;
        struct {
            uint64_t channel_id;
            ProtoChannelUpdateOp op;
            // RENAME: a channel name. TOPIC / DESCRIPTION: may be empty.
            // Every other op: empty.
            StrSlice text;
            ProtoVisibility visibility;  // VISIBILITY only.
        } channel_update;
        struct {
            // The other people (not yourself): big-endian ids, strictly
            // increasing (proto_ids_at), PROTO_MIN..MAX_GROUP_DM_OTHERS.
            ByteSlice member_ids;
        } open_group_dm;
        struct {
            uint64_t channel_id;
            StrSlice name;  // The new private channel's name.
        } convert_group_dm;
        struct {
            uint64_t expires_in_ms;  // As INVITE_LINK_CREATE.
            uint32_t max_uses;
            ProtoGuestKind guest_kind;  // SINGLE (exactly one channel) or MULTI.
            ByteSlice channel_ids;      // Big-endian ids, strictly increasing, 1..PROTO_MAX_GUEST_CHANNELS.
        } guest_invite_create;
        struct {
            uint64_t channel_id;
            uint64_t after_seq;  // 0 = from the beginning.
        } doc_sync;
        struct {
            bool is_from_server;
            uint64_t version;        // >= 1.
            int64_t updated_at_ms;   // Server->client only (hub clock).
            ByteSlice blob;          // 1..PROTO_MAX_SIDEBAR_BLOB_BYTES opaque ciphertext.
        } sidebar_sync;
        struct {
            ByteSlice envelope;      // 1..PROTO_MAX_FED_BYTES: verified by net/fed.c, not here.
        } fed;
        struct {
            bool is_from_server;
            uint64_t channel_id;
            uint64_t doc_id;         // KEYS: 0. Otherwise 1..INT64_MAX (chosen by the creator).
            ProtoDocKind doc_kind;
            uint64_t client_nonce;   // To server; echoed to the author (0 = none).
            uint64_t recipient_id;   // KEYS only: who the sealed key is for.
            uint32_t key_id;         // Non-zero: which document key sealed it.
            ByteSlice ciphertext;    // 1..PROTO_MAX_DOC_OP_BYTES opaque bytes.
            // To client only (stamped by the hub).
            uint64_t seq;            // Per channel: 1, 2, 3, ... without gaps.
            uint64_t author_id;
            int64_t sent_at_ms;
            uint32_t member_epoch;   // The channel's member_epoch when stored.
        } doc_op;
        struct {
            uint64_t channel_id;
            StrSlice name;
            StrSlice topic;
            StrSlice description;
            uint8_t flags;           // ProtoChannelFlags.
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
            uint64_t by_user_id;     // Who deleted it.
        } channel_removed;
        struct {
            uint64_t channel_id;
            uint64_t up_to_seq;      // Last seq in this page (or the request's after_seq).
            bool has_more;
        } doc_sync_done;
        // Part 18 (v16): paginated full-history backfill across all joined channels.
        struct {
            uint64_t cursor_channel_id;  // 0 = start from first joined channel.
            uint64_t cursor_after_id;    // 0 = from first message in cursor_channel_id.
            uint32_t max_messages;       // 1..PROTO_BACKFILL_MAX_MESSAGES.
        } backfill_all;
        struct {
            uint64_t next_channel_id;    // 0 when !has_more.
            uint64_t next_after_id;      // 0 when moving to a new channel or !has_more.
            bool has_more;
            uint32_t channels_done;
            uint32_t total_channels;
        } backfill_done;
        // Part 19 (v17): Group Huddles.
        struct {
            uint64_t channel_id;
            uint64_t thread_id;          // Optional linked in-channel huddle thread (0 = none).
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
            uint64_t user_id;            // 0 on C->S; sender id set by hub on S->C.
            uint64_t thread_id;          // Optional updated thread id (0 = unchanged).
            uint8_t state_flags;         // ProtoHuddleStateFlags bitmask.
        } huddle_state;
        struct {
            uint64_t huddle_id;
            uint64_t peer_user_id;       // Recipient on C->S; verified sender on S->C.
            uint32_t epoch;              // Non-zero group media epoch.
            uint8_t sealed_key[PROTO_HUDDLE_SEALED_KEY_BYTES];
        } huddle_key;
        struct {
            uint64_t huddle_id;          // 0 when huddle has ended.
            uint64_t channel_id;
            uint64_t thread_id;
            uint16_t relay_udp_port;     // 0 when receiver is not in this huddle.
            uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
            uint8_t count;               // 0..PROTO_HUDDLE_MAX_PARTICIPANTS.
            ProtoHuddleMember members[PROTO_HUDDLE_MAX_PARTICIPANTS];
        } huddle_participants;
        // Part 21 (v19): administration and moderation.
        struct {
            ProtoAdminOp op;
            uint64_t target_id;          // A user, channel, emote, report or group (per op).
            uint64_t target2_id;
            uint32_t value;
            StrSlice text;               // 0..PROTO_MAX_ADMIN_TEXT_BYTES, one line.
        } admin;
        struct {
            uint64_t channel_id;
            uint64_t message_id;
            ProtoReportReason reason;
            StrSlice note;               // 0..PROTO_MAX_REPORT_NOTE_BYTES, one line.
            // The decrypted message sealed to the admins' X25519 keys
            // (crypto/report_seal.h); empty for a plaintext channel.
            ByteSlice sealed;
        } report_message;
        struct {
            uint8_t op;                  // The ProtoAdminOp (or 0 for REPORT_MESSAGE).
            uint8_t error;               // 0 = done; else a ProtoError.
            uint64_t target_id;
            uint64_t value;
            StrSlice text;               // Per op (RESET_CODE: the code, SECRET).
        } admin_result;
        struct {
            uint64_t user_id;
            ProtoRole role;
            uint8_t flags;               // ProtoAdminUserFlags.
            uint32_t session_count;
            uint64_t stored_bytes;
            uint64_t quota_bytes;        // 0 = unlimited.
            int64_t created_at_ms;
            StrSlice name;
        } admin_user;
        struct {
            uint64_t entry_id;
            int64_t at_ms;
            uint64_t actor_id;           // 0 = the operator (CLI) or the hub itself.
            uint16_t action;             // AuditAction (server/audit_log.h).
            uint8_t target_kind;         // AuditTarget.
            uint64_t target_id;
            StrSlice detail;             // 0..PROTO_MAX_AUDIT_DETAIL_BYTES.
            uint8_t hash[PROTO_AUDIT_HASH_BYTES];  // This entry's chain hash.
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
            uint32_t retention_days;     // Workspace default (0 = keep forever).
            uint32_t retention_rules;    // Per-channel overrides.
            ProtoEmojiPolicy emoji_policy;
            uint32_t open_reports;
            int64_t last_gc_at_ms;       // 0 = never.
            uint64_t last_gc_bytes;      // Reclaimed by the last run.
        } admin_stats;
        struct {
            uint8_t op;
            uint32_t count;
            bool has_more;
            uint64_t next_cursor;        // Pass back as target_id for the next page.
        } admin_list_done;
        struct {
            ProtoModerationKind kind;
            uint64_t channel_id;
            uint64_t message_id;         // MESSAGE_REMOVED: the removed message (else 0).
            uint64_t by_user_id;
            StrSlice note;
        } moderation;
    } data;
} Packet;

// Frame layer -------------------------------------------------------------

// Encodes/decodes the fixed 24-byte binary header using explicit little-endian
// byte access (no unaligned struct casts). Validates payload_len against
// CLACK_MAX_FRAME_SIZE and rejects unknown flags / non-zero reserved bytes.
ErrCode proto_frame_encode_header(const ProtoFrameHeader *hdr,
                                  uint8_t out_header[PROTO_FRAME_HEADER_BYTES]);
ErrCode proto_frame_decode_header(const uint8_t in_header[PROTO_FRAME_HEADER_BYTES],
                                  ProtoFrameHeader *out_hdr);

// Inspects buffered bytes for one complete frame.
//   * ERR_OK with *out_consumed == 0  -> need more bytes.
//   * ERR_OK with *out_consumed  > 0  -> *out_hdr and *out_payload are populated.
//   * ERR_FRAME_TOO_LARGE / ERR_FRAME_EMPTY / ERR_MALFORMED_PACKET -> drop peer.
ErrCode proto_frame_parse(ByteSlice buffer, ProtoFrameHeader *out_hdr, ByteSlice *out_payload,
                          size_t *out_consumed);

// Reads one complete frame directly from a socket RingBuf. Validates
// payload_len <= CLACK_MAX_FRAME_SIZE BEFORE advancing the read pointer.
// Zero-copy when the payload does not wrap; uses wrap_scratch only on wrap.
ErrCode proto_ringbuf_read_frame(RingBuf *rb, ProtoFrameHeader *out_hdr, uint8_t *wrap_scratch,
                                 size_t scratch_cap, ByteSlice *out_payload, bool *out_ready);

// Builds a routing ProtoFrameHeader for a packet (extracts opcode, channel_id,
// message_id / client_nonce).
ProtoFrameHeader proto_packet_frame_header(const Packet *packet, size_t wire_payload_len,
                                           uint8_t flags);

// Handshake ---------------------------------------------------------------

typedef struct {
    uint8_t key[PROTO_KEY_BYTES];
    bool has_identity;  // Hub hellos only; clients require it.
    uint8_t identity[PROTO_IDENTITY_BYTES];
    uint8_t signature[PROTO_SIGNATURE_BYTES];
} ProtoHello;

// Encodes PROTO_HELLO_BYTES, or PROTO_HUB_HELLO_BYTES with an identity.
ErrCode proto_hello_encode(const ProtoHello *hello, uint8_t *out, size_t out_cap, size_t *out_len);
// Accepts either length. Checking the signature is the caller's job (net/
// link.c, through crypto/auth.h): this layer only parses.
ErrCode proto_hello_decode(ByteSlice payload, ProtoHello *out_hello);

// Packets (sent encrypted after the handshake) ----------------------------

ErrCode proto_packet_encode(const Packet *packet, uint8_t *out, size_t out_cap, size_t *out_len);
// Rejects packets that are not allowed in `direction`.
ErrCode proto_packet_decode(ByteSlice payload, ProtoDirection direction, Packet *out_packet);

// Validation shared by encoder, decoder, server and UI input.
// User names: 1-32 bytes of [A-Za-z0-9._-]. ASCII-only so two different
// users can never look identical (no Unicode confusables).
bool proto_user_name_is_valid(StrSlice name);
// Channel names: 1-32 bytes of [a-z0-9_-] (Slack style).
bool proto_channel_name_is_valid(StrSlice name);
bool proto_text_is_valid(StrSlice text);
// Like proto_text_is_valid, but the empty string is allowed (captions).
bool proto_caption_is_valid(StrSlice text);
// v12: 1..PROTO_MAX_WORKSPACE_NAME_BYTES of valid UTF-8 without control
// characters, not starting or ending with a space.
bool proto_workspace_name_is_valid(StrSlice name);
// v12: 1..PROTO_MAX_SERVER_VERSION_BYTES of printable ASCII (no spaces).
bool proto_server_version_is_valid(StrSlice version);
// v14: a channel-style name ([a-z0-9_-], 1..32) that is not one of the
// broadcast mentions (here, channel, everyone).
bool proto_group_name_is_valid(StrSlice name);
// v14: profile extras in their wire form, for storage (the hub keeps them as
// one blob and re-validates it on load exactly like wire input).
#define PROTO_MAX_PROFILE_EXTRAS_BYTES 1280u
ErrCode proto_profile_extras_encode(const ProfileExtras *extras, uint8_t *out, size_t out_cap, size_t *out_len);
// Rejects anything profile_extras_is_valid would, and trailing bytes.
ErrCode proto_profile_extras_decode(ByteSlice in, ProfileExtras *out);
// v15: a channel topic: 0..PROTO_MAX_TOPIC_BYTES of valid UTF-8 on one
// line (no control characters).
bool proto_topic_is_valid(StrSlice topic);
// v15: a description: 0..PROTO_MAX_DESCRIPTION_BYTES of valid UTF-8 (new
// lines and tabs allowed).
bool proto_description_is_valid(StrSlice description);
// v15: a federation peer label: 1..PROTO_MAX_PEER_LABEL_BYTES of [a-z0-9-].
bool proto_peer_label_is_valid(StrSlice label);
// v15: "name@peer" (a user name, '@', a peer label), at most
// PROTO_MAX_NAME_BYTES. Never valid as a local user name.
bool proto_remote_user_name_is_valid(StrSlice name);
// v14: the i-th id of a big-endian id list (user_group*.member_ids).
uint64_t proto_ids_at(ByteSlice ids, size_t index);
size_t proto_ids_count(ByteSlice ids);
// Writes ids[0..count) big-endian into out (count * 8 bytes).
void proto_ids_write(const uint64_t *ids, size_t count, uint8_t *out);

// v19: the bytes the hub signs about its compliance mode:
//   PROTO_POLICY_DOMAIN || hub identity (32) || u8 name length || name ||
//   u8 compliance flags || u64 issued_at_ms (big-endian).
ErrCode proto_policy_signed_bytes(const uint8_t identity[PROTO_IDENTITY_BYTES], StrSlice workspace_name,
                                  uint8_t compliance_flags, int64_t issued_at_ms, uint8_t *out, size_t cap,
                                  size_t *out_len);
// v19: one line of admin/report text: valid UTF-8, no control characters.
bool proto_admin_text_is_valid(StrSlice text, size_t max_len);

// Exact encoded size of a MESSAGE packet (for send budgets).
size_t proto_message_packet_bytes(size_t text_len, const Attachment *attachment_or_null);

// Wire error <-> ErrCode. Unknown wire values map to ERR_MALFORMED_PACKET.
ErrCode proto_error_to_err(ProtoError code);
ProtoError proto_error_from_err(ErrCode err);

#endif
