#include "enterprise/rbac.h"

bool rbac_role_is_known(ProtoRole role) {
    switch (role) {
    case PROTO_ROLE_MEMBER:
    case PROTO_ROLE_ADMIN:
    case PROTO_ROLE_OWNER:
    case PROTO_ROLE_MULTI_GUEST:
    case PROTO_ROLE_SINGLE_GUEST:
        return true;
    }
    return false;
}

bool rbac_role_is_admin(ProtoRole role) {
    return role == PROTO_ROLE_ADMIN || role == PROTO_ROLE_OWNER;
}

static bool rbac_owner_only(RbacPermission permission) {
    return permission == RBAC_ASSIGN_OWNER || permission == RBAC_EXPORT_WORKSPACE ||
           permission == RBAC_MANAGE_BARRIERS;
}

bool rbac_role_has(ProtoRole role, RbacPermission permission) {
    if (role == PROTO_ROLE_OWNER) {
        return true;
    }
    if (role == PROTO_ROLE_ADMIN) {
        return !rbac_owner_only(permission);
    }
    return false;
}

typedef struct {
    ProtoAdminOp op;
    RbacPermission permission;
    RbacPermission workspace_permission;
} RbacOpRule;

static const RbacOpRule RBAC_OP_RULES[] = {
    {PROTO_ADMIN_LIST_USERS, RBAC_MANAGE_USERS, RBAC_MANAGE_USERS},
    {PROTO_ADMIN_DEACTIVATE, RBAC_MANAGE_USERS, RBAC_MANAGE_USERS},
    {PROTO_ADMIN_REACTIVATE, RBAC_MANAGE_USERS, RBAC_MANAGE_USERS},
    {PROTO_ADMIN_RESET_CODE, RBAC_MANAGE_USERS, RBAC_MANAGE_USERS},
    {PROTO_ADMIN_REVOKE_SESSIONS, RBAC_MANAGE_USERS, RBAC_MANAGE_USERS},
    {PROTO_ADMIN_SET_QUOTA, RBAC_MANAGE_USERS, RBAC_MANAGE_RETENTION},
    {PROTO_ADMIN_SET_ROLE, RBAC_ASSIGN_ROLES, RBAC_ASSIGN_ROLES},
    {PROTO_ADMIN_CHANNEL_POSTING, RBAC_MANAGE_CHANNELS, RBAC_MANAGE_CHANNELS},
    {PROTO_ADMIN_CHANNEL_MANAGER, RBAC_MANAGE_CHANNELS, RBAC_MANAGE_CHANNELS},
    {PROTO_ADMIN_CHANNEL_ARCHIVE, RBAC_MANAGE_CHANNELS, RBAC_MANAGE_CHANNELS},
    {PROTO_ADMIN_CHANNEL_DELETE, RBAC_MANAGE_CHANNELS, RBAC_MANAGE_CHANNELS},
    {PROTO_ADMIN_LIST_CHANNELS, RBAC_MANAGE_CHANNELS, RBAC_MANAGE_CHANNELS},
    {PROTO_ADMIN_EMOTE_DELETE, RBAC_MANAGE_EMOTES, RBAC_MANAGE_EMOTES},
    {PROTO_ADMIN_EMOTE_RENAME, RBAC_MANAGE_EMOTES, RBAC_MANAGE_EMOTES},
    {PROTO_ADMIN_SET_EMOJI_POLICY, RBAC_MANAGE_EMOTES, RBAC_MANAGE_EMOTES},
    {PROTO_ADMIN_SET_RETENTION, RBAC_MANAGE_RETENTION, RBAC_MANAGE_RETENTION},
    {PROTO_ADMIN_RUN_RETENTION, RBAC_MANAGE_RETENTION, RBAC_MANAGE_RETENTION},
    {PROTO_ADMIN_AUDIT_QUERY, RBAC_VIEW_AUDIT, RBAC_VIEW_AUDIT},
    {PROTO_ADMIN_REPORT_LIST, RBAC_MODERATE, RBAC_MODERATE},
    {PROTO_ADMIN_REPORT_RESOLVE, RBAC_MODERATE, RBAC_MODERATE},
    {PROTO_ADMIN_STORAGE_STATS, RBAC_VIEW_STORAGE, RBAC_VIEW_STORAGE},
    {PROTO_ADMIN_EXPORT, RBAC_EXPORT_USER, RBAC_EXPORT_WORKSPACE},
    {PROTO_ADMIN_BARRIER_SET, RBAC_MANAGE_BARRIERS, RBAC_MANAGE_BARRIERS},
    {PROTO_ADMIN_LIST_BARRIERS, RBAC_MANAGE_BARRIERS, RBAC_MANAGE_BARRIERS},
    {PROTO_ADMIN_BOT_CREATE, RBAC_MANAGE_APPS, RBAC_MANAGE_APPS},
    {PROTO_ADMIN_BOT_LIST, RBAC_MANAGE_APPS, RBAC_MANAGE_APPS},
    {PROTO_ADMIN_BOT_SCOPES, RBAC_MANAGE_APPS, RBAC_MANAGE_APPS},
    {PROTO_ADMIN_BOT_ROTATE, RBAC_MANAGE_APPS, RBAC_MANAGE_APPS},
    {PROTO_ADMIN_BOT_REVOKE, RBAC_MANAGE_APPS, RBAC_MANAGE_APPS},
    {PROTO_ADMIN_BOT_CHANNEL, RBAC_MANAGE_APPS, RBAC_MANAGE_APPS},
    {PROTO_ADMIN_WEBHOOK_CREATE, RBAC_MANAGE_APPS, RBAC_MANAGE_APPS},
    {PROTO_ADMIN_WEBHOOK_LIST, RBAC_MANAGE_APPS, RBAC_MANAGE_APPS},
    {PROTO_ADMIN_WEBHOOK_REVOKE, RBAC_MANAGE_APPS, RBAC_MANAGE_APPS},
    {PROTO_ADMIN_DELIVERY_LIST, RBAC_MANAGE_APPS, RBAC_MANAGE_APPS},
};

