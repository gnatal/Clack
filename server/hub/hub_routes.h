#ifndef CLACK_SERVER_HUB_HUB_ROUTES_H
#define CLACK_SERVER_HUB_HUB_ROUTES_H

#include <stdbool.h>
#include <stddef.h>

#include "hub/hub_ctx.h"

#define HUB_ROUTE_SLOTS 256u

typedef ErrCode (*HubPacketHandler)(Hub *hub, HubConn *conn, const Packet *packet);

typedef enum {
    HUB_ROUTE_UNSET = 0,
    HUB_ROUTE_OUTBOUND,
    HUB_ROUTE_PRE_AUTH,
    HUB_ROUTE_TOTP,
    HUB_ROUTE_CHAT,
    HUB_ROUTE_DATA,
    HUB_ROUTE_FED,
} HubRouteAccess;

typedef enum {
    HUB_ROUTE_LIMIT_NONE = 0,
    HUB_ROUTE_LIMIT_SIGNAL,
} HubRouteLimit;

typedef struct {
    HubRouteAccess access;
    HubRouteLimit limit;
    HubPacketHandler handle;
} HubRoute;

typedef enum {
    HUB_CONN_FED,
    HUB_CONN_TOTP_PENDING,
    HUB_CONN_AUTH_PENDING,
    HUB_CONN_UNAUTHED,
    HUB_CONN_DATA,
    HUB_CONN_CHAT,
} HubConnPhase;

const HubRoute *hub_route_find(PacketType type);
HubConnPhase hub_conn_phase(const HubConn *conn);
bool hub_route_admits(HubRouteAccess access, HubConnPhase phase);
void hub_route_init_conn(HubConn *conn, int64_t now_ms);
bool hub_route_within_limit(HubConn *conn, HubRouteLimit limit, int64_t now_ms);

#endif
