// Workspace metadata and invite links (Part 13, protocol v12).
//
// Invite codes are 20 symbols of the reset-code alphabet (100 random bits).
// The hub stores only auth_invite_code_hash(code) and shows a code exactly
// once: to the operator who ran --create-invite, or in the INVITE_LINK
// answer to the member who created it. Codes are never logged.
//
// A code is checked (read-only) before the password is hashed, then spent
// atomically together with the account insert (hub_auth.c), so two people
// can never both take the last use.

#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub_internal.h"

_Static_assert(SDB_INVITE_HASH_BYTES == AUTH_SECRET_HASH_BYTES, "invite hash size mismatch");
_Static_assert(PROTO_INVITE_CODE_CHARS == RESET_CODE_CHARS, "invite code length mismatch");

static const char META_BOOTSTRAP_INVITE[] = "bootstrap_invite_issued";

// ===========================================================================
// Workspace info
// ===========================================================================

static uint32_t hub_features(const Hub *hub) {
    uint32_t features = PROTO_FEATURE_E2EE;
    if (hub->udp_fd >= 0) {
        features |= PROTO_FEATURE_CALLS;
    }
    if (hub->tls_ctx != NULL) {
        features |= PROTO_FEATURE_TLS;
    }
    if (hub->config.live.allow_member_invites && hub->config.live.registration != PROTO_REGISTRATION_CLOSED) {
        features |= PROTO_FEATURE_INVITES;
    }
    if (totp_is_available()) {
        features |= PROTO_FEATURE_TOTP;  // Part 15: needs HMAC-SHA1 (OpenSSL).
    }
    if (hub->config.fed_peer_count > 0) {
        features |= PROTO_FEATURE_FEDERATION;  // Part 16: shared channels exist.
    }
    features |= PROTO_FEATURE_ADMIN;  // Part 21: roles, the Admin Console, reports.
    if (hub_sso_is_enabled(hub)) {
        features |= PROTO_FEATURE_SSO;
        if (hub->config.sso.disable_passwords) {
            features |= PROTO_FEATURE_PASSWORDS_OFF;
        }
    }
    return features;
}

void hub_send_workspace_info(Hub *hub, HubConn *conn) {
    Packet info = {0};
    info.type = PACKET_WORKSPACE_INFO;
    info.data.workspace_info.name = str_from_cstr(hub->workspace_name);
    info.data.workspace_info.server_version = str_from_cstr(CLACK_SERVER_VERSION);
    info.data.workspace_info.registration = hub->config.live.registration;
    info.data.workspace_info.features = hub_features(hub);
    info.data.workspace_info.profile_field_count = (uint8_t)hub->config.live.profile_field_count;
    for (uint32_t i = 0; i < hub->config.live.profile_field_count; i++) {
        info.data.workspace_info.profile_fields[i] = str_from_cstr(hub->config.live.profile_fields[i]);
    }
    hub_fill_policy(hub, &info);  // Part 21: signed compliance policy, emoji policy, SSO.
    hub_send(conn, &info);
}

// ===========================================================================
// Registration policy
// ===========================================================================

static bool hub_name_has_allowed_suffix(const HubLiveSettings *live, StrSlice name) {
    if (live->handle_suffix_count == 0) {
        return true;
    }
    for (uint32_t i = 0; i < live->handle_suffix_count; i++) {
        StrSlice suffix = str_from_cstr(live->handle_suffixes[i]);
        bool fits = suffix.len > 0 && suffix.len < name.len;
        if (fits && memcmp(name.ptr + (name.len - suffix.len), suffix.ptr, suffix.len) == 0) {
            return true;
        }
    }
    return false;
}

static void hub_invite_hash(const char *code, uint8_t out_hash[SDB_INVITE_HASH_BYTES]) {
    auth_invite_code_hash(str_make(code, PROTO_INVITE_CODE_CHARS), out_hash);
}

ErrCode hub_check_registration(Hub *hub, StrSlice name, bool has_invite, const char *invite_code) {
    const HubLiveSettings *live = &hub->config.live;
    if (live->registration == PROTO_REGISTRATION_CLOSED || !hub_name_has_allowed_suffix(live, name)) {
        return ERR_REGISTRATION_CLOSED;
    }
    if (!has_invite) {
        return (live->registration == PROTO_REGISTRATION_INVITE_ONLY) ? ERR_INVALID_INVITE : ERR_OK;
    }
    // An invite on an open hub is still checked: a bad one is an error, not
    // silently ignored (the person would think they joined through it).
    uint8_t hash[SDB_INVITE_HASH_BYTES];
    hub_invite_hash(invite_code, hash);
    bool found = false;
    SdbInvite invite = {0};
    ErrCode err = sdb_find_invite(hub->db, hash, &found, &invite);
    crypto_wipe(hash, sizeof(hash));
    if (err != ERR_OK) {
        return ERR_INVALID_INVITE;
    }
    return (found && sdb_invite_is_usable(&invite, hub_wall_clock_ms())) ? ERR_OK : ERR_INVALID_INVITE;
}

