// Part 21: the role-based access control matrix (server/rbac.c).
// The central property: no non-admin role can invoke any admin operation.

#include <stdbool.h>
#include <stdio.h>

#include "rbac.h"
#include "test_util.h"

static const ProtoRole NON_ADMINS[] = {PROTO_ROLE_MEMBER, PROTO_ROLE_MULTI_GUEST, PROTO_ROLE_SINGLE_GUEST};
static const ProtoRole ALL_ROLES[] = {PROTO_ROLE_MEMBER, PROTO_ROLE_ADMIN, PROTO_ROLE_OWNER, PROTO_ROLE_MULTI_GUEST,
                                      PROTO_ROLE_SINGLE_GUEST};
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static void test_non_admins_cannot_invoke_any_admin_op(void) {
    for (uint32_t op = 1; op <= PROTO_ADMIN_OP_MAX; op++) {
        for (int ws = 0; ws < 2; ws++) {
            RbacPermission perm = RBAC_MANAGE_USERS;
            CHECK(rbac_op_permission((ProtoAdminOp)op, ws == 1, &perm));
            for (size_t r = 0; r < COUNT(NON_ADMINS); r++) {
                if (rbac_role_has(NON_ADMINS[r], perm)) {
                    fprintf(stderr, "    role %d may run op %u\n", (int)NON_ADMINS[r], op);
                }
                CHECK(!rbac_role_has(NON_ADMINS[r], perm));
            }
            CHECK(rbac_role_has(PROTO_ROLE_OWNER, perm));  // Owners may do everything.
        }
    }
    // Every permission, not just the ones ops map to.
    for (uint32_t p = RBAC_MANAGE_USERS; p <= RBAC_MANAGE_BARRIERS; p++) {
        for (size_t r = 0; r < COUNT(NON_ADMINS); r++) {
            CHECK(!rbac_role_has(NON_ADMINS[r], (RbacPermission)p));
        }
    }
}

static void test_unknown_ops_and_roles_are_refused(void) {
    RbacPermission perm = RBAC_MANAGE_USERS;
    CHECK(!rbac_op_permission((ProtoAdminOp)0, false, &perm));
    CHECK(!rbac_op_permission((ProtoAdminOp)(PROTO_ADMIN_OP_MAX + 1), false, &perm));
    CHECK(!rbac_op_permission((ProtoAdminOp)255, true, &perm));
    CHECK(!rbac_role_is_known((ProtoRole)9));
    CHECK(!rbac_role_is_admin((ProtoRole)9));
    for (uint32_t p = RBAC_MANAGE_USERS; p <= RBAC_MANAGE_BARRIERS; p++) {
        CHECK(!rbac_role_has((ProtoRole)9, (RbacPermission)p));
    }
}

static void test_admin_limits(void) {
    CHECK(rbac_role_has(PROTO_ROLE_ADMIN, RBAC_MANAGE_USERS));
    CHECK(rbac_role_has(PROTO_ROLE_ADMIN, RBAC_MODERATE));
    CHECK(rbac_role_has(PROTO_ROLE_ADMIN, RBAC_VIEW_AUDIT));
    CHECK(rbac_role_has(PROTO_ROLE_ADMIN, RBAC_EXPORT_USER));
    CHECK(!rbac_role_has(PROTO_ROLE_ADMIN, RBAC_ASSIGN_OWNER));
    CHECK(!rbac_role_has(PROTO_ROLE_ADMIN, RBAC_EXPORT_WORKSPACE));
    CHECK(!rbac_role_has(PROTO_ROLE_ADMIN, RBAC_MANAGE_BARRIERS));
    RbacPermission perm = RBAC_MANAGE_USERS;
    CHECK(rbac_op_permission(PROTO_ADMIN_EXPORT, true, &perm) && perm == RBAC_EXPORT_WORKSPACE);
    CHECK(rbac_op_permission(PROTO_ADMIN_EXPORT, false, &perm) && perm == RBAC_EXPORT_USER);
}

