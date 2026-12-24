#ifndef CLACK_SERVER_OPS_OPS_API_H
#define CLACK_SERVER_OPS_OPS_API_H

#include "hub/hub_ctx.h"
#include "ops/hub_metrics.h"
#include "platform/plat_net.h"

ErrCode hub_ops_init(Hub *hub);
void hub_reload(Hub *hub);
void hub_maintenance(Hub *hub, int64_t now_ms);
ErrCode hub_admin_open(Hub *hub);
void hub_collect_gauges(Hub *hub, HubGauges *out);

#endif
