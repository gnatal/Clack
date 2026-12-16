// Part 21 (protocol v19): roles, the signed workspace policy, and the
// PACKET_ADMIN entry point with the user and role operations.
//
// Security model:
//   * Every admin request re-reads the actor's role (and ban/deletion) from
//     server_db before anything else; a stale in-memory copy can never grant
//     more than the database says. The permission check is rbac.c's matrix.
//   * Admins can never act on an owner nor grant OWNER; the last owner can
//     never be demoted or deactivated (the workspace always has one).
//   * Every refusal is written to the audit log (AUDIT_AUTHZ_DENIED) and
//     answered with the same FORBIDDEN, whatever the reason.
//   * Reset codes go to the admin who asked, once (ADMIN_RESULT text); they
//     are never logged or audited.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub_rbac.h"

static const char META_EMOJI_POLICY[] = "emoji_policy";
static const char META_LAST_GC[] = "last_gc";            // u64 BE at_ms || u64 BE bytes.
static const char META_DEFAULT_QUOTA[] = "default_quota";  // u64 BE bytes.

static uint64_t hub_be64(const uint8_t *in) {
    uint64_t v = 0;
    for (size_t i = 0; i < 8u; i++) {
        v = (v << 8u) | in[i];
    }
    return v;
}

// ===========================================================================
// Roles
// ===========================================================================

ProtoRole hub_user_effective_role(const HubUser *user) {
    switch (user->guest_kind) {
    case PROTO_GUEST_MULTI:
        return PROTO_ROLE_MULTI_GUEST;
    case PROTO_GUEST_SINGLE:
        return PROTO_ROLE_SINGLE_GUEST;
    case PROTO_GUEST_NONE:
        break;
    }
    return user->role;
}

ProtoRole hub_user_role(const Hub *hub, int32_t user_index) {
    if (user_index < 0 || (uint32_t)user_index >= hub->user_count) {
        return PROTO_ROLE_SINGLE_GUEST;  // The least privileged answer.
    }
    return hub_user_effective_role(&hub->users[user_index]);
}

bool hub_user_is_admin(const Hub *hub, int32_t user_index) {
    return rbac_role_is_admin(hub_user_role(hub, user_index));
}

bool hub_is_channel_manager(const HubChannel *channel, uint64_t user_id) {
    for (uint8_t i = 0; i < channel->manager_count; i++) {
        if (channel->manager_ids[i] == user_id) {
            return true;
        }
    }
    return false;
}

bool hub_may_manage_channel(const Hub *hub, int32_t user_index, int32_t channel_index, bool is_delete) {
    const HubChannel *channel = &hub->channels[channel_index];
    uint64_t user_id = hub->users[user_index].id;
    if (channel->creator_id == user_id || hub_user_is_admin(hub, user_index)) {
        return true;
    }
    return !is_delete && hub_is_channel_manager(channel, user_id);
}

uint64_t hub_user_quota(const Hub *hub, int32_t user_index) {
    uint64_t own = hub->users[user_index].quota_bytes;
    return (own > 0) ? own : hub->config.user_byte_quota;
}

void hub_audit(Hub *hub, uint64_t actor_id, AuditAction action, AuditTarget target_kind, uint64_t target_id,
               StrSlice detail) {
    AuditEntry entry = {
        .actor_id = actor_id,
        .action = action,
        .target_kind = target_kind,
        .target_id = target_id,
        .detail = detail,
    };
    ErrCode err = audit_append(hub->db, hub_wall_clock_ms(), &entry, NULL);
    if (err != ERR_OK) {
        LOG_ERROR("could not write the audit log: %s", err_str(err));
    }
}

// ===========================================================================
// Startup
// ===========================================================================

