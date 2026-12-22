#include "hub/hub.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub/hub_ctx.h"
#include "platform/plat_net.h"

bool hub_bit_get(const uint8_t *bits, uint32_t index) {
    return (bits[index / 8u] & (uint8_t)(1u << (index % 8u))) != 0;
}

void hub_bit_set(uint8_t *bits, uint32_t index, bool value) {
    uint8_t mask = (uint8_t)(1u << (index % 8u));
    if (value) {
        bits[index / 8u] |= mask;
    } else {
        bits[index / 8u] &= (uint8_t)~mask;
    }
}

int32_t hub_find_user_by_id(const Hub *hub, uint64_t id) {
    uint32_t lo = 0;
    uint32_t hi = hub->user_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (hub->users[mid].id < id) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return (lo < hub->user_count && hub->users[lo].id == id) ? (int32_t)lo : -1;
}

int32_t hub_find_channel_by_id(const Hub *hub, uint64_t id) {
    uint32_t lo = 0;
    uint32_t hi = hub->channel_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (hub->channels[mid].id < id) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return (lo < hub->channel_count && hub->channels[lo].id == id) ? (int32_t)lo : -1;
}

int32_t hub_find_user_by_name(const Hub *hub, StrSlice name) {
    for (uint32_t i = 0; i < hub->user_count; i++) {
        if (str_equals(str_make(hub->users[i].name, hub->users[i].name_len), name)) {
            return (int32_t)i;
        }
    }
    return -1;
}

int32_t hub_find_channel_by_name(const Hub *hub, StrSlice name) {
    for (uint32_t i = 0; i < hub->channel_count; i++) {
        bool is_named = !hub->channels[i].is_dm && !hub->channels[i].is_group_dm && !hub->channels[i].is_deleted;
        if (is_named && str_equals(str_make(hub->channels[i].name, hub->channels[i].name_len), name)) {
            return (int32_t)i;
        }
    }
    return -1;
}

bool hub_is_member(const Hub *hub, int32_t user_index, int32_t channel_index) {
    if (user_index < 0 || channel_index < 0 || (uint32_t)user_index >= hub->user_count ||
        (uint32_t)channel_index >= hub->channel_count) {
        return false;
    }
    return hub_bit_get(hub->users[user_index].channel_bits, (uint32_t)channel_index);
}

void hub_set_membership(Hub *hub, int32_t channel_index, int32_t user_index, bool is_member) {
    if (user_index < 0 || channel_index < 0 || (uint32_t)user_index >= hub->user_count ||
        (uint32_t)channel_index >= hub->channel_count) {
        return;
    }
    HubChannel *channel = &hub->channels[channel_index];
    uint8_t *bits = hub->users[user_index].channel_bits;
    bool was_member = hub_bit_get(bits, (uint32_t)channel_index);
    if (was_member == is_member) {
        return;
    }
    hub_bit_set(bits, (uint32_t)channel_index, is_member);
    if (is_member) {
        channel->member_count++;
    } else if (channel->member_count > 0) {
        channel->member_count--;
    }
}

static bool hub_group_dm_matches(const Hub *hub, int32_t channel_index, const uint64_t *member_ids, size_t count) {
    if (hub->channels[channel_index].member_count != count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (!hub_is_member(hub, hub_find_user_by_id(hub, member_ids[i]), channel_index)) {
            return false;
        }
    }
    return true;
}

int32_t hub_find_group_dm(const Hub *hub, const uint64_t *member_ids, size_t count) {
    for (uint32_t i = 0; i < hub->channel_count; i++) {
        const HubChannel *ch = &hub->channels[i];
        if (ch->is_group_dm && !ch->is_deleted && hub_group_dm_matches(hub, (int32_t)i, member_ids, count)) {
            return (int32_t)i;
        }
    }
    return -1;
}