// ===========================================================================
// Protocol: create / revoke / list
// ===========================================================================

static void hub_invite_fill(Packet *p, const SdbInvite *inv) {
    p->type = PACKET_INVITE_LINK;
    p->data.invite_link.invite_id = inv->id;
    p->data.invite_link.creator_id = inv->creator_id;
    p->data.invite_link.created_at_ms = inv->created_at_ms;
    p->data.invite_link.expires_at_ms = inv->expires_at_ms;
    p->data.invite_link.max_uses = (inv->max_uses <= PROTO_MAX_INVITE_USES) ? inv->max_uses : PROTO_MAX_INVITE_USES;
    p->data.invite_link.uses_count = inv->uses_count;
    p->data.invite_link.is_revoked = inv->is_revoked;
}

// A fresh code and its stored row. The code leaves only through out_code.
static ErrCode hub_invite_insert(ServerDb *db, uint64_t creator_id, uint64_t expires_in_ms, uint32_t max_uses,
                                 char out_code[PROTO_INVITE_CODE_CHARS + 1], SdbInvite *out_invite) {
    if (expires_in_ms > PROTO_MAX_INVITE_TTL_MS || max_uses > PROTO_MAX_INVITE_USES) {
        return ERR_INVALID_ARG;
    }
    char code[PROTO_INVITE_CODE_CHARS + 1];
    uint8_t hash[SDB_INVITE_HASH_BYTES];
    auth_reset_code_generate(code);
    hub_invite_hash(code, hash);
    int64_t now = hub_wall_clock_ms();
    int64_t expires_at = (expires_in_ms == 0) ? 0 : now + (int64_t)expires_in_ms;
    uint64_t id = 0;
    ErrCode err = sdb_insert_invite(db, hash, creator_id, now, expires_at, max_uses, &id);
    if (err == ERR_OK) {
        memcpy(out_code, code, sizeof(code));
        SdbInvite inv = {.id = id, .creator_id = creator_id, .created_at_ms = now, .expires_at_ms = expires_at,
                         .max_uses = max_uses};
        *out_invite = inv;
    }
    crypto_wipe(code, sizeof(code));
    crypto_wipe(hash, sizeof(hash));
    return err;
}

static void hub_invite_reply_with_code(HubConn *conn, const SdbInvite *inv, char code[PROTO_INVITE_CODE_CHARS + 1]);

ErrCode hub_handle_invite_link_create(Hub *hub, HubConn *conn, const Packet *packet) {
    const HubLiveSettings *live = &hub->config.live;
    bool is_guest = hub_user_is_guest(hub, conn->user_index);  // Part 16: guests never invite.
    if (!live->allow_member_invites || live->registration == PROTO_REGISTRATION_CLOSED || is_guest) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    char code[PROTO_INVITE_CODE_CHARS + 1];
    SdbInvite inv = {0};
    uint64_t creator = hub->users[conn->user_index].id;
    ErrCode err = hub_invite_insert(hub->db, creator, packet->data.invite_link_create.expires_in_ms,
                                    packet->data.invite_link_create.max_uses, code, &inv);
    if (err != ERR_OK) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, 0);
        return ERR_OK;
    }
    hub_invite_reply_with_code(conn, &inv, code);
    LOG_INFO("invite %llu created by user id %llu", (unsigned long long)inv.id, (unsigned long long)creator);
    return ERR_OK;
}

// Part 16: a guest invite names channels the creator made (and that can
// still take people); the code and its grant are stored together, so a
// failure can never leave a full member invite behind.
static bool hub_guest_channels_allowed(const Hub *hub, int32_t user_index, ByteSlice ids) {
    size_t count = proto_ids_count(ids);
    for (size_t i = 0; i < count; i++) {
        int32_t ch = hub_find_channel_by_id(hub, proto_ids_at(ids, i));
        if (ch < 0) {
            return false;
        }
        const HubChannel *channel = &hub->channels[ch];
        bool is_named = !channel->is_dm && !channel->is_group_dm && !channel->is_deleted;
        if (!is_named || channel->is_archived || channel->creator_id != hub->users[user_index].id) {
            return false;
        }
    }
    return count > 0;
}

