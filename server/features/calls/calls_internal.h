#ifndef CLACK_SERVER_FEATURES_CALLS_CALLS_INTERNAL_H
#define CLACK_SERVER_FEATURES_CALLS_CALLS_INTERNAL_H

#include "hub/hub_ctx.h"

bool hub_call_conn_is_chat(const HubConn *conn);
void hub_huddle_on_conn_close(Hub *hub, const HubConn *conn);
void hub_huddle_cleanup_all(Hub *hub);

#endif