ErrCode hub_append_user(Hub *hub, uint64_t id, StrSlice name, const uint8_t *token_hash,
                        int32_t *out_index) {
    if (hub->user_count >= HUB_MAX_USERS) {
        return ERR_LIMIT_REACHED;
    }
    bool is_sorted = hub->user_count == 0 || hub->users[hub->user_count - 1].id < id;
    if (id == 0 || !is_sorted || !proto_user_name_is_valid(name)) {
        return ERR_INVALID_ARG;
    }
    HubUser *user = &hub->users[hub->user_count];
    memset(user, 0, sizeof(*user));
    user->id = id;
    memcpy(user->name, name.ptr, name.len);
    user->name_len = name.len;
    memcpy(user->token_hash, token_hash, SDB_TOKEN_HASH_BYTES);
    rate_bucket_init(&user->bucket, &hub->config.live.user_rate, link_now_ms());
    RateLimit key_rate = {.burst = HUB_SENDER_KEY_BURST, .per_second = HUB_SENDER_KEY_PER_SECOND};
    rate_bucket_init(&user->sender_key_bucket, &key_rate, link_now_ms());
    *out_index = (int32_t)hub->user_count;
    hub->user_count++;
    return ERR_OK;
}

static HubChannel *hub_channel_slot(Hub *hub, uint64_t id, ErrCode *out_err) {
    if (hub->channel_count >= HUB_MAX_CHANNELS) {
        *out_err = ERR_LIMIT_REACHED;
        return NULL;
    }
    bool is_sorted = hub->channel_count == 0 || hub->channels[hub->channel_count - 1].id < id;
    if (id == 0 || !is_sorted) {
        *out_err = ERR_INVALID_ARG;
        return NULL;
    }
    HubChannel *channel = &hub->channels[hub->channel_count];
    memset(channel, 0, sizeof(*channel));
    channel->id = id;
    *out_err = ERR_OK;
    return channel;
}

ErrCode hub_append_channel(Hub *hub, uint64_t id, StrSlice name, int32_t *out_index) {
    if (!proto_channel_name_is_valid(name)) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = ERR_OK;
    HubChannel *channel = hub_channel_slot(hub, id, &err);
    if (channel == NULL) {
        return err;
    }
    memcpy(channel->name, name.ptr, name.len);
    channel->name_len = name.len;
    *out_index = (int32_t)hub->channel_count;
    hub->channel_count++;
    return ERR_OK;
}

ErrCode hub_append_dm_channel(Hub *hub, uint64_t id, uint64_t lo, uint64_t hi, int32_t *out_index) {
    bool are_users_known = hub_find_user_by_id(hub, lo) >= 0 && hub_find_user_by_id(hub, hi) >= 0;
    if (lo == 0 || lo > hi || !are_users_known || hub_find_dm(hub, lo, hi) >= 0) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = ERR_OK;
    HubChannel *channel = hub_channel_slot(hub, id, &err);
    if (channel == NULL) {
        return err;
    }
    channel->is_dm = true;
    channel->dm_user_ids[0] = lo;
    channel->dm_user_ids[1] = hi;
    *out_index = (int32_t)hub->channel_count;
    hub->channel_count++;
    return ERR_OK;
}

ErrCode hub_append_group_dm_channel(Hub *hub, uint64_t id, int32_t *out_index) {
    ErrCode err = ERR_OK;
    HubChannel *channel = hub_channel_slot(hub, id, &err);
    if (channel == NULL) {
        return err;
    }
    channel->is_group_dm = true;
    channel->visibility = PROTO_VISIBILITY_PRIVATE;
    *out_index = (int32_t)hub->channel_count;
    hub->channel_count++;
    return ERR_OK;
}

int32_t hub_find_dm(const Hub *hub, uint64_t user_a, uint64_t user_b) {
    uint64_t lo = (user_a < user_b) ? user_a : user_b;
    uint64_t hi = (user_a < user_b) ? user_b : user_a;
    for (uint32_t i = 0; i < hub->channel_count; i++) {
        const HubChannel *ch = &hub->channels[i];
        if (ch->is_dm && ch->dm_user_ids[0] == lo && ch->dm_user_ids[1] == hi) {
            return (int32_t)i;
        }
    }
    return -1;
}