static void test_admins_never_touch_owners(void) {
    CHECK(!rbac_can_act_on(PROTO_ROLE_ADMIN, PROTO_ROLE_OWNER));
    CHECK(rbac_can_act_on(PROTO_ROLE_ADMIN, PROTO_ROLE_MEMBER));
    CHECK(rbac_can_act_on(PROTO_ROLE_ADMIN, PROTO_ROLE_ADMIN));
    CHECK(rbac_can_act_on(PROTO_ROLE_OWNER, PROTO_ROLE_OWNER));
    for (size_t r = 0; r < COUNT(NON_ADMINS); r++) {
        for (size_t t = 0; t < COUNT(ALL_ROLES); t++) {
            CHECK(!rbac_can_act_on(NON_ADMINS[r], ALL_ROLES[t]));
        }
    }
    // Admins promote and demote members/admins, never to or from owner.
    CHECK(rbac_can_set_role(PROTO_ROLE_ADMIN, PROTO_ROLE_MEMBER, PROTO_ROLE_ADMIN));
    CHECK(rbac_can_set_role(PROTO_ROLE_ADMIN, PROTO_ROLE_ADMIN, PROTO_ROLE_MEMBER));
    CHECK(!rbac_can_set_role(PROTO_ROLE_ADMIN, PROTO_ROLE_MEMBER, PROTO_ROLE_OWNER));
    CHECK(!rbac_can_set_role(PROTO_ROLE_ADMIN, PROTO_ROLE_OWNER, PROTO_ROLE_MEMBER));
    CHECK(rbac_can_set_role(PROTO_ROLE_OWNER, PROTO_ROLE_ADMIN, PROTO_ROLE_OWNER));
    CHECK(rbac_can_set_role(PROTO_ROLE_OWNER, PROTO_ROLE_OWNER, PROTO_ROLE_ADMIN));
    // Guests' roles come from their invite, not SET_ROLE; nobody sets a guest role.
    CHECK(!rbac_can_set_role(PROTO_ROLE_OWNER, PROTO_ROLE_MULTI_GUEST, PROTO_ROLE_ADMIN));
    CHECK(!rbac_can_set_role(PROTO_ROLE_OWNER, PROTO_ROLE_MEMBER, PROTO_ROLE_SINGLE_GUEST));
    CHECK(!rbac_can_set_role(PROTO_ROLE_MEMBER, PROTO_ROLE_MEMBER, PROTO_ROLE_ADMIN));
}

static void test_channel_managers(void) {
    CHECK(rbac_channel_manager_may(PROTO_ADMIN_CHANNEL_POSTING));
    for (uint32_t op = 1; op <= PROTO_ADMIN_OP_MAX; op++) {
        if (op != PROTO_ADMIN_CHANNEL_POSTING) {
            CHECK(!rbac_channel_manager_may((ProtoAdminOp)op));
        }
    }
}

static void test_posting_policy(void) {
    // Everyone.
    CHECK(rbac_can_post(PROTO_POST_EVERYONE, PROTO_ROLE_MEMBER, false, false, false));
    CHECK(rbac_can_post(PROTO_POST_EVERYONE, PROTO_ROLE_SINGLE_GUEST, false, false, false));
    // Announcement channel: a regular member is blocked, top level and threads.
    CHECK(!rbac_can_post(PROTO_POST_MANAGERS, PROTO_ROLE_MEMBER, false, false, false));
    CHECK(!rbac_can_post(PROTO_POST_MANAGERS, PROTO_ROLE_MEMBER, false, false, true));
    CHECK(!rbac_can_post(PROTO_POST_MANAGERS, PROTO_ROLE_MULTI_GUEST, false, false, false));
    CHECK(rbac_can_post(PROTO_POST_MANAGERS, PROTO_ROLE_MEMBER, true, false, false));   // Manager.
    CHECK(rbac_can_post(PROTO_POST_MANAGERS, PROTO_ROLE_MEMBER, false, true, false));   // Creator.
    CHECK(rbac_can_post(PROTO_POST_MANAGERS, PROTO_ROLE_ADMIN, false, false, false));
    CHECK(rbac_can_post(PROTO_POST_MANAGERS, PROTO_ROLE_OWNER, false, false, false));
    // Threads open.
    CHECK(!rbac_can_post(PROTO_POST_MANAGERS_THREADS_OPEN, PROTO_ROLE_MEMBER, false, false, false));
    CHECK(rbac_can_post(PROTO_POST_MANAGERS_THREADS_OPEN, PROTO_ROLE_MEMBER, false, false, true));
    // An unknown policy is as strict as the strictest.
    CHECK(!rbac_can_post((ProtoPostingPolicy)7, PROTO_ROLE_MEMBER, false, false, true));
    CHECK(rbac_can_post((ProtoPostingPolicy)7, PROTO_ROLE_ADMIN, false, false, false));
}

int main(void) {
    RUN_TEST(test_non_admins_cannot_invoke_any_admin_op);
    RUN_TEST(test_unknown_ops_and_roles_are_refused);
    RUN_TEST(test_admin_limits);
    RUN_TEST(test_admins_never_touch_owners);
    RUN_TEST(test_channel_managers);
    RUN_TEST(test_posting_policy);
    return test_finish("rbac");
}
