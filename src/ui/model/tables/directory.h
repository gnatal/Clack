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

#define DIR_MAX_USERS       4096u
#define DIR_MAX_CHANNELS    256u
#define DIR_MAX_MEMBERSHIPS 32768u

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    bool is_online;
    ProtoPresence presence;
    bool is_deactivated;
    uint64_t profile_rev;
    char display_name[PROFILE_MAX_DISPLAY_NAME_BYTES + 1];
    char status[PROFILE_MAX_STATUS_BYTES + 1];
    char bio[PROFILE_MAX_BIO_BYTES + 1];
    AvatarPair avatar;
    bool has_extras;
    ProfileExtrasText extras;
    bool has_e2ee_key;
    E2eePublicBundle e2ee_key;
    bool has_pinned_e2ee_key;
    uint8_t pinned_ed25519_pk[E2EE_ED25519_PK_BYTES];
    bool e2ee_key_changed;
    bool e2ee_needs_resync;
    bool is_guest;
    bool is_remote;
    bool is_bot;
    uint64_t global_id;
    ProtoRole role;
} DirUser;

typedef struct {
    uint64_t user_id;
    uint64_t revision;
    StrSlice display_name;
    StrSlice status;
    StrSlice bio;
    AvatarPair avatar;
    const ProfileExtrasText *extras;
} DirProfile;

typedef enum {
    DIR_PROFILE_UNCHANGED = 0,
    DIR_PROFILE_TEXT_CHANGED = 1u << 0,
    DIR_PROFILE_AVATAR_CHANGED = 1u << 1,
} DirProfileChange;

typedef enum {
    CHANNEL_SYNC_IDLE,
    CHANNEL_SYNC_IN_FLIGHT,
    CHANNEL_SYNC_DONE,
} ChannelSyncState;

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    uint64_t dm_peer_id;
    uint64_t last_message_id;
    uint64_t last_reaction_seq;
    uint64_t last_read_id;
    uint32_t unread_count;
    ChannelSyncState sync;
    uint64_t resync_author_id;
    uint64_t resync_upto_id;
    uint64_t pending_resync_author_id;
    uint8_t notify_level;
    bool is_muted;
    uint32_t mention_count;
    bool is_group_dm;
    bool is_private;
    bool is_archived;
    bool is_shared;
    uint64_t creator_id;
    char topic[PROTO_MAX_TOPIC_BYTES + 1];
    char description[PROTO_MAX_DESCRIPTION_BYTES + 1];
    uint64_t docs_rev;
    uint32_t member_epoch;
    uint64_t crypto_id;
    ProtoPostingPolicy posting_policy;
    uint8_t manager_count;
    uint64_t manager_ids[PROTO_MAX_CHANNEL_MANAGERS];
} DirChannel;

typedef struct {
    uint64_t channel_id;
    uint64_t user_id;
    bool is_key_notice_dismissed;
} DirMembership;

typedef struct {
    DirUser *users;
    size_t user_count;
    size_t user_cap;
    DirChannel *channels;
    size_t channel_count;
    size_t channel_cap;
    DirMembership *members;
    size_t member_count;
    size_t member_cap;
} Directory;

ErrCode dir_init(Directory *dir);
void dir_destroy(Directory *dir);

ErrCode dir_upsert_user(Directory *dir, uint64_t id, StrSlice name, ProtoPresence presence);
DirUser *dir_find_user(const Directory *dir, uint64_t id);
DirUser *dir_find_user_by_name(const Directory *dir, StrSlice name);
ErrCode dir_set_profile(Directory *dir, const DirProfile *profile, uint32_t *out_change);
const char *dir_user_label(const DirUser *user);

ErrCode dir_set_e2ee_key(Directory *dir, uint64_t user_id, const E2eePublicBundle *bundle,
                         bool *out_key_changed);
ErrCode dir_restore_e2ee_key(Directory *dir, uint64_t user_id, bool has_key,
                             const E2eePublicBundle *bundle, bool has_pin,
                             const uint8_t pinned_ed25519_pk[E2EE_ED25519_PK_BYTES],
                             bool key_changed);
ErrCode dir_trust_e2ee_key(Directory *dir, uint64_t user_id);

ErrCode dir_upsert_channel(Directory *dir, uint64_t id, StrSlice name, DirChannel **out_channel);
DirChannel *dir_find_channel(const Directory *dir, uint64_t id);
ErrCode dir_upsert_dm(Directory *dir, uint64_t id, uint64_t peer_id, DirChannel **out_channel);
ErrCode dir_upsert_group_dm(Directory *dir, uint64_t id, DirChannel **out_channel);
DirChannel *dir_find_dm(const Directory *dir, uint64_t peer_id);
int32_t dir_channel_index(const Directory *dir, uint64_t id);

ErrCode dir_add_member(Directory *dir, uint64_t channel_id, uint64_t user_id);
size_t dir_channel_members(const Directory *dir, uint64_t channel_id, size_t *out_first);
bool dir_is_member(const Directory *dir, uint64_t channel_id, uint64_t user_id);
void dir_dismiss_key_notice(Directory *dir, uint64_t channel_id);
void dir_set_key_notice_dismissed(Directory *dir, uint64_t channel_id, uint64_t user_id);
void dir_remove_member(Directory *dir, uint64_t channel_id, uint64_t user_id);
void dir_remove_channel(Directory *dir, uint64_t channel_id);

#endif