static void hub_load_user_admin_row(const SdbUserAdmin *row, void *userdata) {
    Hub *hub = userdata;
    int32_t index = hub_find_user_by_id(hub, row->user_id);
    if (index < 0) {
        return;
    }
    HubUser *user = &hub->users[index];
    bool is_stored_role = row->role == PROTO_ROLE_MEMBER || row->role == PROTO_ROLE_ADMIN ||
                          row->role == PROTO_ROLE_OWNER;
    user->role = is_stored_role ? (ProtoRole)row->role : PROTO_ROLE_MEMBER;  // Unknown: least privilege.
    user->is_banned = row->is_banned;
    user->quota_bytes = row->quota_bytes;
    user->is_sso = row->sso_subject.len > 0;
    user->created_at_ms = row->created_at_ms;
}

static void hub_load_policy_row(uint64_t channel_id, uint64_t policy, void *userdata) {
    Hub *hub = userdata;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch >= 0 && policy <= (uint64_t)PROTO_POST_MANAGERS_THREADS_OPEN) {
        hub->channels[ch].posting_policy = (ProtoPostingPolicy)policy;
    }
}

static void hub_load_manager_row(uint64_t channel_id, uint64_t user_id, void *userdata) {
    Hub *hub = userdata;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || hub_find_user_by_id(hub, user_id) < 0) {
        return;
    }
    HubChannel *channel = &hub->channels[ch];
    if (channel->manager_count < PROTO_MAX_CHANNEL_MANAGERS) {
        channel->manager_ids[channel->manager_count++] = user_id;  // Rows arrive ascending.
    }
}

static void hub_load_retention_row(uint64_t channel_id, uint64_t days, void *userdata) {
    Hub *hub = userdata;
    bool is_valid = days <= PROTO_MAX_RETENTION_DAYS || days == PROTO_RETENTION_KEEP_FOREVER;
    if (!is_valid) {
        return;
    }
    if (channel_id == 0) {
        hub->retention_default_days = (days == PROTO_RETENTION_KEEP_FOREVER) ? 0u : (uint32_t)days;
    } else if (hub->retention_rule_count < HUB_MAX_CHANNELS) {
        hub->retention_rules[hub->retention_rule_count++] =
            (RetentionRule){.channel_id = channel_id, .days = (uint32_t)days};
    }
}

static void hub_load_barrier_row(uint64_t group_a, uint64_t group_b, void *userdata) {
    Hub *hub = userdata;
    if (hub->barrier_count < HUB_MAX_BARRIERS && group_a < group_b) {
        hub->barriers[hub->barrier_count][0] = group_a;
        hub->barriers[hub->barrier_count][1] = group_b;
        hub->barrier_count++;
    }
}

static ErrCode hub_load_admin_meta(Hub *hub) {
    uint8_t policy = 0;
    bool found = false;
    ErrCode err = sdb_meta_get(hub->db, META_EMOJI_POLICY, &policy, sizeof(policy), &found);
    if (err == ERR_OK && found && policy == (uint8_t)PROTO_EMOJI_POLICY_ADMINS) {
        hub->emoji_policy = PROTO_EMOJI_POLICY_ADMINS;
    }
    uint8_t gc[16];
    if (err == ERR_OK) {
        err = sdb_meta_get(hub->db, META_LAST_GC, gc, sizeof(gc), &found);
    }
    if (err == ERR_OK && found) {
        hub->last_gc_at_ms = (int64_t)hub_be64(gc);
        hub->last_gc_bytes = hub_be64(gc + 8);
    }
    uint8_t quota[8];
    if (err == ERR_OK) {
        err = sdb_meta_get(hub->db, META_DEFAULT_QUOTA, quota, sizeof(quota), &found);
    }
    if (err == ERR_OK && found && hub_be64(quota) > 0) {
        hub->config.user_byte_quota = hub_be64(quota);  // Set in the Admin Console; overrides config.
    }
    return err;
}

static bool hub_user_may_own(const HubUser *user) {
    return !user->is_remote && !user->is_deactivated && !user->is_banned && user->guest_kind == PROTO_GUEST_NONE;
}

