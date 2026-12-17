#include "ui/directory.h"

#include <stdlib.h>
#include <string.h>

#include "core/grow.h"

ErrCode dir_init(Directory *dir) {
    if (dir == NULL) {
        return ERR_INVALID_ARG;
    }
    Directory fresh = {0};
    *dir = fresh;  // Tables are allocated by the first insert.
    return ERR_OK;
}

static ErrCode dir_reserve_users(Directory *dir) {
    void *items = dir->users;
    ErrCode err = grow_reserve(&items, &dir->user_cap, dir->user_count + 1u, sizeof(DirUser), DIR_MAX_USERS);
    dir->users = items;
    return err;
}

static ErrCode dir_reserve_channels(Directory *dir) {
    void *items = dir->channels;
    ErrCode err = grow_reserve(&items, &dir->channel_cap, dir->channel_count + 1u, sizeof(DirChannel),
                               DIR_MAX_CHANNELS);
    dir->channels = items;
    return err;
}

static ErrCode dir_reserve_members(Directory *dir) {
    void *items = dir->members;
    ErrCode err = grow_reserve(&items, &dir->member_cap, dir->member_count + 1u, sizeof(DirMembership),
                               DIR_MAX_MEMBERSHIPS);
    dir->members = items;
    return err;
}

void dir_destroy(Directory *dir) {
    if (dir == NULL) {
        return;
    }
    free(dir->users);
    free(dir->channels);
    free(dir->members);
    memset(dir, 0, sizeof(*dir));
}

static void dir_copy_name(char out[PROTO_MAX_NAME_BYTES + 1], StrSlice name) {
    if (name.len > 0) {
        memcpy(out, name.ptr, name.len);
    }
    out[name.len] = '\0';
}

// ===========================================================================
// Users (sorted by id)
// ===========================================================================

// Index of the first user with id >= `id`.
static size_t dir_user_lower_bound(const Directory *dir, uint64_t id) {
    size_t lo = 0;
    size_t hi = dir->user_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        if (dir->users[mid].id < id) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo;
}

DirUser *dir_find_user(const Directory *dir, uint64_t id) {
    size_t i = dir_user_lower_bound(dir, id);
    return (i < dir->user_count && dir->users[i].id == id) ? &dir->users[i] : NULL;
}

static bool dir_copy_text(char *out, size_t cap, StrSlice text) {
    if (text.len >= cap) {
        return false;
    }
    if (text.len > 0) {
        memcpy(out, text.ptr, text.len);  // An empty slice may carry a NULL ptr.
    }
    out[text.len] = '\0';
    return true;
}

static bool dir_text_equals(const char *held, StrSlice text) {
    if (strlen(held) != text.len) {
        return false;
    }
    return text.len == 0 || memcmp(held, text.ptr, text.len) == 0;  // ptr may be NULL when empty.
}

ErrCode dir_set_profile(Directory *dir, const DirProfile *profile, uint32_t *out_change) {
    if (out_change != NULL) {
        *out_change = DIR_PROFILE_UNCHANGED;
    }
    if (dir == NULL || profile == NULL || !avatar_pair_is_valid(&profile->avatar)) {
        return ERR_INVALID_ARG;
    }
    DirUser *user = dir_find_user(dir, profile->user_id);
    if (user == NULL) {
        return ERR_NOT_FOUND;
    }
    // The local DB keeps no extras, so the hub's copy of the same revision
    // still fills them in once after a restart.
    bool is_extras_fill = profile->revision == user->profile_rev && profile->extras != NULL && !user->has_extras;
    if (profile->revision < user->profile_rev || (profile->revision == user->profile_rev && !is_extras_fill)) {
        return ERR_OK;  // Stale or repeated: nothing to do.
    }
    DirUser next = *user;
    bool is_text_same = dir_text_equals(user->display_name, profile->display_name) &&
                        dir_text_equals(user->status, profile->status) &&
                        dir_text_equals(user->bio, profile->bio);
    if (!dir_copy_text(next.display_name, sizeof(next.display_name), profile->display_name) ||
        !dir_copy_text(next.status, sizeof(next.status), profile->status) ||
        !dir_copy_text(next.bio, sizeof(next.bio), profile->bio)) {
        return ERR_INVALID_ARG;
    }
    uint32_t change = DIR_PROFILE_UNCHANGED;
    change |= is_text_same ? 0u : (uint32_t)DIR_PROFILE_TEXT_CHANGED;
    change |= avatar_pair_equal(&user->avatar, &profile->avatar) ? 0u : (uint32_t)DIR_PROFILE_AVATAR_CHANGED;
    if (profile->extras != NULL) {
        bool is_extras_same = user->has_extras && profile_extras_text_equal(&user->extras, profile->extras);
        change |= is_extras_same ? 0u : (uint32_t)DIR_PROFILE_TEXT_CHANGED;
        next.extras = *profile->extras;
        next.has_extras = true;
    }
    next.avatar = profile->avatar;
    next.profile_rev = profile->revision;
    *user = next;
    if (out_change != NULL) {
        *out_change = change;
    }
    return ERR_OK;
}

