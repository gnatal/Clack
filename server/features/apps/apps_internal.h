#ifndef CLACK_SERVER_FEATURES_APPS_APPS_INTERNAL_H
#define CLACK_SERVER_FEATURES_APPS_APPS_INTERNAL_H

#include "features/apps/apps_api.h"

void hub_apps_drop_commands(Hub *hub, int32_t bot_index);
void hub_apps_drop_interactions(Hub *hub, uint64_t bot_id);
int32_t hub_apps_named_channel(const Hub *hub, uint64_t channel_id);
bool hub_apps_bot_is_online(const Hub *hub, int32_t bot_index);
uint32_t hub_apps_count_commands(const Hub *hub, uint64_t bot_id);

ErrCode hub_admin_webhook_create(const AdminRequest *req);
ErrCode hub_admin_webhook_list(const AdminRequest *req);
ErrCode hub_admin_webhook_revoke(const AdminRequest *req);
void hub_apps_drop_webhooks(Hub *hub, uint64_t bot_id);
void hub_hooks_route(Hub *hub, HubHttpConn *conn);

#endif