// A workspace always has an owner: on the first start after the upgrade (or
// on a new hub, with its first account) the oldest eligible account becomes
// it, and the audit log says so.
static ErrCode hub_ensure_owner(Hub *hub) {
    int32_t first = -1;
    for (uint32_t i = 0; i < hub->user_count; i++) {
        if (hub->users[i].role == PROTO_ROLE_OWNER && hub_user_may_own(&hub->users[i])) {
            return ERR_OK;
        }
        if (first < 0 && hub_user_may_own(&hub->users[i])) {
            first = (int32_t)i;
        }
    }
    if (first < 0) {
        return ERR_OK;  // No accounts yet: hub_note_new_account handles the first.
    }
    ErrCode err = sdb_set_user_role(hub->db, hub->users[first].id, (uint8_t)PROTO_ROLE_OWNER);
    if (err == ERR_OK) {
        hub->users[first].role = PROTO_ROLE_OWNER;
        hub_audit(hub, 0, AUDIT_OWNER_BOOTSTRAP, AUDIT_TARGET_USER, hub->users[first].id, str_from_cstr("oldest account"));
        LOG_INFO("user id %llu is the workspace owner", (unsigned long long)hub->users[first].id);
    }
    return err;
}

static void hub_sign_policy(Hub *hub) {
    uint8_t signed_bytes[PROTO_POLICY_SIGNED_MAX_BYTES];
    size_t len = 0;
    hub->policy_issued_at_ms = hub_wall_clock_ms();
    ErrCode err = proto_policy_signed_bytes(hub->identity.public_key, str_from_cstr(hub->workspace_name),
                                            hub->config.compliance_flags, hub->policy_issued_at_ms, signed_bytes,
                                            sizeof(signed_bytes), &len);
    if (err == ERR_OK) {
        auth_policy_sign(hub->identity.secret_key, signed_bytes, len, hub->policy_signature);
    }
}

ErrCode hub_load_admin_state(Hub *hub) {
    hub->retention_rules = calloc(HUB_MAX_CHANNELS, sizeof(RetentionRule));
    if (hub->retention_rules == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    hub->config.compliance_flags &= (uint8_t)PROTO_COMPLIANCE_MASK;
    ErrCode err = sdb_load_user_admin(hub->db, hub_load_user_admin_row, hub);
    if (err == ERR_OK) {
        err = sdb_load_channel_policies(hub->db, hub_load_policy_row, hub);
    }
    if (err == ERR_OK) {
        err = sdb_load_channel_managers(hub->db, hub_load_manager_row, hub);
    }
    if (err == ERR_OK) {
        err = sdb_load_retention(hub->db, hub_load_retention_row, hub);
    }
    if (err == ERR_OK) {
        err = sdb_load_barriers(hub->db, hub_load_barrier_row, hub);
    }
    if (err == ERR_OK) {
        err = hub_load_admin_meta(hub);
    }
    if (err == ERR_OK) {
        err = hub_ensure_owner(hub);
    }
    if (err == ERR_OK) {
        hub_sign_policy(hub);  // Needs the identity key (hub_load_keys ran first).
        hub->next_retention_wall_ms = hub_wall_clock_ms() + HUB_RETENTION_INTERVAL_MS;
    }
    return err;
}

void hub_admin_free(Hub *hub) {
    free(hub->retention_rules);
    hub->retention_rules = NULL;
    hub->retention_rule_count = 0;
}

void hub_note_new_account(Hub *hub, int32_t user_index) {
    HubUser *user = &hub->users[user_index];
    user->created_at_ms = hub_wall_clock_ms();
    if (user->guest_kind == PROTO_GUEST_NONE && !user->is_remote) {
        (void)hub_ensure_owner(hub);
    }
}

void hub_fill_policy(Hub *hub, Packet *info) {
    info->data.workspace_info.compliance_flags = hub->config.compliance_flags;
    info->data.workspace_info.emoji_policy = hub->emoji_policy;
    info->data.workspace_info.policy_issued_at_ms = hub->policy_issued_at_ms;
    memcpy(info->data.workspace_info.policy_signature, hub->policy_signature, sizeof(hub->policy_signature));
    if (hub_sso_is_enabled(hub)) {
        info->data.workspace_info.has_sso = true;
        info->data.workspace_info.sso_authorize_url = str_from_cstr(hub->config.sso.authorize_url);
        info->data.workspace_info.sso_token_url = str_from_cstr(hub->config.sso.token_url);
        info->data.workspace_info.sso_client_id = str_from_cstr(hub->config.sso.client_id);
    }
}

void hub_broadcast_workspace_info(Hub *hub) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (conn->user_index >= 0 && !conn->should_close && !conn->is_data && !conn->is_fed) {
            hub_send_workspace_info(hub, conn);
        }
    }
}