const char *dir_user_label(const DirUser *user) {
    if (user == NULL) {
        return "unknown";
    }
    return (user->display_name[0] != '\0') ? user->display_name : user->name;
}

ErrCode dir_set_e2ee_key(Directory *dir, uint64_t user_id, const E2eePublicBundle *bundle,
                         bool *out_key_changed) {
    if (out_key_changed != NULL) {
        *out_key_changed = false;
    }
    if (dir == NULL || user_id == 0 || bundle == NULL) {
        return ERR_INVALID_ARG;
    }
    if (!e2ee_bundle_verify(bundle)) {
        return ERR_CRYPTO;
    }
    DirUser *user = dir_find_user(dir, user_id);
    if (user == NULL) {
        return ERR_NOT_FOUND;
    }
    user->has_e2ee_key = true;
    user->e2ee_key = *bundle;
    if (!user->has_pinned_e2ee_key) {
        memcpy(user->pinned_ed25519_pk, bundle->ed25519_pk, E2EE_ED25519_PK_BYTES);
        user->has_pinned_e2ee_key = true;
        user->e2ee_key_changed = false;
    } else if (memcmp(user->pinned_ed25519_pk, bundle->ed25519_pk, E2EE_ED25519_PK_BYTES) != 0) {
        user->e2ee_key_changed = true;
        if (out_key_changed != NULL) {
            *out_key_changed = true;
        }
    } else {
        user->e2ee_key_changed = false;
    }
    return ERR_OK;
}

ErrCode dir_restore_e2ee_key(Directory *dir, uint64_t user_id, bool has_key,
                             const E2eePublicBundle *bundle, bool has_pin,
                             const uint8_t pinned_ed25519_pk[E2EE_ED25519_PK_BYTES],
                             bool key_changed) {
    if (dir == NULL || user_id == 0) {
        return ERR_INVALID_ARG;
    }
    DirUser *user = dir_find_user(dir, user_id);
    if (user == NULL) {
        return ERR_NOT_FOUND;
    }
    user->has_e2ee_key = false;
    memset(&user->e2ee_key, 0, sizeof(user->e2ee_key));
    if (has_key && bundle != NULL && e2ee_bundle_verify(bundle)) {
        user->has_e2ee_key = true;
        user->e2ee_key = *bundle;
    }
    user->has_pinned_e2ee_key = false;
    memset(user->pinned_ed25519_pk, 0, sizeof(user->pinned_ed25519_pk));
    if (has_pin && pinned_ed25519_pk != NULL) {
        user->has_pinned_e2ee_key = true;
        memcpy(user->pinned_ed25519_pk, pinned_ed25519_pk, E2EE_ED25519_PK_BYTES);
    }
    user->e2ee_key_changed = key_changed;
    if (user->has_e2ee_key && user->has_pinned_e2ee_key &&
        memcmp(user->pinned_ed25519_pk, user->e2ee_key.ed25519_pk, E2EE_ED25519_PK_BYTES) != 0) {
        user->e2ee_key_changed = true;
    }
    return ERR_OK;
}

ErrCode dir_trust_e2ee_key(Directory *dir, uint64_t user_id) {
    if (dir == NULL || user_id == 0) {
        return ERR_INVALID_ARG;
    }
    DirUser *user = dir_find_user(dir, user_id);
    if (user == NULL || !user->has_e2ee_key) {
        return ERR_NOT_FOUND;
    }
    memcpy(user->pinned_ed25519_pk, user->e2ee_key.ed25519_pk, E2EE_ED25519_PK_BYTES);
    user->has_pinned_e2ee_key = true;
    user->e2ee_key_changed = false;
    return ERR_OK;
}

