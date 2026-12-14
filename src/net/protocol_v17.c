// Wire protocol v17 (Part 19): Group Huddles (drop-in channel rooms, SFU
// encrypted media relay, pairwise X25519 group media key exchange, huddle
// threads, screen-share flag, and recording disclosure).
// See documentation/protocol_v17.md.

#include <string.h>

#include "net/protocol_internal.h"

bool proto_v17_owns(PacketType type) {
    switch (type) {
    case PACKET_HUDDLE_START:
    case PACKET_HUDDLE_JOIN:
    case PACKET_HUDDLE_LEAVE:
    case PACKET_HUDDLE_STATE:
    case PACKET_HUDDLE_KEY:
    case PACKET_HUDDLE_PARTICIPANTS:
        return true;
    default:
        return false;
    }
}

bool proto_v17_is_bidirectional(uint8_t type) {
    return type == (uint8_t)PACKET_HUDDLE_STATE || type == (uint8_t)PACKET_HUDDLE_KEY;
}

static bool proto_huddle_flags_valid(uint8_t flags) {
    return (flags & (uint8_t)~PROTO_HUDDLE_FLAGS_MASK) == 0;
}

bool proto_v17_is_encodable(const Packet *p) {
    switch (p->type) {
    case PACKET_HUDDLE_START:
        return p->data.huddle_start.channel_id != 0;
    case PACKET_HUDDLE_JOIN:
        return p->data.huddle_join.huddle_id != 0;
    case PACKET_HUDDLE_LEAVE:
        return p->data.huddle_leave.huddle_id != 0;
    case PACKET_HUDDLE_STATE:
        return p->data.huddle_state.huddle_id != 0 &&
               proto_huddle_flags_valid(p->data.huddle_state.state_flags);
    case PACKET_HUDDLE_KEY:
        return p->data.huddle_key.huddle_id != 0 &&
               p->data.huddle_key.peer_user_id != 0 &&
               p->data.huddle_key.epoch != 0;
    case PACKET_HUDDLE_PARTICIPANTS: {
        const uint8_t count = p->data.huddle_participants.count;
        if (p->data.huddle_participants.channel_id == 0 ||
            count > PROTO_HUDDLE_MAX_PARTICIPANTS) {
            return false;
        }
        if (p->data.huddle_participants.huddle_id == 0 && count != 0) {
            return false;
        }
        for (uint8_t i = 0; i < count; i++) {
            const ProtoHuddleMember *m = &p->data.huddle_participants.members[i];
            if (m->user_id == 0 || !proto_huddle_flags_valid(m->state_flags)) {
                return false;
            }
        }
        return true;
    }
    default:
        return false;
    }
}

void proto_v17_write_body(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_HUDDLE_START:
        writer_u64(w, p->data.huddle_start.channel_id);
        writer_u64(w, p->data.huddle_start.thread_id);
        writer_u8(w, p->data.huddle_start.want_video ? 1u : 0u);
        writer_bytes(w, p->data.huddle_start.media_pubkey, PROTO_KEY_BYTES);
        break;
    case PACKET_HUDDLE_JOIN:
        writer_u64(w, p->data.huddle_join.huddle_id);
        writer_u8(w, p->data.huddle_join.want_video ? 1u : 0u);
        writer_bytes(w, p->data.huddle_join.media_pubkey, PROTO_KEY_BYTES);
        break;
    case PACKET_HUDDLE_LEAVE:
        writer_u64(w, p->data.huddle_leave.huddle_id);
        break;
    case PACKET_HUDDLE_STATE:
        writer_u64(w, p->data.huddle_state.huddle_id);
        writer_u64(w, p->data.huddle_state.user_id);
        writer_u64(w, p->data.huddle_state.thread_id);
        writer_u8(w, p->data.huddle_state.state_flags);
        break;
    case PACKET_HUDDLE_KEY:
        writer_u64(w, p->data.huddle_key.huddle_id);
        writer_u64(w, p->data.huddle_key.peer_user_id);
        writer_u32(w, p->data.huddle_key.epoch);
        writer_bytes(w, p->data.huddle_key.sealed_key, PROTO_HUDDLE_SEALED_KEY_BYTES);
        break;
    case PACKET_HUDDLE_PARTICIPANTS:
        writer_u64(w, p->data.huddle_participants.huddle_id);
        writer_u64(w, p->data.huddle_participants.channel_id);
        writer_u64(w, p->data.huddle_participants.thread_id);
        writer_u16(w, p->data.huddle_participants.relay_udp_port);
        writer_bytes(w, p->data.huddle_participants.relay_token, PROTO_RELAY_TOKEN_BYTES);
        writer_u8(w, p->data.huddle_participants.count);
        for (uint8_t i = 0; i < p->data.huddle_participants.count; i++) {
            const ProtoHuddleMember *m = &p->data.huddle_participants.members[i];
            writer_u64(w, m->user_id);
            writer_u8(w, m->state_flags);
            writer_bytes(w, m->media_pubkey, PROTO_KEY_BYTES);
        }
        break;
    default:
        break;
    }
}