// ===========================================================================
// Replies
// ===========================================================================

void hub_admin_reply(const AdminRequest *req, uint8_t error, uint64_t target_id, uint64_t value, StrSlice text) {
    Packet p = {0};
    p.type = PACKET_ADMIN_RESULT;
    p.data.admin_result.op = (uint8_t)req->packet->data.admin.op;
    p.data.admin_result.error = error;
    p.data.admin_result.target_id = target_id;
    p.data.admin_result.value = value;
    p.data.admin_result.text = text;
    hub_send(req->conn, &p);
    crypto_wipe(&p, sizeof(p));  // The text may be a reset code.
}

void hub_admin_done(const AdminRequest *req) {
    hub_admin_reply(req, HUB_ADMIN_OK, req->packet->data.admin.target_id, 0, str_make("", 0));
}

void hub_admin_list_done(const AdminRequest *req, uint32_t count, bool has_more, uint64_t next_cursor) {
    Packet p = {0};
    p.type = PACKET_ADMIN_LIST_DONE;
    p.data.admin_list_done.op = (uint8_t)req->packet->data.admin.op;
    p.data.admin_list_done.count = count;
    p.data.admin_list_done.has_more = has_more;
    p.data.admin_list_done.next_cursor = next_cursor;
    hub_send(req->conn, &p);
}

void hub_admin_audit(const AdminRequest *req, AuditAction action, AuditTarget kind, uint64_t target_id,
                     StrSlice detail) {
    hub_audit(req->hub, req->actor_id, action, kind, target_id, detail);
}


// ===========================================================================
// Authorization
// ===========================================================================

static bool hub_admin_targets_workspace(const Packet *p) {
    ProtoAdminOp op = p->data.admin.op;
    return (op == PROTO_ADMIN_EXPORT || op == PROTO_ADMIN_SET_QUOTA) && p->data.admin.target_id == 0;
}

// The actor's role from the database (the in-memory copy is refreshed).
static ErrCode hub_admin_read_role(Hub *hub, int32_t actor_index, ProtoRole *out_role) {
    HubUser *actor = &hub->users[actor_index];
    bool found = false;
    bool is_disabled = true;
    uint8_t stored = 0;
    ErrCode err = sdb_get_user_role(hub->db, actor->id, &found, &stored, &is_disabled);
    if (err != ERR_OK) {
        return err;
    }
    bool is_known = stored == PROTO_ROLE_MEMBER || stored == PROTO_ROLE_ADMIN || stored == PROTO_ROLE_OWNER;
    actor->role = (found && is_known) ? (ProtoRole)stored : PROTO_ROLE_MEMBER;
    *out_role = (found && !is_disabled) ? hub_user_effective_role(actor) : PROTO_ROLE_SINGLE_GUEST;
    return ERR_OK;
}