ErrCode dir_upsert_user(Directory *dir, uint64_t id, StrSlice name, ProtoPresence presence) {
    if (dir == NULL || id == 0 || name.len == 0 || name.len > PROTO_MAX_NAME_BYTES) {
        return ERR_INVALID_ARG;
    }
    size_t i = dir_user_lower_bound(dir, id);
    if (i < dir->user_count && dir->users[i].id == id) {
        dir_copy_name(dir->users[i].name, name);
        dir->users[i].presence = presence;
        dir->users[i].is_online = presence != PROTO_PRESENCE_OFFLINE;
        return ERR_OK;
    }
    ErrCode err = dir_reserve_users(dir);
    if (err != ERR_OK) {
        return err;
    }
    memmove(&dir->users[i + 1], &dir->users[i], (dir->user_count - i) * sizeof(DirUser));
    DirUser *user = &dir->users[i];
    memset(user, 0, sizeof(*user));
    user->id = id;
    dir_copy_name(user->name, name);
    user->presence = presence;
    user->is_online = presence != PROTO_PRESENCE_OFFLINE;
    dir->user_count++;
    return ERR_OK;
}

// ===========================================================================
// Channels (sorted by name; at most DIR_MAX_CHANNELS so scans are cheap)
// ===========================================================================

int32_t dir_channel_index(const Directory *dir, uint64_t id) {
    for (size_t i = 0; i < dir->channel_count; i++) {
        if (dir->channels[i].id == id) {
            return (int32_t)i;
        }
    }
    return -1;
}

DirChannel *dir_find_channel(const Directory *dir, uint64_t id) {
    int32_t i = dir_channel_index(dir, id);
    return (i >= 0) ? &dir->channels[i] : NULL;
}

static size_t dir_channel_slot_for(const Directory *dir, StrSlice name) {
    size_t i = 0;
    while (i < dir->channel_count) {
        StrSlice other = str_from_cstr(dir->channels[i].name);
        size_t common = (other.len < name.len) ? other.len : name.len;
        int cmp = memcmp(other.ptr, name.ptr, common);
        if (cmp > 0 || (cmp == 0 && other.len > name.len)) {
            break;
        }
        i++;
    }
    return i;
}

static void dir_remove_channel_at(Directory *dir, size_t i) {
    memmove(&dir->channels[i], &dir->channels[i + 1],
            (dir->channel_count - i - 1) * sizeof(DirChannel));
    dir->channel_count--;
}

ErrCode dir_upsert_channel(Directory *dir, uint64_t id, StrSlice name, DirChannel **out_channel) {
    if (dir == NULL || id == 0 || name.len == 0 || name.len > PROTO_MAX_NAME_BYTES) {
        return ERR_INVALID_ARG;
    }
    DirChannel kept = {0};
    int32_t existing = dir_channel_index(dir, id);
    if (existing >= 0 && dir->channels[existing].dm_peer_id != 0) {
        return ERR_INVALID_ARG;  // A DM never turns into a #channel.
    }
    if (existing >= 0) {
        if (str_equals(str_from_cstr(dir->channels[existing].name), name)) {
            if (out_channel != NULL) {
                *out_channel = &dir->channels[existing];
            }
            return ERR_OK;
        }
        kept = dir->channels[existing];  // Renamed: re-insert in sorted position.
        dir_remove_channel_at(dir, (size_t)existing);
    } else {
        ErrCode err = dir_reserve_channels(dir);
        if (err != ERR_OK) {
            return err;
        }
    }
    size_t slot = dir_channel_slot_for(dir, name);
    memmove(&dir->channels[slot + 1], &dir->channels[slot],
            (dir->channel_count - slot) * sizeof(DirChannel));
    kept.id = id;
    dir_copy_name(kept.name, name);
    dir->channels[slot] = kept;
    dir->channel_count++;
    if (out_channel != NULL) {
        *out_channel = &dir->channels[slot];
    }
    return ERR_OK;
}

// Empty names sort first: DMs and group DMs sit at the front, in arrival order.
static ErrCode dir_insert_unnamed(Directory *dir, uint64_t id, DirChannel **out_channel) {
    ErrCode err = dir_reserve_channels(dir);
    if (err != ERR_OK) {
        return err;
    }
    size_t slot = dir_channel_slot_for(dir, (StrSlice){"", 0});
    memmove(&dir->channels[slot + 1], &dir->channels[slot], (dir->channel_count - slot) * sizeof(DirChannel));
    memset(&dir->channels[slot], 0, sizeof(DirChannel));
    dir->channels[slot].id = id;
    dir->channel_count++;
    *out_channel = &dir->channels[slot];
    return ERR_OK;
}

ErrCode dir_upsert_group_dm(Directory *dir, uint64_t id, DirChannel **out_channel) {
    if (dir == NULL || id == 0) {
        return ERR_INVALID_ARG;
    }
    DirChannel *channel = dir_find_channel(dir, id);
    if (channel != NULL && (channel->name[0] != '\0' || channel->dm_peer_id != 0)) {
        return ERR_INVALID_ARG;
    }
    if (channel == NULL) {
        ErrCode err = dir_insert_unnamed(dir, id, &channel);
        if (err != ERR_OK) {
            return err;
        }
    }
    channel->is_group_dm = true;
    if (out_channel != NULL) {
        *out_channel = channel;
    }
    return ERR_OK;
}

