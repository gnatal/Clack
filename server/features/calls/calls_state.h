#ifndef CLACK_SERVER_FEATURES_CALLS_CALLS_STATE_H
#define CLACK_SERVER_FEATURES_CALLS_CALLS_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "hub/hub_limits.h"
#include "net/protocol.h"
#include "platform/plat_udp.h"

#define HUB_CALL_RING_TIMEOUT_MS   45000ll
#define HUB_HUDDLE_MAX_BYTES_PER_SEC (512u * 1024u)
#define HUB_HUDDLE_AUDIO_HEADROOM    (32u * 1024u)

typedef struct {
    bool is_active;
    int32_t user_index;
    uint64_t user_id;
    uint64_t conn_serial;
    uint8_t state_flags;
    uint8_t media_pubkey[PROTO_KEY_BYTES];
    uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
    bool has_udp;
    PlatUdpAddr udp_addr;
    int64_t rate_window_start_ms;
    uint64_t rate_window_bytes;
    uint64_t dropped_packets;
} HubHuddleParticipant;

typedef struct {
    bool is_active;
    uint64_t huddle_id;
    uint64_t channel_id;
    int32_t channel_index;
    uint64_t thread_id;
    uint8_t participant_count;
    HubHuddleParticipant participants[PROTO_HUDDLE_MAX_PARTICIPANTS];
} HubHuddle;

typedef struct {
    bool is_active;
    bool is_answered;
    uint64_t call_id;
    uint64_t channel_id;
    int32_t channel_index;
    int32_t caller_user_index;
    uint64_t caller_conn_serial;
    int32_t callee_user_index;
    uint64_t callee_conn_serial;
    bool want_video;
    bool caller_relay_only;
    bool callee_relay_only;
    uint8_t caller_pubkey[PROTO_KEY_BYTES];
    uint8_t caller_ip[PROTO_IP_BYTES];
    uint16_t caller_udp_port;
    uint8_t caller_relay_token[PROTO_RELAY_TOKEN_BYTES];
    uint8_t callee_relay_token[PROTO_RELAY_TOKEN_BYTES];
    bool has_caller_udp;
    PlatUdpAddr caller_udp_addr;
    bool has_callee_udp;
    PlatUdpAddr callee_udp_addr;
    int64_t ring_deadline_ms;
} HubCall;

typedef struct {
    int udp_fd;
    int udp_fd_v6;
    uint16_t udp_port;
    HubCall *calls;
    HubHuddle *huddles;
    uint64_t next_call_id;
} HubCallState;

#endif