static bool hub_admin_is_channel_manager_op(const AdminRequest *req) {
    const Packet *p = req->packet;
    if (!rbac_channel_manager_may(p->data.admin.op)) {
        return false;
    }
    int32_t ch = hub_find_channel_by_id(req->hub, p->data.admin.target_id);
    return ch >= 0 && !req->hub->channels[ch].is_dm && !req->hub->channels[ch].is_group_dm &&
           hub_may_manage_channel(req->hub, req->actor_index, ch, false);
}

static void hub_admin_deny(const AdminRequest *req) {
    char detail[64];
    snprintf(detail, sizeof(detail), "op=%u role=%s", (unsigned)req->packet->data.admin.op,
             rbac_role_name(req->actor_role));
    hub_admin_audit(req, AUDIT_AUTHZ_DENIED, AUDIT_TARGET_NONE, req->packet->data.admin.target_id,
                    str_from_cstr(detail));
    LOG_INFO("admin request refused (user %llu)", (unsigned long long)req->actor_id);
    hub_admin_reply(req, (uint8_t)PROTO_ERR_FORBIDDEN, req->packet->data.admin.target_id, 0, str_make("", 0));
}

static bool hub_admin_is_authorized(const AdminRequest *req) {
    RbacPermission permission = RBAC_MANAGE_USERS;
    if (!rbac_op_permission(req->packet->data.admin.op, hub_admin_targets_workspace(req->packet), &permission)) {
        return false;
    }
    return rbac_role_has(req->actor_role, permission) || hub_admin_is_channel_manager_op(req);
}

// ===========================================================================
// Users and roles
// ===========================================================================

// The target user, if the actor may act on them at all (sends the refusal).
static int32_t hub_admin_target_user(const AdminRequest *req) {
    int32_t target = hub_find_user_by_id(req->hub, req->packet->data.admin.target_id);
    if (target < 0 || req->hub->users[target].is_remote || req->hub->users[target].is_deactivated) {
        hub_admin_reply(req, (uint8_t)PROTO_ERR_NO_SUCH_USER, req->packet->data.admin.target_id, 0, str_make("", 0));
        return -1;
    }
    if (!rbac_can_act_on(req->actor_role, hub_user_role(req->hub, target))) {
        hub_admin_deny(req);
        return -1;
    }
    return target;
}

static uint32_t hub_count_owners(const Hub *hub) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < hub->user_count; i++) {
        n += (hub->users[i].role == PROTO_ROLE_OWNER && hub_user_may_own(&hub->users[i])) ? 1u : 0u;
    }
    return n;
}

static ErrCode hub_admin_set_role(const AdminRequest *req) {
    Hub *hub = req->hub;
    int32_t target = hub_admin_target_user(req);
    if (target < 0) {
        return ERR_OK;
    }
    uint32_t value = req->packet->data.admin.value;
    ProtoRole current = hub_user_role(hub, target);
    bool is_assignable = value == PROTO_ROLE_MEMBER || value == PROTO_ROLE_ADMIN || value == PROTO_ROLE_OWNER;
    if (!is_assignable || !rbac_can_set_role(req->actor_role, current, (ProtoRole)value)) {
        hub_admin_deny(req);
        return ERR_OK;
    }
    ProtoRole wanted = (ProtoRole)value;
    if (current == PROTO_ROLE_OWNER && wanted != PROTO_ROLE_OWNER && hub_count_owners(hub) <= 1u) {
        hub_admin_reply(req, (uint8_t)PROTO_ERR_FORBIDDEN, hub->users[target].id, 0, str_from_cstr("last owner"));
        return ERR_OK;
    }
    ErrCode err = sdb_set_user_role(hub->db, hub->users[target].id, (uint8_t)wanted);
    if (err != ERR_OK) {
        return err;
    }
    hub->users[target].role = wanted;
    char detail[48];
    snprintf(detail, sizeof(detail), "%s->%s", rbac_role_name(current), rbac_role_name(wanted));
    hub_admin_audit(req, AUDIT_ROLE_CHANGED, AUDIT_TARGET_USER, hub->users[target].id, str_from_cstr(detail));
    Packet user = hub_user_packet(&hub->users[target]);
    hub_broadcast_about(hub, target, &user);
    hub_admin_reply(req, HUB_ADMIN_OK, hub->users[target].id, (uint64_t)wanted, str_make("", 0));
    return ERR_OK;
}

