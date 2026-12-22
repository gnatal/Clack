#ifndef CLACK_SERVER_HUB_RBAC_H
#define CLACK_SERVER_HUB_RBAC_H

#include "hub/hub_ctx.h"
#include "enterprise/audit_log.h"
#include "enterprise/rbac.h"

typedef struct {
    Hub *hub;
    HubConn *conn;
    const Packet *packet;
    int32_t actor_index;
    uint64_t actor_id;
    ProtoRole actor_role;
} AdminRequest;

#define HUB_ADMIN_OK 0u
void hub_admin_reply(const AdminRequest *req, uint8_t error, uint64_t target_id, uint64_t value, StrSlice text);
void hub_admin_done(const AdminRequest *req);
void hub_admin_list_done(const AdminRequest *req, uint32_t count, bool has_more, uint64_t next_cursor);
void hub_admin_audit(const AdminRequest *req, AuditAction action, AuditTarget kind, uint64_t target_id,
                     StrSlice detail);
void hub_broadcast_workspace_info(Hub *hub);

ErrCode hub_admin_run_op(const AdminRequest *req);

#endif
