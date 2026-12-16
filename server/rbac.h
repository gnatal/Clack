#ifndef CLACK_SERVER_RBAC_H
#define CLACK_SERVER_RBAC_H

#include <stdbool.h>

#include "net/protocol.h"

// Part 21: role-based access control as pure functions over ProtoRole, so
// the whole permission matrix is unit-testable without a hub. The hub reads
// the actor's role from its own tables (loaded from server_db) on every
// admin request; nothing a client sends can raise it.
//
//   OWNER         everything, including granting and removing OWNER.
//   ADMIN         every admin operation except: touching an owner, granting
//                 OWNER, exporting the whole workspace, information barriers.
//   MEMBER        no admin operations. Channel managers (per channel) may
//                 post in restricted channels and change their channel's
//                 posting policy.
//   *_GUEST       no admin operations.

typedef enum {
    RBAC_MANAGE_USERS = 1,    // Deactivate, reactivate, reset codes, sessions, quotas.
    RBAC_ASSIGN_ROLES,        // MEMBER <-> ADMIN.
    RBAC_ASSIGN_OWNER,        // Grant or remove OWNER.
    RBAC_MANAGE_CHANNELS,     // Posting policy, managers, archive, delete, list all.
    RBAC_MANAGE_EMOTES,       // Delete, rename, who may add.
    RBAC_MANAGE_RETENTION,    // Rules and running the GC.
    RBAC_VIEW_AUDIT,
    RBAC_MODERATE,            // The report queue.
    RBAC_VIEW_STORAGE,
    RBAC_EXPORT_USER,         // One person's data.
    RBAC_EXPORT_WORKSPACE,
    RBAC_MANAGE_BARRIERS,
} RbacPermission;

bool rbac_role_is_known(ProtoRole role);
// Lowercase name for audit details and logs ("owner", "admin", ...).
const char *rbac_role_name(ProtoRole role);
bool rbac_role_is_admin(ProtoRole role);  // ADMIN or OWNER.
bool rbac_role_has(ProtoRole role, RbacPermission permission);
// The permission an admin operation needs (false for an unknown op).
// EXPORT and SET_QUOTA depend on their target (0 = the whole workspace).
bool rbac_op_permission(ProtoAdminOp op, bool targets_workspace, RbacPermission *out_permission);
// Whether `actor` may change a user whose role is `target_role` at all
// (deactivate, reset, revoke, quota, role). Admins never touch owners;
// nobody acts on a guest's role through SET_ROLE.
bool rbac_can_act_on(ProtoRole actor, ProtoRole target_role);
// SET_ROLE from `current` to `wanted`, by `actor`.
bool rbac_can_set_role(ProtoRole actor, ProtoRole current, ProtoRole wanted);
// Operations a channel's managers (and its creator) may run on that channel
// without being workspace admins: only its posting policy.
bool rbac_channel_manager_may(ProtoAdminOp op);
// Posting in a channel under `policy`.
bool rbac_can_post(ProtoPostingPolicy policy, ProtoRole role, bool is_manager, bool is_creator,
                   bool is_thread_reply);

#endif
