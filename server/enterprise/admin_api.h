#ifndef CLACK_SERVER_ENTERPRISE_ADMIN_API_H
#define CLACK_SERVER_ENTERPRISE_ADMIN_API_H

#include "hub/hub_ctx.h"
#include "enterprise/audit_log.h"

ErrCode hub_load_admin_state(Hub *hub);
void hub_admin_free(Hub *hub);
ProtoRole hub_user_effective_role(const HubUser *user);
ProtoRole hub_user_role(const Hub *hub, int32_t user_index);
bool hub_user_is_admin(const Hub *hub, int32_t user_index);
bool hub_is_channel_manager(const HubChannel *channel, uint64_t user_id);
bool hub_may_manage_channel(const Hub *hub, int32_t user_index, int32_t channel_index, bool is_delete);
uint64_t hub_user_quota(const Hub *hub, int32_t user_index);
ErrCode hub_handle_admin(Hub *hub, HubConn *conn, const Packet *packet);
void hub_note_new_account(Hub *hub, int32_t user_index);
void hub_audit(Hub *hub, uint64_t actor_id, AuditAction action, AuditTarget target_kind, uint64_t target_id,
               StrSlice detail);

void hub_fill_policy(Hub *hub, Packet *workspace_info);
ErrCode hub_export_run(Hub *hub, uint64_t user_id, char *out_name, size_t name_cap, uint64_t *out_bytes);
ErrCode hub_sso_init(Hub *hub);
void hub_sso_free(Hub *hub);
ErrCode hub_sso_start(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_provision_external_account(Hub *hub, StrSlice name, StrSlice subject, AuditAction action,
                                       int32_t *out_index);

bool hub_scim_is_request(const HubAdminConn *c);
bool hub_scim_request_complete(const HubAdminConn *c);
void hub_scim_route(Hub *hub, HubAdminConn *c);
bool hub_sso_is_enabled(const Hub *hub);

#endif
