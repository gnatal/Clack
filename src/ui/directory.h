#ifndef CLACK_UI_DIRECTORY_H
#define CLACK_UI_DIRECTORY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/profile.h"
#include "core/str.h"
#include "crypto/e2ee.h"
#include "net/protocol.h"

// The client's in-memory view of users, channels and memberships. Pure logic
// (no SDL) so it can be unit tested. Owned by AppState on the main thread.
//
// Part 22: tables start empty and grow on demand (core/grow.h) up to the
// DIR_MAX_* caps, instead of reserving all ~9 MB at start. Pointers returned
// by the dir_* functions stay valid only until the next insert into the same
// table (inserts keep tables sorted, may shift rows and may reallocate).

#define DIR_MAX_USERS       4096u
#define DIR_MAX_CHANNELS    256u
#define DIR_MAX_MEMBERSHIPS 32768u

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    bool is_online;  // presence != PROTO_PRESENCE_OFFLINE.
    ProtoPresence presence;
    bool is_deactivated;  // Part 15: the account was deleted; the name stays reserved.
    // Part 5. Revision 0: no profile known; the UI shows the @name alone.
    uint64_t profile_rev;
    char display_name[PROFILE_MAX_DISPLAY_NAME_BYTES + 1];
    char status[PROFILE_MAX_STATUS_BYTES + 1];
    char bio[PROFILE_MAX_BIO_BYTES + 1];
    AvatarPair avatar;
    // Part 15: emoji status, pronouns, title, time zone, custom fields.
    bool has_extras;
    ProfileExtrasText extras;
    // Part 9: peer E2EE public key bundle and TOFU pin state.
    bool has_e2ee_key;
    E2eePublicBundle e2ee_key;
    bool has_pinned_e2ee_key;
    uint8_t pinned_ed25519_pk[E2EE_ED25519_PK_BYTES];
    bool e2ee_key_changed;
    // Part 16 (v15).
    bool is_guest;
    bool is_remote;       // A federated user ("name@peer").
    uint64_t global_id;   // The id E2EE binds in shared channels.
    // Part 21 (v19): workspace role, from USER (MEMBER until known).
    ProtoRole role;
} DirUser;

// A profile to apply (texts validated by the caller, NUL-terminated).
typedef struct {
    uint64_t user_id;
    uint64_t revision;
    StrSlice display_name;
    StrSlice status;
    StrSlice bio;
    AvatarPair avatar;
    const ProfileExtrasText *extras;  // Part 15; NULL = none known (e.g. from the local DB).
} DirProfile;

// What dir_set_profile changed, so the app only refetches what it must.
typedef enum {
    DIR_PROFILE_UNCHANGED = 0,
    DIR_PROFILE_TEXT_CHANGED = 1u << 0,
    DIR_PROFILE_AVATAR_CHANGED = 1u << 1,
} DirProfileChange;

// Backfill state of one channel on the current connection.
typedef enum {
    CHANNEL_SYNC_IDLE,       // Not synced on this connection (yet).
    CHANNEL_SYNC_IN_FLIGHT,  // A SYNC request is outstanding: never send a second.
    CHANNEL_SYNC_DONE,       // Live messages flow; ids keep increasing.
} ChannelSyncState;

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];  // Empty for direct messages.
    // Direct messages: the other person (our own id for notes to self);
    // 0 for a #channel. Shown by the peer's current name.
    uint64_t dm_peer_id;
    uint64_t last_message_id;  // Dedupe watermark: ids <= this are already stored.
    uint64_t last_reaction_seq;  // Same for reaction changes (Part 4).
    uint64_t last_read_id;
    uint32_t unread_count;
    ChannelSyncState sync;
    // Part 15 (local only): NotifyLevel, mute, and unread mentions (red badge).
    uint8_t notify_level;
    bool is_muted;
    uint32_t mention_count;
    // Part 16 (v15), from the hub's CHANNEL (not stored locally).
    bool is_group_dm;          // 3..9 fixed members, no name (shown by member names).
    bool is_private;           // A #channel that is invite only (the lock icon).
    bool is_archived;          // Read-only.
    bool is_shared;            // Bridged with a federated hub.
    uint64_t creator_id;       // 0 = the server (#general).
    char topic[PROTO_MAX_TOPIC_BYTES + 1];
    char description[PROTO_MAX_DESCRIPTION_BYTES + 1];
    uint64_t docs_rev;         // Highest document op seq the hub has.
    uint32_t member_epoch;     // Bumped whenever someone leaves.
    uint64_t crypto_id;        // Shared channels: the id E2EE binds (else 0).
    // Part 21 (v19): who may post, and the channel's managers.
    ProtoPostingPolicy posting_policy;
    uint8_t manager_count;
    uint64_t manager_ids[PROTO_MAX_CHANNEL_MANAGERS];
} DirChannel;