static ErrCode hub_guest_invite_store(Hub *hub, const Packet *packet, uint64_t creator,
                                      char out_code[PROTO_INVITE_CODE_CHARS + 1], SdbInvite *out_inv) {
    ErrCode err = sdb_begin(hub->db);
    if (err != ERR_OK) {
        return err;
    }
    err = hub_invite_insert(hub->db, creator, packet->data.guest_invite_create.expires_in_ms,
                            packet->data.guest_invite_create.max_uses, out_code, out_inv);
    if (err == ERR_OK) {
        err = sdb_set_invite_guest(hub->db, out_inv->id, (uint8_t)packet->data.guest_invite_create.guest_kind,
                                   packet->data.guest_invite_create.channel_ids);
    }
    if (err == ERR_OK) {
        err = sdb_commit(hub->db);
    }
    if (err != ERR_OK) {
        sdb_rollback(hub->db);
        crypto_wipe(out_code, PROTO_INVITE_CODE_CHARS + 1);
    }
    return err;
}

ErrCode hub_handle_guest_invite_create(Hub *hub, HubConn *conn, const Packet *packet) {
    const HubLiveSettings *live = &hub->config.live;
    bool is_guest = hub_user_is_guest(hub, conn->user_index);
    if (!live->allow_member_invites || live->registration == PROTO_REGISTRATION_CLOSED || is_guest ||
        !hub_guest_channels_allowed(hub, conn->user_index, packet->data.guest_invite_create.channel_ids)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    char code[PROTO_INVITE_CODE_CHARS + 1];
    SdbInvite inv = {0};
    uint64_t creator = hub->users[conn->user_index].id;
    if (hub_guest_invite_store(hub, packet, creator, code, &inv) != ERR_OK) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, 0);
        return ERR_OK;
    }
    hub_invite_reply_with_code(conn, &inv, code);
    LOG_INFO("guest invite %llu created by user id %llu", (unsigned long long)inv.id, (unsigned long long)creator);
    return ERR_OK;
}

// The one INVITE_LINK that carries the code; the copies are wiped after.
static void hub_invite_reply_with_code(HubConn *conn, const SdbInvite *inv, char code[PROTO_INVITE_CODE_CHARS + 1]) {
    Packet reply = {0};
    hub_invite_fill(&reply, inv);
    reply.data.invite_link.has_code = true;
    memcpy(reply.data.invite_link.code, code, PROTO_INVITE_CODE_CHARS);
    hub_send(conn, &reply);
    crypto_wipe(&reply, sizeof(reply));
    crypto_wipe(code, PROTO_INVITE_CODE_CHARS + 1);
}

ErrCode hub_handle_invite_link_revoke(Hub *hub, HubConn *conn, const Packet *packet) {
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    bool found = false;
    uint64_t creator = hub->users[conn->user_index].id;
    ErrCode err = sdb_revoke_invite(hub->db, packet->data.invite_link_revoke.invite_id, creator, &found);
    if (err != ERR_OK || !found) {
        // Someone else's invite and no such invite get the same answer.
        hub_send_error(conn, PROTO_ERR_INVALID_INVITE, 0);
        return ERR_OK;
    }
    LOG_INFO("invite %llu revoked by its creator", (unsigned long long)packet->data.invite_link_revoke.invite_id);
    return hub_handle_invite_link_list(hub, conn);  // The caller sees the new state.
}

typedef struct {
    HubConn *conn;
    uint32_t count;
} InviteListCtx;

static bool hub_list_visit(const SdbInvite *inv, void *userdata) {
    InviteListCtx *ctx = userdata;
    Packet p = {0};
    hub_invite_fill(&p, inv);
    hub_send(ctx->conn, &p);
    ctx->count++;
    return true;
}

ErrCode hub_handle_invite_link_list(Hub *hub, HubConn *conn) {
    InviteListCtx ctx = {.conn = conn, .count = 0};
    uint64_t creator = hub->users[conn->user_index].id;
    ErrCode err = sdb_visit_invites(hub->db, creator, 0, HUB_MAX_LISTED_INVITES, hub_list_visit, &ctx);
    if (err != ERR_OK) {
        return err;
    }
    Packet done = {0};
    done.type = PACKET_INVITE_LINK_LIST_DONE;
    done.data.invite_link_list_done.count = ctx.count;
    hub_send(conn, &done);
    return ERR_OK;
}