static ErrCode hub_admin_deactivate(const AdminRequest *req, bool is_ban) {
    Hub *hub = req->hub;
    int32_t target = hub_admin_target_user(req);
    if (target < 0) {
        return ERR_OK;
    }
    if (target == req->actor_index ||
        (is_ban && hub->users[target].role == PROTO_ROLE_OWNER && hub_count_owners(hub) <= 1u)) {
        hub_admin_deny(req);  // Nobody locks themselves (or the last owner) out.
        return ERR_OK;
    }
    ErrCode err = is_ban ? hub_ban_user(hub, target, req->actor_id) : hub_unban_user(hub, target);
    if (err != ERR_OK) {
        return err;
    }
    hub_admin_audit(req, is_ban ? AUDIT_USER_DEACTIVATED : AUDIT_USER_REACTIVATED, AUDIT_TARGET_USER,
                    hub->users[target].id, str_make("", 0));
    hub_admin_done(req);
    return ERR_OK;
}

static ErrCode hub_admin_reset_code(const AdminRequest *req) {
    Hub *hub = req->hub;
    int32_t target = hub_admin_target_user(req);
    if (target < 0) {
        return ERR_OK;
    }
    char code[RESET_CODE_CHARS + 1];
    uint8_t hash[AUTH_SECRET_HASH_BYTES];
    auth_reset_code_generate(code);
    auth_reset_code_hash(str_make(code, RESET_CODE_CHARS), hash);
    int64_t now = hub_wall_clock_ms();
    ErrCode err = sdb_set_reset_code(hub->db, hub->users[target].id, hash, now, now + HUB_RESET_CODE_TTL_MS);
    crypto_wipe(hash, sizeof(hash));
    if (err == ERR_OK) {
        hub_admin_audit(req, AUDIT_RESET_CODE_ISSUED, AUDIT_TARGET_USER, hub->users[target].id, str_make("", 0));
        hub_admin_reply(req, HUB_ADMIN_OK, hub->users[target].id, (uint64_t)(now + HUB_RESET_CODE_TTL_MS),
                        str_make(code, RESET_CODE_CHARS));
    }
    crypto_wipe(code, sizeof(code));
    return err;
}

static ErrCode hub_admin_revoke_sessions(const AdminRequest *req) {
    Hub *hub = req->hub;
    int32_t target = hub_admin_target_user(req);
    if (target < 0) {
        return ERR_OK;
    }
    ErrCode err = sdb_delete_user_sessions(hub->db, hub->users[target].id);
    if (err != ERR_OK) {
        return err;
    }
    hub_close_user_conns(hub, target, (target == req->actor_index) ? req->conn : NULL);
    hub_admin_audit(req, AUDIT_SESSIONS_REVOKED, AUDIT_TARGET_USER, hub->users[target].id, str_make("", 0));
    hub_admin_done(req);
    return ERR_OK;
}

static uint8_t hub_admin_user_flags(Hub *hub, int32_t index) {
    const HubUser *user = &hub->users[index];
    uint8_t flags = 0;
    flags |= user->is_deactivated ? (uint8_t)PROTO_ADMIN_USER_DEACTIVATED : 0u;
    flags |= user->is_banned ? (uint8_t)PROTO_ADMIN_USER_BANNED : 0u;
    flags |= user->is_remote ? (uint8_t)PROTO_ADMIN_USER_REMOTE : 0u;
    flags |= user->is_sso ? (uint8_t)PROTO_ADMIN_USER_SSO : 0u;
    if (!user->is_remote && (hub_account_flags(hub, index) & PROTO_ACCOUNT_TOTP_ENABLED) != 0) {
        flags |= (uint8_t)PROTO_ADMIN_USER_TOTP;
    }
    return flags;
}

