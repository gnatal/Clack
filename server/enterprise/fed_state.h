#ifndef CLACK_SERVER_ENTERPRISE_FED_STATE_H
#define CLACK_SERVER_ENTERPRISE_FED_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "hub/hub_limits.h"
#include "hub/hub_model.h"
#include "net/tls.h"

#define HUB_FED_RELAY_MAP_CAP 256u

typedef struct {
    uint64_t crypto_id;
    uint64_t remote_id;
    uint64_t local_id;
} HubFedRelayEntry;

typedef struct {
    HubConn *conn;
    int dial_fd;
    int64_t next_dial_ms;
    uint64_t tx_seq;
    uint64_t rx_seq;
    bool has_hello_in;
    bool has_hello_out;
    int32_t channel_index;
    uint64_t crypto_id;
    int32_t channel_indexes[HUB_MAX_FED_CHANNELS];
    uint64_t crypto_ids[HUB_MAX_FED_CHANNELS];
    uint32_t channel_count;
    HubFedRelayEntry relay_map[HUB_FED_RELAY_MAP_CAP];
    uint32_t relay_map_pos;
    uint32_t relay_map_count;
    TlsContext *tls_client_ctx;
} HubFedLink;

typedef struct {
    HubFedLink links[HUB_MAX_FED_PEERS];
} HubFedState;

#endif
