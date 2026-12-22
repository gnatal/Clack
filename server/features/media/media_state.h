#ifndef CLACK_SERVER_FEATURES_MEDIA_MEDIA_STATE_H
#define CLACK_SERVER_FEATURES_MEDIA_MEDIA_STATE_H

#include <stdint.h>

#include "core/attachment.h"
#include "core/emoji_data.h"
#include "net/protocol.h"

#define HUB_MAX_REACTIONS_PER_MESSAGE 20u

typedef struct {
    uint64_t id;
    uint64_t creator_id;
    char name[EMOJI_MAX_NAME_BYTES + 1];
    size_t name_len;
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;
} HubEmote;

typedef struct {
    HubEmote *emotes;
    uint32_t emote_count;
    uint64_t last_reaction_seq;
    ProtoEmojiPolicy emoji_policy;
} HubEmojiState;

#endif
