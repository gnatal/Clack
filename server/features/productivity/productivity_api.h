#ifndef CLACK_SERVER_FEATURES_PRODUCTIVITY_PRODUCTIVITY_API_H
#define CLACK_SERVER_FEATURES_PRODUCTIVITY_PRODUCTIVITY_API_H

#include "hub/hub_ctx.h"

ErrCode hub_handle_pin_set(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_typing(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_read_cursor(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_scheduled_create(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_scheduled_cancel(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_scheduled_list(Hub *hub, HubConn *conn);
ErrCode hub_handle_bookmark_sync(Hub *hub, HubConn *conn, const Packet *packet);
void hub_boot_pins(Hub *hub, HubConn *conn);
void hub_boot_read_cursors(Hub *hub, HubConn *conn);
void hub_boot_bookmarks(Hub *hub, HubConn *conn);
void hub_scheduled_refresh_next(Hub *hub);
void hub_scheduled_tick(Hub *hub);
void hub_productivity_init_conn(HubConn *conn, int64_t now_ms);

#endif