// ===========================================================================
// Bootstrap invite (first start of an invite-only hub)
// ===========================================================================

ErrCode hub_bootstrap_invite(Hub *hub, char out_code[PROTO_INVITE_CODE_CHARS + 1], bool *out_created) {
    if (hub == NULL || out_code == NULL || out_created == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_created = false;
    if (hub->config.live.registration != PROTO_REGISTRATION_INVITE_ONLY || hub->user_count > 0) {
        return ERR_OK;
    }
    uint8_t flag = 0;
    bool was_issued = false;
    ErrCode err = sdb_meta_get(hub->db, META_BOOTSTRAP_INVITE, &flag, 1, &was_issued);
    if (err != ERR_OK || was_issued) {
        return err;
    }
    SdbInvite inv = {0};
    err = hub_invite_insert(hub->db, 0, (uint64_t)HUB_BOOTSTRAP_INVITE_TTL_MS, 1, out_code, &inv);
    if (err == ERR_OK) {
        flag = 1;
        err = sdb_meta_set(hub->db, META_BOOTSTRAP_INVITE, bytes_make(&flag, 1));
    }
    *out_created = err == ERR_OK;
    if (err != ERR_OK) {
        crypto_wipe(out_code, PROTO_INVITE_CODE_CHARS + 1);
    }
    return err;
}

// ===========================================================================
// Operator tools (offline database access; safe while the hub runs)
// ===========================================================================

ErrCode hub_create_invite(const char *db_path, uint64_t expires_in_ms, uint32_t max_uses,
                          char out_code[PROTO_INVITE_CODE_CHARS + 1], uint64_t *out_id) {
    if (db_path == NULL || out_code == NULL || out_id == NULL) {
        return ERR_INVALID_ARG;
    }
    ServerDb *db = NULL;
    ErrCode err = sdb_open(db_path, &db);
    SdbInvite inv = {0};
    if (err == ERR_OK) {
        err = hub_invite_insert(db, 0, expires_in_ms, max_uses, out_code, &inv);
    }
    if (err == ERR_OK) {
        *out_id = inv.id;
    }
    sdb_close(&db);
    return err;
}

ErrCode hub_revoke_invite(const char *db_path, StrSlice code) {
    char canonical[RESET_CODE_CHARS + 1];
    if (db_path == NULL || !reset_code_normalize(code, canonical)) {
        return ERR_INVALID_ARG;
    }
    uint8_t hash[SDB_INVITE_HASH_BYTES];
    hub_invite_hash(canonical, hash);
    crypto_wipe(canonical, sizeof(canonical));
    ServerDb *db = NULL;
    ErrCode err = sdb_open(db_path, &db);
    bool found = false;
    if (err == ERR_OK) {
        err = sdb_revoke_invite_by_hash(db, hash, &found);
    }
    sdb_close(&db);
    crypto_wipe(hash, sizeof(hash));
    return (err == ERR_OK && !found) ? ERR_NOT_FOUND : err;
}

typedef struct {
    HubInviteVisitor visit;
    void *userdata;
    uint64_t last_id;
    int64_t now_ms;
} CliListCtx;

static bool hub_cli_list_visit(const SdbInvite *inv, void *userdata) {
    CliListCtx *ctx = userdata;
    HubInviteInfo info = {
        .id = inv->id,
        .creator_id = inv->creator_id,
        .created_at_ms = inv->created_at_ms,
        .expires_at_ms = inv->expires_at_ms,
        .max_uses = inv->max_uses,
        .uses_count = inv->uses_count,
        .is_revoked = inv->is_revoked,
        .is_usable = sdb_invite_is_usable(inv, ctx->now_ms),
    };
    ctx->visit(&info, ctx->userdata);
    ctx->last_id = inv->id;
    return true;
}

ErrCode hub_list_invites(const char *db_path, HubInviteVisitor visit, void *userdata) {
    if (db_path == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    ServerDb *db = NULL;
    ErrCode err = sdb_open(db_path, &db);
    CliListCtx ctx = {.visit = visit, .userdata = userdata, .last_id = 0, .now_ms = hub_wall_clock_ms()};
    while (err == ERR_OK) {
        uint64_t before = ctx.last_id;
        err = sdb_visit_invites(db, 0, ctx.last_id, 256u, hub_cli_list_visit, &ctx);
        if (ctx.last_id == before) {
            break;
        }
    }
    sdb_close(&db);
    return err;
}
