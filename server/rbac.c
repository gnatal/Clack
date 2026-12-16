#include "rbac.h"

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
    return false;  // Members and guests: no admin operation at all.
}

bool rbac_op_permission(ProtoAdminOp op, bool targets_workspace, RbacPermission *out_permission) {
    RbacPermission p = RBAC_MANAGE_USERS;
    switch (op) {
    case PROTO_ADMIN_LIST_USERS:
    case PROTO_ADMIN_DEACTIVATE:
    case PROTO_ADMIN_REACTIVATE:
    case PROTO_ADMIN_RESET_CODE:
    case PROTO_ADMIN_REVOKE_SESSIONS:
        p = RBAC_MANAGE_USERS;
        break;
    case PROTO_ADMIN_SET_QUOTA:
        p = targets_workspace ? RBAC_MANAGE_RETENTION : RBAC_MANAGE_USERS;
        break;
    case PROTO_ADMIN_SET_ROLE:
        p = RBAC_ASSIGN_ROLES;  // Granting OWNER is checked by rbac_can_set_role.
        break;
    case PROTO_ADMIN_CHANNEL_POSTING:
    case PROTO_ADMIN_CHANNEL_MANAGER:
    case PROTO_ADMIN_CHANNEL_ARCHIVE:
    case PROTO_ADMIN_CHANNEL_DELETE:
    case PROTO_ADMIN_LIST_CHANNELS:
        p = RBAC_MANAGE_CHANNELS;
        break;
    case PROTO_ADMIN_EMOTE_DELETE:
    case PROTO_ADMIN_EMOTE_RENAME:
    case PROTO_ADMIN_SET_EMOJI_POLICY:
        p = RBAC_MANAGE_EMOTES;
        break;
    case PROTO_ADMIN_SET_RETENTION:
    case PROTO_ADMIN_RUN_RETENTION:
        p = RBAC_MANAGE_RETENTION;
        break;
    case PROTO_ADMIN_AUDIT_QUERY:
        p = RBAC_VIEW_AUDIT;
        break;
    case PROTO_ADMIN_REPORT_LIST:
    case PROTO_ADMIN_REPORT_RESOLVE:
        p = RBAC_MODERATE;
        break;
    case PROTO_ADMIN_STORAGE_STATS:
        p = RBAC_VIEW_STORAGE;
        break;
    case PROTO_ADMIN_EXPORT:
        p = targets_workspace ? RBAC_EXPORT_WORKSPACE : RBAC_EXPORT_USER;
        break;
    case PROTO_ADMIN_BARRIER_SET:
    case PROTO_ADMIN_LIST_BARRIERS:
        p = RBAC_MANAGE_BARRIERS;
        break;
    default:
        return false;
    }
    *out_permission = p;
    return true;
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
    // Guests become members by invitation, not by a role change.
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
    return is_privileged;  // An unknown policy is as strict as the strictest.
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
