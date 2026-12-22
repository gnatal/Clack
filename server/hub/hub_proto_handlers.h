#ifndef CLACK_SERVER_HUB_HUB_PROTO_HANDLERS_H
#define CLACK_SERVER_HUB_HUB_PROTO_HANDLERS_H

#include "hub/hub_ctx.h"

ErrCode hub_handle_create_channel(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_invite(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_open_dm(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_publish_identity(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_send_e2ee(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_send_text(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_backfill_all(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_sync(Hub *hub, HubConn *conn, const Packet *packet);

#endif
