#ifndef CLACK_CORE_ERR_H
#define CLACK_CORE_ERR_H

// Shared error codes. Every fallible function returns one of these and writes
// its results through out-pointers. ERR_OK is always zero.
typedef enum {
    ERR_OK = 0,
    ERR_INVALID_ARG,
    ERR_OUT_OF_MEMORY,
    ERR_BUFFER_TOO_SMALL,
    ERR_FRAME_TOO_LARGE,
    ERR_FRAME_EMPTY,
    ERR_MALFORMED_PACKET,
    ERR_UNSUPPORTED_VERSION,
    ERR_INVALID_UTF8,
    ERR_QUEUE_FULL,
    ERR_QUEUE_EMPTY,
    ERR_TIMEOUT,
    ERR_THREAD,
    ERR_IO,
    ERR_NET,
    ERR_ADDRESS_IN_USE,
    ERR_PEER_CLOSED,
    ERR_NOT_CONNECTED,
    ERR_CRYPTO,
    ERR_DB,
    // Application-level refusals from the hub (Part 2). These travel on the
    // wire as ProtoError values (see net/protocol.h), never as raw ErrCodes.
    ERR_NAME_TAKEN,
    ERR_AUTH_FAILED,
    ERR_FORBIDDEN,
    ERR_NOT_FOUND,
    ERR_ALREADY_EXISTS,
    ERR_RATE_LIMITED,
    ERR_LIMIT_REACHED,
    ERR_SLOW_CONSUMER,
    // Attachments and media (Part 3).
    ERR_INTEGRITY,           // Content does not match its SHA-256 digest.
    ERR_TOO_LARGE,           // File, image or media over a hard cap.
    ERR_BUSY,                // A transfer of that kind is already running.
    ERR_NO_SUCH_BLOB,        // Unknown blob, or one you may not download.
    ERR_UNSUPPORTED_FORMAT,  // Not a media format we decode.
    // Emoji and emotes (Part 4).
    ERR_UNKNOWN_EMOJI,       // Reaction name is no standard emoji or emote.
    ERR_EMOTE_EXISTS,        // Emote name already registered.
    // Accounts and profiles (Part 5).
    ERR_SESSION_EXPIRED,     // A session token past its expiry: sign in again.
    ERR_IDENTITY_CHANGED,    // The hub's identity key differs from the pinned one.
    ERR_UNAVAILABLE,         // A platform service (e.g. the OS keychain) is missing.
    // Voice and video calls (Part 6).
    ERR_CALL_BUSY,           // Caller or callee is already in a call.
    ERR_NO_SUCH_CALL,        // Call id unknown or already ended.
    ERR_PEER_OFFLINE,        // Target peer is not currently connected.
    // Self-hosting & workspaces (Part 13).
    ERR_INVALID_INVITE,      // Unknown, expired, used-up or revoked invite code.
    ERR_REGISTRATION_CLOSED, // The hub accepts no new accounts (or not this name).
    ERR_CONFIG,              // A configuration file or value was rejected.
    // Channels & workspace structure (Part 16).
    ERR_ARCHIVED,            // The channel is archived: read-only.
    // Administration & compliance (Part 21).
    ERR_ACCOUNT_DISABLED,    // An admin deactivated the account.
    ERR_POSTING_RESTRICTED,  // Only the channel's managers may post.
    ERR_INFO_BARRIER,        // An information barrier separates these people.
} ErrCode;

// Human-readable name for logs and UI notices. Never returns NULL.
const char *err_str(ErrCode code);

#endif
