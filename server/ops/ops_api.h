#ifndef CLACK_SERVER_OPS_OPS_API_H
#define CLACK_SERVER_OPS_OPS_API_H

#include "hub/hub_ctx.h"
#include "ops/hub_metrics.h"
#include "platform/plat_net.h"

ErrCode hub_ops_init(Hub *hub);
void hub_reload(Hub *hub);
void hub_maintenance(Hub *hub, int64_t now_ms);
ErrCode hub_admin_open(Hub *hub);
void hub_admin_close(Hub *hub);
size_t hub_admin_poll_fds(const Hub *hub, PlatPollFd *fds);
void hub_admin_on_poll(Hub *hub, const PlatPollFd *fds, size_t count, int64_t now_ms);
int64_t hub_admin_next_deadline(const Hub *hub);
void hub_collect_gauges(Hub *hub, HubGauges *out);
void hub_admin_respond(HubAdminConn *c, int status, const char *reason, const char *content_type,
                       const char *body, size_t body_len);

void hub_admin_respond_text(HubAdminConn *c, int status, const char *reason, const char *text);

#endif