typedef struct {
    uint64_t channel_id;
    uint64_t user_id;
} DirMembership;

typedef struct {
    DirUser *users;  // Sorted by id.
    size_t user_count;
    size_t user_cap;
    DirChannel *channels;  // Sorted by name (sidebar order).
    size_t channel_count;
    size_t channel_cap;
    DirMembership *members;  // Sorted by (channel_id, user_id).
    size_t member_count;
    size_t member_cap;
} Directory;

ErrCode dir_init(Directory *dir);
void dir_destroy(Directory *dir);

ErrCode dir_upsert_user(Directory *dir, uint64_t id, StrSlice name, ProtoPresence presence);
DirUser *dir_find_user(const Directory *dir, uint64_t id);
// Part 15: by exact @name (names are unique on a hub). Linear: for typed
// input and mentions, never per frame per row.
DirUser *dir_find_user_by_name(const Directory *dir, StrSlice name);
// Applies a profile only if its revision is newer than the one held, so a
// late bootstrap copy never undoes a live change. *out_change (may be NULL)
// is a DirProfileChange mask. ERR_NOT_FOUND for an unknown user.
ErrCode dir_set_profile(Directory *dir, const DirProfile *profile, uint32_t *out_change);
// The name to show: the display name when set, else the user name.
const char *dir_user_label(const DirUser *user);

// Part 9: applies a verified signed E2EE public bundle with TOFU pinning.
// First valid key is pinned automatically. A different Ed25519 key later sets
// user->e2ee_key_changed = true and *out_key_changed = true (never silently
// overwrites the pin).
ErrCode dir_set_e2ee_key(Directory *dir, uint64_t user_id, const E2eePublicBundle *bundle,
                         bool *out_key_changed);
// Restores persisted E2EE key + TOFU pin state from local storage on startup.
ErrCode dir_restore_e2ee_key(Directory *dir, uint64_t user_id, bool has_key,
                             const E2eePublicBundle *bundle, bool has_pin,
                             const uint8_t pinned_ed25519_pk[E2EE_ED25519_PK_BYTES],
                             bool key_changed);
// Explicitly trusts the peer's current announced Ed25519 key (clears warning).
ErrCode dir_trust_e2ee_key(Directory *dir, uint64_t user_id);

// Inserts or renames; existing counters and sync state are kept.
ErrCode dir_upsert_channel(Directory *dir, uint64_t id, StrSlice name, DirChannel **out_channel);
DirChannel *dir_find_channel(const Directory *dir, uint64_t id);
// Inserts a direct-message channel (or updates its peer); counters and sync
// state of an existing one are kept. DMs sort before named channels.
ErrCode dir_upsert_dm(Directory *dir, uint64_t id, uint64_t peer_id, DirChannel **out_channel);
// Part 16: inserts a group DM (no name; it sorts with the DMs). Counters
// and sync state of an existing one are kept; a #channel or DM never
// becomes one.
ErrCode dir_upsert_group_dm(Directory *dir, uint64_t id, DirChannel **out_channel);
// The direct messages with `peer_id`, or NULL.
DirChannel *dir_find_dm(const Directory *dir, uint64_t peer_id);
// Index in sidebar order, or -1.
int32_t dir_channel_index(const Directory *dir, uint64_t id);

// Duplicates are ignored.
ErrCode dir_add_member(Directory *dir, uint64_t channel_id, uint64_t user_id);
// Members of a channel are members[*out_first .. *out_first + return).
size_t dir_channel_members(const Directory *dir, uint64_t channel_id, size_t *out_first);
bool dir_is_member(const Directory *dir, uint64_t channel_id, uint64_t user_id);
// Part 10: someone left or was removed. Removing a non-member is not an error.
void dir_remove_member(Directory *dir, uint64_t channel_id, uint64_t user_id);
// Part 10: we left or were removed: the channel and its memberships go.
void dir_remove_channel(Directory *dir, uint64_t channel_id);

#endif
