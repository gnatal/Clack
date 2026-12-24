#ifndef CLACK_SERVER_RBAC_H
#define CLACK_SERVER_RBAC_H

#include <stdbool.h>

#include "net/protocol.h"

typedef enum {
    RBAC_MANAGE_USERS = 1,
    RBAC_ASSIGN_ROLES,
    RBAC_ASSIGN_OWNER,
    RBAC_MANAGE_CHANNELS,
    RBAC_MANAGE_EMOTES,
    RBAC_MANAGE_RETENTION,
    RBAC_VIEW_AUDIT,
    RBAC_MODERATE,
    RBAC_VIEW_STORAGE,
    RBAC_EXPORT_USER,
    RBAC_EXPORT_WORKSPACE,
    RBAC_MANAGE_BARRIERS,
    RBAC_MANAGE_APPS,
} RbacPermission;

bool rbac_role_is_known(ProtoRole role);
const char *rbac_role_name(ProtoRole role);
bool rbac_role_is_admin(ProtoRole role);
bool rbac_role_has(ProtoRole role, RbacPermission permission);
bool rbac_op_permission(ProtoAdminOp op, bool targets_workspace, RbacPermission *out_permission);
bool rbac_can_act_on(ProtoRole actor, ProtoRole target_role);
bool rbac_can_set_role(ProtoRole actor, ProtoRole current, ProtoRole wanted);
bool rbac_channel_manager_may(ProtoAdminOp op);
bool rbac_can_post(ProtoPostingPolicy policy, ProtoRole role, bool is_manager, bool is_creator,
                   bool is_thread_reply);

#endif