bool rbac_op_permission(ProtoAdminOp op, bool targets_workspace, RbacPermission *out_permission) {
    for (size_t i = 0; i < sizeof(RBAC_OP_RULES) / sizeof(RBAC_OP_RULES[0]); i++) {
        if (RBAC_OP_RULES[i].op == op) {
            const RbacOpRule *rule = &RBAC_OP_RULES[i];
            *out_permission = targets_workspace ? rule->workspace_permission : rule->permission;
            return true;
        }
    }
    return false;
}

bool rbac_can_act_on(ProtoRole actor, ProtoRole target_role) {
    if (!rbac_role_is_admin(actor) || !rbac_role_is_known(target_role)) {
        return false;
    }
    if (target_role == PROTO_ROLE_OWNER) {
        return actor == PROTO_ROLE_OWNER;
    }
    return true;
}

static bool rbac_is_assignable(ProtoRole role) {
    return role == PROTO_ROLE_MEMBER || role == PROTO_ROLE_ADMIN || role == PROTO_ROLE_OWNER;
}

bool rbac_can_set_role(ProtoRole actor, ProtoRole current, ProtoRole wanted) {
    if (!rbac_is_assignable(current) || !rbac_is_assignable(wanted) || !rbac_can_act_on(actor, current)) {
        return false;
    }
    if (wanted == PROTO_ROLE_OWNER || current == PROTO_ROLE_OWNER) {
        return actor == PROTO_ROLE_OWNER;
    }
    return rbac_role_has(actor, RBAC_ASSIGN_ROLES);
}

bool rbac_channel_manager_may(ProtoAdminOp op) {
    return op == PROTO_ADMIN_CHANNEL_POSTING;
}

bool rbac_can_post(ProtoPostingPolicy policy, ProtoRole role, bool is_manager, bool is_creator,
                   bool is_thread_reply) {
    bool is_privileged = rbac_role_is_admin(role) || is_manager || is_creator;
    switch (policy) {
    case PROTO_POST_EVERYONE:
        return true;
    case PROTO_POST_MANAGERS:
        return is_privileged;
    case PROTO_POST_MANAGERS_THREADS_OPEN:
        return is_privileged || is_thread_reply;
    }
    return is_privileged;
}

const char *rbac_role_name(ProtoRole role) {
    switch (role) {
    case PROTO_ROLE_MEMBER:       return "member";
    case PROTO_ROLE_ADMIN:        return "admin";
    case PROTO_ROLE_OWNER:        return "owner";
    case PROTO_ROLE_MULTI_GUEST:  return "multi_guest";
    case PROTO_ROLE_SINGLE_GUEST: return "single_guest";
    }
    return "unknown";
}