static bool hub_name_has_prefix(const HubUser *user, StrSlice prefix) {
    return prefix.len <= user->name_len && memcmp(user->name, prefix.ptr, prefix.len) == 0;
}

static ErrCode hub_admin_send_user(const AdminRequest *req, int32_t index) {
    Hub *hub = req->hub;
    const HubUser *user = &hub->users[index];
    uint32_t sessions = 0;
    ErrCode err = sdb_count_user_sessions(hub->db, user->id, hub_wall_clock_ms(), &sessions);
    if (err != ERR_OK) {
        return err;
    }
    Packet p = {0};
    p.type = PACKET_ADMIN_USER;
    p.data.admin_user.user_id = user->id;
    p.data.admin_user.role = hub_user_effective_role(user);
    p.data.admin_user.flags = hub_admin_user_flags(hub, index);
    p.data.admin_user.session_count = sessions;
    p.data.admin_user.stored_bytes = user->stored_bytes;
    p.data.admin_user.quota_bytes = hub_user_quota(hub, index);
    p.data.admin_user.created_at_ms = user->created_at_ms;
    p.data.admin_user.name = str_make(user->name, user->name_len);
    hub_send(req->conn, &p);
    return ERR_OK;
}

static ErrCode hub_admin_list_users(const AdminRequest *req) {
    Hub *hub = req->hub;
    StrSlice prefix = req->packet->data.admin.text;
    uint64_t after = req->packet->data.admin.target_id;
    uint32_t sent = 0;
    uint64_t last_id = after;
    bool has_more = false;
    for (uint32_t i = 0; i < hub->user_count; i++) {
        const HubUser *user = &hub->users[i];
        if (user->id <= after || !hub_name_has_prefix(user, prefix)) {
            continue;
        }
        if (sent >= HUB_ADMIN_PAGE || !hub_boot_has_room(req->conn)) {
            has_more = true;
            break;
        }
        ErrCode err = hub_admin_send_user(req, (int32_t)i);
        if (err != ERR_OK) {
            return err;
        }
        sent++;
        last_id = user->id;
    }
    hub_admin_list_done(req, sent, has_more, last_id);
    return ERR_OK;
}

// ===========================================================================
// Entry point
// ===========================================================================

static ErrCode hub_admin_dispatch(const AdminRequest *req) {
    switch (req->packet->data.admin.op) {
    case PROTO_ADMIN_LIST_USERS:      return hub_admin_list_users(req);
    case PROTO_ADMIN_SET_ROLE:        return hub_admin_set_role(req);
    case PROTO_ADMIN_DEACTIVATE:      return hub_admin_deactivate(req, true);
    case PROTO_ADMIN_REACTIVATE:      return hub_admin_deactivate(req, false);
    case PROTO_ADMIN_RESET_CODE:      return hub_admin_reset_code(req);
    case PROTO_ADMIN_REVOKE_SESSIONS: return hub_admin_revoke_sessions(req);
    default:
        return hub_admin_run_op(req);  // hub_admin_ops.c.
    }
}

ErrCode hub_handle_admin(Hub *hub, HubConn *conn, const Packet *packet) {
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    AdminRequest req = {
        .hub = hub,
        .conn = conn,
        .packet = packet,
        .actor_index = conn->user_index,
        .actor_id = hub->users[conn->user_index].id,
    };
    ErrCode err = hub_admin_read_role(hub, conn->user_index, &req.actor_role);
    if (err != ERR_OK) {
        return err;
    }
    if (!hub_admin_is_authorized(&req)) {
        hub_admin_deny(&req);
        return ERR_OK;
    }
    return hub_admin_dispatch(&req);
}