static bool reader_huddle_state(Reader *r, Packet *p, bool require_user_id) {
    if (!reader_id(r, &p->data.huddle_state.huddle_id) ||
        !reader_u64(r, &p->data.huddle_state.user_id) ||
        !reader_u64(r, &p->data.huddle_state.thread_id) ||
        !reader_u8(r, &p->data.huddle_state.state_flags) ||
        !proto_huddle_flags_valid(p->data.huddle_state.state_flags)) {
        return false;
    }
    if (require_user_id && p->data.huddle_state.user_id == 0) {
        return false;
    }
    return true;
}

static bool reader_huddle_key(Reader *r, Packet *p) {
    return reader_id(r, &p->data.huddle_key.huddle_id) &&
           reader_id(r, &p->data.huddle_key.peer_user_id) &&
           reader_u32(r, &p->data.huddle_key.epoch) &&
           p->data.huddle_key.epoch != 0 &&
           reader_fixed_bytes(r, p->data.huddle_key.sealed_key, PROTO_HUDDLE_SEALED_KEY_BYTES);
}

bool proto_v17_decode_to_server(Reader *r, Packet *p) {
    switch (p->type) {
    case PACKET_HUDDLE_START:
        return reader_id(r, &p->data.huddle_start.channel_id) &&
               reader_u64(r, &p->data.huddle_start.thread_id) &&
               reader_bool(r, &p->data.huddle_start.want_video) &&
               reader_fixed_bytes(r, p->data.huddle_start.media_pubkey, PROTO_KEY_BYTES);
    case PACKET_HUDDLE_JOIN:
        return reader_id(r, &p->data.huddle_join.huddle_id) &&
               reader_bool(r, &p->data.huddle_join.want_video) &&
               reader_fixed_bytes(r, p->data.huddle_join.media_pubkey, PROTO_KEY_BYTES);
    case PACKET_HUDDLE_LEAVE:
        return reader_id(r, &p->data.huddle_leave.huddle_id);
    case PACKET_HUDDLE_STATE:
        return reader_huddle_state(r, p, false);
    case PACKET_HUDDLE_KEY:
        return reader_huddle_key(r, p);
    default:
        return false;
    }
}

bool proto_v17_decode_to_client(Reader *r, Packet *p) {
    switch (p->type) {
    case PACKET_HUDDLE_STATE:
        return reader_huddle_state(r, p, true);
    case PACKET_HUDDLE_KEY:
        return reader_huddle_key(r, p);
    case PACKET_HUDDLE_PARTICIPANTS: {
        if (!reader_u64(r, &p->data.huddle_participants.huddle_id) ||
            !reader_id(r, &p->data.huddle_participants.channel_id) ||
            !reader_u64(r, &p->data.huddle_participants.thread_id) ||
            !reader_u16(r, &p->data.huddle_participants.relay_udp_port) ||
            !reader_fixed_bytes(r, p->data.huddle_participants.relay_token, PROTO_RELAY_TOKEN_BYTES) ||
            !reader_u8(r, &p->data.huddle_participants.count) ||
            p->data.huddle_participants.count > PROTO_HUDDLE_MAX_PARTICIPANTS) {
            return false;
        }
        if (p->data.huddle_participants.huddle_id == 0 && p->data.huddle_participants.count != 0) {
            return false;
        }
        for (uint8_t i = 0; i < p->data.huddle_participants.count; i++) {
            ProtoHuddleMember *m = &p->data.huddle_participants.members[i];
            if (!reader_id(r, &m->user_id) ||
                !reader_u8(r, &m->state_flags) ||
                !proto_huddle_flags_valid(m->state_flags) ||
                !reader_fixed_bytes(r, m->media_pubkey, PROTO_KEY_BYTES)) {
                return false;
            }
        }
        return true;
    }
    default:
        return false;
    }
}

void proto_v17_frame_header(const Packet *p, ProtoFrameHeader *hdr) {
    switch (p->type) {
    case PACKET_HUDDLE_START:
        hdr->channel_id = p->data.huddle_start.channel_id;
        hdr->message_id = p->data.huddle_start.thread_id;
        break;
    case PACKET_HUDDLE_JOIN:
        hdr->message_id = p->data.huddle_join.huddle_id;
        break;
    case PACKET_HUDDLE_LEAVE:
        hdr->message_id = p->data.huddle_leave.huddle_id;
        break;
    case PACKET_HUDDLE_STATE:
        hdr->message_id = p->data.huddle_state.huddle_id;
        break;
    case PACKET_HUDDLE_KEY:
        hdr->message_id = p->data.huddle_key.huddle_id;
        break;
    case PACKET_HUDDLE_PARTICIPANTS:
        hdr->channel_id = p->data.huddle_participants.channel_id;
        hdr->message_id = p->data.huddle_participants.huddle_id;
        break;
    default:
        break;
    }
}
