#ifndef CLACK_SERVER_FEATURES_CALLS_CALLS_API_H
#define CLACK_SERVER_FEATURES_CALLS_CALLS_API_H

#include "hub/hub_ctx.h"

ErrCode hub_call_open_udp(Hub *hub);
void hub_call_on_udp_readable(Hub *hub, int fd);
ErrCode hub_handle_call_start(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_call_accept(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_call_hangup(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_call_media_state(Hub *hub, HubConn *conn, const Packet *packet);
void hub_call_on_conn_close(Hub *hub, const HubConn *conn);
void hub_call_check_deadlines(Hub *hub, int64_t now);
int64_t hub_call_next_deadline(const Hub *hub);
void hub_call_cleanup_all(Hub *hub);
ErrCode hub_handle_huddle_start(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_huddle_join(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_huddle_leave(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_huddle_state(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_huddle_key(Hub *hub, HubConn *conn, const Packet *packet);
void hub_boot_huddles(Hub *hub, HubConn *conn);

#endif