ErrCode dir_upsert_dm(Directory *dir, uint64_t id, uint64_t peer_id, DirChannel **out_channel) {
    if (dir == NULL || id == 0 || peer_id == 0) {
        return ERR_INVALID_ARG;
    }
    DirChannel *channel = dir_find_channel(dir, id);
    if (channel != NULL && (channel->name[0] != '\0' || channel->is_group_dm)) {
        return ERR_INVALID_ARG;  // A #channel or group DM never turns into a DM.
    }
    if (channel == NULL) {
        ErrCode err = dir_insert_unnamed(dir, id, &channel);
        if (err != ERR_OK) {
            return err;
        }
    }
    channel->dm_peer_id = peer_id;
    if (out_channel != NULL) {
        *out_channel = channel;
    }
    return ERR_OK;
}

DirChannel *dir_find_dm(const Directory *dir, uint64_t peer_id) {
    for (size_t i = 0; peer_id != 0 && i < dir->channel_count; i++) {
        if (dir->channels[i].dm_peer_id == peer_id) {
            return &dir->channels[i];
        }
    }
    return NULL;
}

// ===========================================================================
// Memberships (sorted by channel, then user)
// ===========================================================================

static bool dir_member_less(const DirMembership *m, uint64_t channel_id, uint64_t user_id) {
    return m->channel_id < channel_id || (m->channel_id == channel_id && m->user_id < user_id);
}

static size_t dir_member_lower_bound(const Directory *dir, uint64_t channel_id, uint64_t user_id) {
    size_t lo = 0;
    size_t hi = dir->member_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        if (dir_member_less(&dir->members[mid], channel_id, user_id)) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo;
}

ErrCode dir_add_member(Directory *dir, uint64_t channel_id, uint64_t user_id) {
    if (dir == NULL || channel_id == 0 || user_id == 0) {
        return ERR_INVALID_ARG;
    }
    size_t i = dir_member_lower_bound(dir, channel_id, user_id);
    bool is_present = i < dir->member_count && dir->members[i].channel_id == channel_id &&
                      dir->members[i].user_id == user_id;
    if (is_present) {
        return ERR_OK;
    }
    ErrCode err = dir_reserve_members(dir);
    if (err != ERR_OK) {
        return err;
    }
    memmove(&dir->members[i + 1], &dir->members[i], (dir->member_count - i) * sizeof(DirMembership));
    dir->members[i].channel_id = channel_id;
    dir->members[i].user_id = user_id;
    dir->member_count++;
    return ERR_OK;
}

size_t dir_channel_members(const Directory *dir, uint64_t channel_id, size_t *out_first) {
    size_t first = dir_member_lower_bound(dir, channel_id, 0);
    size_t end = first;
    while (end < dir->member_count && dir->members[end].channel_id == channel_id) {
        end++;
    }
    *out_first = first;
    return end - first;
}

bool dir_is_member(const Directory *dir, uint64_t channel_id, uint64_t user_id) {
    if (dir == NULL) {
        return false;
    }
    size_t i = dir_member_lower_bound(dir, channel_id, user_id);
    return i < dir->member_count && dir->members[i].channel_id == channel_id && dir->members[i].user_id == user_id;
}

void dir_remove_member(Directory *dir, uint64_t channel_id, uint64_t user_id) {
    if (!dir_is_member(dir, channel_id, user_id)) {
        return;
    }
    size_t i = dir_member_lower_bound(dir, channel_id, user_id);
    memmove(&dir->members[i], &dir->members[i + 1], (dir->member_count - i - 1) * sizeof(DirMembership));
    dir->member_count--;
}

void dir_remove_channel(Directory *dir, uint64_t channel_id) {
    if (dir == NULL) {
        return;
    }
    size_t first = 0;
    size_t count = dir_channel_members(dir, channel_id, &first);
    if (count > 0) {
        memmove(&dir->members[first], &dir->members[first + count],
                (dir->member_count - first - count) * sizeof(DirMembership));
        dir->member_count -= count;
    }
    int32_t index = dir_channel_index(dir, channel_id);
    if (index >= 0) {
        dir_remove_channel_at(dir, (size_t)index);
    }
}

DirUser *dir_find_user_by_name(const Directory *dir, StrSlice name) {
    if (dir == NULL || name.len == 0) {
        return NULL;
    }
    for (size_t i = 0; i < dir->user_count; i++) {
        if (str_equals(str_from_cstr(dir->users[i].name), name)) {
            return &dir->users[i];
        }
    }
    return NULL;
}
