#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub/hub_ctx.h"
#include "features/auth/auth_api.h"
#include "features/account/account_api.h"
#include "enterprise/admin_api.h"
#include "features/account/db_users.h"
#include "features/auth/db_invites.h"
#include "features/auth/db_sessions.h"
#include "features/channels/db_channels.h"

_Static_assert(PROTO_TOKEN_BYTES == AUTH_TOKEN_BYTES, "token size mismatch");
_Static_assert(PROTO_LEGACY_TOKEN_BYTES == CRYPTO_TOKEN_BYTES, "legacy token size mismatch");
_Static_assert(SDB_PASSWORD_HASH_CHARS == AUTH_PASSWORD_HASH_CHARS, "password hash size mismatch");
_Static_assert(SDB_SECRET_HASH_BYTES == AUTH_SECRET_HASH_BYTES, "secret hash size mismatch");

static const char META_IDENTITY_PUBLIC[] = "identity_public";
static const char META_IDENTITY_SECRET[] = "identity_secret";
static const char META_TOKEN_KEY[] = "token_key";

static ErrCode hub_load_or_create(Hub *hub, const char *key, uint8_t *value, size_t len, bool *out_created) {
    bool found = false;
    ErrCode err = sdb_meta_get(hub->db, key, value, len, &found);
    if (err != ERR_OK || found) {
        return err;
    }
    *out_created = true;
    return ERR_NOT_FOUND;
}

ErrCode hub_load_keys(Hub *hub) {
    bool created = false;
    ErrCode err = hub_load_or_create(hub, META_IDENTITY_PUBLIC, hub->identity.public_key,
                                     sizeof(hub->identity.public_key), &created);
    if (err == ERR_OK) {
        err = hub_load_or_create(hub, META_IDENTITY_SECRET, hub->identity.secret_key,
                                 sizeof(hub->identity.secret_key), &created);
    }
    if (err == ERR_NOT_FOUND) {
        auth_identity_generate(hub->identity.public_key, hub->identity.secret_key);
        err = sdb_meta_set(hub->db, META_IDENTITY_PUBLIC, bytes_make(hub->identity.public_key, AUTH_IDENTITY_PUBLIC_BYTES));
        if (err == ERR_OK) {
            err = sdb_meta_set(hub->db, META_IDENTITY_SECRET,
                               bytes_make(hub->identity.secret_key, AUTH_IDENTITY_SECRET_BYTES));
        }
    }
    if (err == ERR_OK) {
        err = hub_load_or_create(hub, META_TOKEN_KEY, hub->token_key, sizeof(hub->token_key), &created);
    }
    if (err == ERR_NOT_FOUND) {
        auth_token_key_generate(hub->token_key);
        err = sdb_meta_set(hub->db, META_TOKEN_KEY, bytes_make(hub->token_key, sizeof(hub->token_key)));
    }
    if (err == ERR_OK) {
        char fingerprint[AUTH_FINGERPRINT_CHARS];
        auth_identity_fingerprint(hub->identity.public_key, fingerprint);
        LOG_INFO("hub identity %s%s", fingerprint, created ? " (new)" : "");
    }
    return err;
}

static size_t hub_copy_valid(char *out, size_t cap, StrSlice text, bool (*is_valid)(StrSlice)) {
    if (text.len >= cap || !is_valid(text)) {
        return 0;
    }
    memcpy(out, text.ptr, text.len);
    out[text.len] = '\0';
    return text.len;
}

void hub_user_load_profile(HubUser *user, const SdbUser *row) {
    HubProfile *p = &user->profile;
    user->has_password = row->has_password;
    p->revision = (row->profile_rev > 0) ? row->profile_rev : 1u;
    p->display_name_len = hub_copy_valid(p->display_name, sizeof(p->display_name), row->display_name,
                                         profile_display_name_is_valid);
    p->status_len = hub_copy_valid(p->status, sizeof(p->status), row->status, profile_status_is_valid);
    p->bio_len = hub_copy_valid(p->bio, sizeof(p->bio), row->bio, profile_bio_is_valid);
    p->avatar = row->avatar;
    user->is_deactivated = row->is_deactivated;
    ProfileExtras extras = {0};
    if (row->profile_extras.len > 0 && proto_profile_extras_decode(row->profile_extras, &extras) == ERR_OK) {
        uint8_t *copy = malloc(row->profile_extras.len);
        if (copy != NULL) {
            memcpy(copy, row->profile_extras.ptr, row->profile_extras.len);
            p->extras_wire = copy;
            p->extras_len = row->profile_extras.len;
            p->status_expires_at_ms = extras.status_expires_at_ms;
        }
    }
}

static uint64_t hub_session_ttl(const Hub *hub) {
    return (hub->config.session_ttl_ms > 0) ? (uint64_t)hub->config.session_ttl_ms
                                            : (uint64_t)HUB_DEFAULT_SESSION_TTL_MS;
}

static ErrCode hub_open_session(Hub *hub, int32_t index, uint64_t ttl_ms, uint8_t out_token[AUTH_TOKEN_BYTES],
                                uint64_t *out_session_id) {
    AuthTokenClaims claims = {0};
    uint8_t secret_hash[AUTH_SECRET_HASH_BYTES];
    int64_t now = hub_wall_clock_ms();
    claims.user_id = hub->users[index].id;
    claims.expires_ms = (uint64_t)now + ttl_ms;
    crypto_random_bytes(claims.secret, sizeof(claims.secret));
    auth_secret_hash(claims.secret, secret_hash);
    ErrCode err = sdb_insert_session(hub->db, claims.user_id, secret_hash, now, (int64_t)claims.expires_ms,
                                     &claims.session_id);
    if (err == ERR_OK) {
        err = sdb_prune_sessions(hub->db, claims.user_id, now, HUB_MAX_SESSIONS_PER_USER);
    }
    if (err == ERR_OK) {
        auth_token_sign(hub->token_key, &claims, out_token);
        *out_session_id = claims.session_id;
    }
    crypto_wipe(&claims, sizeof(claims));
    return err;
}

ErrCode hub_issue_session(Hub *hub, int32_t index, uint8_t out_token[AUTH_TOKEN_BYTES], uint64_t *out_session_id) {
    return hub_open_session(hub, index, hub_session_ttl(hub), out_token, out_session_id);
}

ErrCode hub_issue_bot_session(Hub *hub, int32_t index, uint8_t out_token[AUTH_TOKEN_BYTES]) {
    uint64_t session_id = 0;
    return hub_open_session(hub, index, (uint64_t)HUB_BOT_TOKEN_TTL_MS, out_token, &session_id);
}

static void hub_accept_chat(Hub *hub, HubConn *conn, int32_t index, uint64_t session_id,
                            const uint8_t *token_or_null) {
    HubUser *user = &hub->users[index];
    user->online_count++;
    conn->presence = PROTO_PRESENCE_ONLINE;
    hub_refresh_presence(hub, index, conn, NULL);
    conn->user_index = index;
    conn->session_id = session_id;
    conn->boot_phase = BOOT_USERS;
    conn->boot_i = 0;
    hub_send_workspace_info(hub, conn);
    Packet welcome = {0};
    welcome.type = PACKET_WELCOME;
    welcome.data.welcome.user_id = user->id;
    welcome.data.welcome.has_token = (token_or_null != NULL);
    welcome.data.welcome.account_flags = hub_account_flags(hub, index);
    if (token_or_null != NULL) {
        memcpy(welcome.data.welcome.token, token_or_null, AUTH_TOKEN_BYTES);
    }
    hub_send(conn, &welcome);
    crypto_wipe(&welcome, sizeof(welcome));
    hub_pump_bootstrap(hub, conn);
}

void hub_accept_with_password(Hub *hub, HubConn *conn, int32_t index) {
    uint8_t token[AUTH_TOKEN_BYTES];
    uint64_t session_id = 0;
    ErrCode err = hub_issue_session(hub, index, token, &session_id);
    if (err != ERR_OK) {
        LOG_ERROR("could not open a session: %s", err_str(err));
        hub_close_conn_later(conn, err);
        return;
    }
    hub->users[index].failed_logins = 0;
    hub->users[index].locked_until_ms = 0;
    hub_accept_chat(hub, conn, index, session_id, token);
    crypto_wipe(token, sizeof(token));
}

void hub_refuse(Hub *hub, HubConn *conn, ErrCode err) {
    LOG_INFO("auth refused: %s", err_str(err));
    hub->ops.metrics.auth_refusals_total++;
    if (err == ERR_INVALID_INVITE || err == ERR_REGISTRATION_CLOSED) {
        hub_send_workspace_info(hub, conn);
    }
    hub_send_error(conn, proto_error_from_err(err), 0);
    hub_close_conn_later(conn, err);
}

static ErrCode hub_check_token(Hub *hub, StrSlice name, const uint8_t token[AUTH_TOKEN_BYTES],
                               int32_t *out_index, uint64_t *out_session_id, int64_t *out_expires_ms) {
    AuthTokenClaims claims = {0};
    ErrCode err = auth_token_verify(hub->token_key, token, (uint64_t)hub_wall_clock_ms(), &claims);
    int32_t index = hub_find_user_by_name(hub, name);
    if (err == ERR_OK && (index < 0 || hub->users[index].id != claims.user_id)) {
        err = ERR_AUTH_FAILED;
    }
    if (err == ERR_OK && hub->users[index].is_banned) {
        err = ERR_ACCOUNT_DISABLED;
    }
    SdbSession session = {0};
    bool found = false;
    if (err == ERR_OK) {
        err = sdb_find_session(hub->db, claims.session_id, &found, &session);
    }
    if (err == ERR_OK) {
        uint8_t secret_hash[AUTH_SECRET_HASH_BYTES];
        auth_secret_hash(claims.secret, secret_hash);
        if (!found || session.user_id != claims.user_id ||
            !crypto_bytes_equal(secret_hash, session.secret_hash, sizeof(secret_hash))) {
            err = ERR_AUTH_FAILED;
        } else if (session.expires_at_ms <= hub_wall_clock_ms()) {
            err = ERR_SESSION_EXPIRED;
        }
    }
    if (err == ERR_OK) {
        *out_index = index;
        *out_session_id = claims.session_id;
        *out_expires_ms = session.expires_at_ms;
    }
    crypto_wipe(&claims, sizeof(claims));
    crypto_wipe(&session, sizeof(session));
    if (err == ERR_ACCOUNT_DISABLED) {
        return err;
    }
    return (err == ERR_DB) ? ERR_AUTH_FAILED : err;
}

static bool hub_session_needs_refresh(const Hub *hub, int64_t expires_at_ms) {
    int64_t remaining = expires_at_ms - hub_wall_clock_ms();
    return remaining < (int64_t)(hub_session_ttl(hub) / 2u);
}

static ErrCode hub_refresh_session(Hub *hub, int32_t index, uint64_t session_id,
                                   uint8_t out_token[AUTH_TOKEN_BYTES]) {
    AuthTokenClaims claims = {0};
    uint8_t secret_hash[AUTH_SECRET_HASH_BYTES];
    claims.session_id = session_id;
    claims.user_id = hub->users[index].id;
    claims.expires_ms = (uint64_t)hub_wall_clock_ms() + hub_session_ttl(hub);
    crypto_random_bytes(claims.secret, sizeof(claims.secret));
    auth_secret_hash(claims.secret, secret_hash);
    ErrCode err = sdb_refresh_session(hub->db, session_id, secret_hash, (int64_t)claims.expires_ms);
    if (err == ERR_OK) {
        auth_token_sign(hub->token_key, &claims, out_token);
    }
    crypto_wipe(&claims, sizeof(claims));
    return err;
}

static ErrCode hub_accept_token(Hub *hub, HubConn *conn, const Packet *p) {
    int32_t index = -1;
    uint64_t session_id = 0;
    int64_t expires_ms = 0;
    ErrCode err = hub_check_token(hub, p->data.auth.name, p->data.auth.token, &index, &session_id, &expires_ms);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t token[AUTH_TOKEN_BYTES];
    bool is_refreshed = false;
    if (!hub->users[index].is_bot && hub_session_needs_refresh(hub, expires_ms)) {
        err = hub_refresh_session(hub, index, session_id, token);
        is_refreshed = err == ERR_OK;
        if (!is_refreshed) {
            LOG_WARN("could not refresh a session: %s", err_str(err));
        }
    }
    hub_accept_chat(hub, conn, index, session_id, is_refreshed ? token : NULL);
    crypto_wipe(token, sizeof(token));
    return ERR_OK;
}

static uint32_t hub_count_data_conns(const Hub *hub, int32_t user_index) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        const HubConn *other = hub->conns[i];
        if (other->is_data && other->user_index == user_index && !other->should_close) {
            count++;
        }
    }
    return count;
}

static ErrCode hub_handle_data_auth(Hub *hub, HubConn *conn, const Packet *p) {
    int32_t index = -1;
    uint64_t session_id = 0;
    int64_t expires_ms = 0;
    ErrCode err = hub_check_token(hub, p->data.auth.name, p->data.auth.token, &index, &session_id, &expires_ms);
    if (err == ERR_OK && hub_count_data_conns(hub, index) >= HUB_MAX_DATA_CONNS_PER_USER) {
        err = ERR_LIMIT_REACHED;
    }
    if (err != ERR_OK) {
        hub_refuse(hub, conn, err);
        return ERR_OK;
    }
    conn->user_index = index;
    conn->session_id = session_id;
    conn->is_data = true;
    conn->boot_phase = BOOT_DONE;
    Packet welcome = {0};
    welcome.type = PACKET_WELCOME;
    welcome.data.welcome.user_id = hub->users[index].id;
    hub_send(conn, &welcome);
    return ERR_OK;
}

static ErrCode hub_submit_password_job(Hub *hub, HubConn *conn, const Packet *p, HubJobType type,
                                       uint64_t user_id) {
    HubJob job = {0};
    job.type = type;
    job.conn_serial = conn->serial;
    job.user_id = user_id;
    memcpy(job.user_name, p->data.auth.name.ptr, p->data.auth.name.len);
    job.cost = hub->config.password_cost;
    memcpy(job.password, p->data.auth.password.ptr, p->data.auth.password.len);
    job.password_len = p->data.auth.password.len;
    if (type == HUB_JOB_HASH_PASSWORD && user_id == 0 && p->data.auth.has_invite) {
        job.has_invite = true;
        auth_invite_code_hash(str_make(p->data.auth.invite_code, PROTO_INVITE_CODE_CHARS), job.invite_hash);
    }
    ErrCode err = ERR_OK;
    if (type == HUB_JOB_VERIFY_PASSWORD) {
        bool has = false;
        err = sdb_password_hash(hub->db, user_id, job.hash, &has);
        err = (err == ERR_OK && !has) ? ERR_AUTH_FAILED : err;
    }
    if (err == ERR_OK) {
        err = hub_worker_submit(hub->worker, &job);
    }
    crypto_wipe(&job, sizeof(job));
    if (err != ERR_OK) {
        return err;
    }
    conn->is_auth_pending = true;
    return ERR_OK;
}

static ErrCode hub_start_login(Hub *hub, HubConn *conn, const Packet *p) {
    int32_t index = hub_find_user_by_name(hub, p->data.auth.name);
    if (index < 0 || !hub->users[index].has_password) {
        return ERR_AUTH_FAILED;
    }
    if (link_now_ms() < hub->users[index].locked_until_ms) {
        return ERR_RATE_LIMITED;
    }
    if (hub->users[index].is_banned) {
        return ERR_ACCOUNT_DISABLED;
    }
    return hub_submit_password_job(hub, conn, p, HUB_JOB_VERIFY_PASSWORD, hub->users[index].id);
}

static bool hub_legacy_token_matches(const HubUser *user, const uint8_t token[PROTO_LEGACY_TOKEN_BYTES]) {
    uint8_t hash[SDB_TOKEN_HASH_BYTES];
    crypto_token_hash(token, hash);
    return crypto_bytes_equal(hash, user->token_hash, sizeof(hash));
}

static ErrCode hub_start_register(Hub *hub, HubConn *conn, const Packet *p) {
    int32_t index = hub_find_user_by_name(hub, p->data.auth.name);
    if (index >= 0) {
        const HubUser *user = &hub->users[index];
        if (user->has_password || user->is_bot || user->is_deactivated || !p->data.auth.has_legacy_token) {
            return ERR_NAME_TAKEN;
        }
        if (!hub_legacy_token_matches(user, p->data.auth.legacy_token)) {
            return ERR_AUTH_FAILED;
        }
        return hub_submit_password_job(hub, conn, p, HUB_JOB_HASH_PASSWORD, user->id);
    }
    if (p->data.auth.has_legacy_token) {
        return ERR_AUTH_FAILED;
    }
    if (hub_user_group_name_taken(hub, p->data.auth.name)) {
        return ERR_NAME_TAKEN;
    }
    if (hub->user_count >= HUB_MAX_USERS) {
        return ERR_LIMIT_REACHED;
    }
    if (!rate_bucket_take(&hub->auth.register_bucket, &hub->config.live.register_rate, link_now_ms())) {
        return ERR_RATE_LIMITED;
    }
    ErrCode err = hub_check_registration(hub, p->data.auth.name, p->data.auth.has_invite, p->data.auth.invite_code);
    if (err != ERR_OK) {
        return err;
    }
    return hub_submit_password_job(hub, conn, p, HUB_JOB_HASH_PASSWORD, 0);
}

static ErrCode hub_start_reset(Hub *hub, HubConn *conn, const Packet *p) {
    int32_t index = hub_find_user_by_name(hub, p->data.auth.name);
    if (index < 0 || hub->users[index].is_deactivated || hub->users[index].is_bot) {
        return ERR_AUTH_FAILED;
    }
    uint64_t user_id = hub->users[index].id;
    if (link_now_ms() < hub->users[index].locked_until_ms) {
        return ERR_RATE_LIMITED;
    }
    if (hub->users[index].is_banned) {
        return ERR_ACCOUNT_DISABLED;
    }
    uint8_t hash[AUTH_SECRET_HASH_BYTES];
    auth_reset_code_hash(str_make(p->data.auth.reset_code, RESET_CODE_CHARS), hash);
    bool matches = false;
    ErrCode err = sdb_take_reset_code(hub->db, user_id, hash, hub_wall_clock_ms(), &matches);
    crypto_wipe(hash, sizeof(hash));
    if (err != ERR_OK) {
        LOG_ERROR("could not read a password reset code: %s", err_str(err));
        return ERR_AUTH_FAILED;
    }
    if (!matches) {
        hub_note_failed_login(hub, user_id);
        return ERR_AUTH_FAILED;
    }
    return hub_submit_password_job(hub, conn, p, HUB_JOB_RESET_PASSWORD, user_id);
}

ErrCode hub_handle_auth(Hub *hub, HubConn *conn, const Packet *p) {
    if (p->data.auth.purpose == PROTO_AUTH_DATA) {
        return hub_handle_data_auth(hub, conn, p);
    }
    ErrCode err = ERR_OK;
    bool is_password = p->data.auth.method == PROTO_AUTH_LOGIN || p->data.auth.method == PROTO_AUTH_REGISTER ||
                       p->data.auth.method == PROTO_AUTH_RESET;
    if (is_password && hub_sso_is_enabled(hub) && hub->config.sso.disable_passwords) {
        hub_send_workspace_info(hub, conn);
        hub_refuse(hub, conn, ERR_FORBIDDEN);
        return ERR_OK;
    }
    switch (p->data.auth.method) {
    case PROTO_AUTH_TOKEN:
        err = hub_accept_token(hub, conn, p);
        break;
    case PROTO_AUTH_SSO:
        err = hub_sso_start(hub, conn, p);
        break;
    case PROTO_AUTH_RESET:
        err = hub_start_reset(hub, conn, p);
        break;
    case PROTO_AUTH_LOGIN:
        err = hub_start_login(hub, conn, p);
        break;
    case PROTO_AUTH_REGISTER:
        err = hub_start_register(hub, conn, p);
        break;
    }
    if (err != ERR_OK) {
        if (p->data.auth.method == PROTO_AUTH_SSO) {
            hub_send_workspace_info(hub, conn);
        }
        hub_refuse(hub, conn, err);
    }
    return ERR_OK;
}

static ErrCode hub_insert_account_row(Hub *hub, const HubJob *job, StrSlice name, const uint8_t *unusable,
                                      int64_t now, uint64_t *out_id, HubGuestGrant *out_grant) {
    ErrCode err = sdb_begin(hub->db);
    if (err != ERR_OK) {
        return err;
    }
    err = sdb_insert_user(hub->db, name, unusable, job->hash, now, out_id);
    if (err == ERR_OK && job->has_invite) {
        bool is_redeemed = false;
        err = sdb_redeem_invite(hub->db, job->invite_hash, *out_id, now, &is_redeemed);
        err = (err == ERR_OK && !is_redeemed) ? ERR_INVALID_INVITE : err;
        if (err == ERR_OK) {
            err = hub_guest_apply_invite(hub, job->invite_hash, *out_id, now, out_grant);
        }
    }
    if (err == ERR_OK) {
        err = sdb_commit(hub->db);
    }
    if (err != ERR_OK) {
        sdb_rollback(hub->db);
        return err;
    }
    if (job->has_invite) {
        hub->ops.metrics.invites_redeemed_total++;
    }
    return ERR_OK;
}

static ErrCode hub_create_account(Hub *hub, const HubJob *job, int32_t *out_index) {
    StrSlice name = str_from_cstr(job->user_name);
    if (hub_find_user_by_name(hub, name) >= 0) {
        return ERR_NAME_TAKEN;
    }
    uint8_t unusable[SDB_TOKEN_HASH_BYTES];
    crypto_random_bytes(unusable, sizeof(unusable));
    int64_t now = hub_wall_clock_ms();
    uint64_t id = 0;
    HubGuestGrant grant = {0};
    ErrCode err = hub_insert_account_row(hub, job, name, unusable, now, &id, &grant);
    if (err == ERR_OK) {
        err = hub_append_user(hub, id, name, unusable, out_index);
    }
    if (err != ERR_OK) {
        return err;
    }
    hub->ops.metrics.registrations_total++;
    hub->users[*out_index].has_password = true;
    hub->users[*out_index].profile.revision = 1;
    hub->users[*out_index].global_id = hub_global_user_id(hub->identity.public_key, id);
    if (grant.kind == PROTO_GUEST_NONE) {
        hub_note_new_account(hub, *out_index);
    }
    if (grant.kind != PROTO_GUEST_NONE) {
        hub_guest_join_granted(hub, *out_index, &grant);
        LOG_INFO("registered guest user id %llu", (unsigned long long)id);
        return ERR_OK;
    }
    int32_t general = hub_find_channel_by_name(hub, str_from_cstr(HUB_DEFAULT_CHANNEL));
    if (general >= 0 && sdb_insert_member(hub->db, hub->channels[general].id, id, now) == ERR_OK) {
        hub_set_membership(hub, general, *out_index, true);
    }
    LOG_INFO("registered user id %llu", (unsigned long long)id);
    return ERR_OK;
}

static ErrCode hub_finish_register(Hub *hub, const HubJob *job, int32_t *out_index) {
    if (job->err != ERR_OK) {
        return job->err;
    }
    if (job->user_id == 0) {
        return hub_create_account(hub, job, out_index);
    }
    int32_t index = hub_find_user_by_id(hub, job->user_id);
    if (index < 0 || hub->users[index].has_password) {
        return ERR_NAME_TAKEN;
    }
    ErrCode err = sdb_set_password_hash(hub->db, job->user_id, job->hash);
    if (err == ERR_OK) {
        hub->users[index].has_password = true;
        *out_index = index;
        LOG_INFO("user id %llu set a password", (unsigned long long)job->user_id);
    }
    return err;
}

void hub_note_failed_login(Hub *hub, uint64_t user_id) {
    int32_t index = hub_find_user_by_id(hub, user_id);
    if (index < 0) {
        return;
    }
    HubUser *user = &hub->users[index];
    user->failed_logins++;
    if (user->failed_logins <= HUB_FREE_LOGIN_FAILURES) {
        return;
    }
    uint32_t extra = user->failed_logins - HUB_FREE_LOGIN_FAILURES;
    int64_t lock_ms = 1000ll << ((extra < 20u) ? extra : 20u);
    if (lock_ms > HUB_MAX_LOGIN_LOCK_MS) {
        lock_ms = HUB_MAX_LOGIN_LOCK_MS;
    }
    user->locked_until_ms = link_now_ms() + lock_ms;
}

void hub_close_user_conns(Hub *hub, int32_t index, const HubConn *keep) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *other = hub->conns[i];
        if (other != keep && other->user_index == index) {
            hub_close_conn_later(other, ERR_OK);
        }
    }
}

static ErrCode hub_finish_reset(Hub *hub, const HubJob *job, const HubConn *conn, int32_t *out_index) {
    if (job->err != ERR_OK) {
        return job->err;
    }
    int32_t index = hub_find_user_by_id(hub, job->user_id);
    if (index < 0) {
        return ERR_AUTH_FAILED;
    }
    ErrCode err = sdb_set_password_hash(hub->db, job->user_id, job->hash);
    if (err == ERR_OK) {
        err = sdb_delete_user_sessions(hub->db, job->user_id);
    }
    if (err != ERR_OK) {
        return err;
    }
    hub->users[index].has_password = true;
    hub_close_user_conns(hub, index, conn);
    *out_index = index;
    LOG_INFO("user id %llu reset their password", (unsigned long long)job->user_id);
    return ERR_OK;
}

void hub_auth_on_result(Hub *hub, HubJob *job) {
    HubConn *conn = hub_find_conn_by_serial(hub, job->conn_serial);
    if (job->type == HUB_JOB_VERIFY_PASSWORD && job->err != ERR_OK) {
        hub_note_failed_login(hub, job->user_id);
    }
    if (conn == NULL || conn->should_close) {
        return;
    }
    conn->is_auth_pending = false;
    int32_t index = -1;
    ErrCode err = ERR_OK;
    switch (job->type) {
    case HUB_JOB_VERIFY_PASSWORD:
        err = job->err;
        index = hub_find_user_by_id(hub, job->user_id);
        err = (err == ERR_OK && index < 0) ? ERR_AUTH_FAILED : err;
        break;
    case HUB_JOB_HASH_PASSWORD:
        err = hub_finish_register(hub, job, &index);
        break;
    case HUB_JOB_RESET_PASSWORD:
        err = hub_finish_reset(hub, job, conn, &index);
        break;
    case HUB_JOB_NORMALIZE_AVATAR:
    case HUB_JOB_CHANGE_PASSWORD:
    case HUB_JOB_VERIFY_FOR_ACTION:
        err = ERR_INVALID_ARG;
        break;
    }
    if (err != ERR_OK) {
        hub_refuse(hub, conn, err);
        return;
    }
    if (hub_totp_challenge_if_enabled(hub, conn, index)) {
        return;
    }
    hub_accept_with_password(hub, conn, index);
}

ErrCode hub_handle_sign_out(Hub *hub, HubConn *conn) {
    uint64_t session_id = conn->session_id;
    ErrCode err = sdb_delete_session(hub->db, session_id);
    if (err != ERR_OK) {
        return err;
    }
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        if (hub->conns[i]->session_id == session_id) {
            hub_close_conn_later(hub->conns[i], ERR_OK);
        }
    }
    return ERR_OK;
}

ErrCode hub_issue_reset_code(const char *db_path, StrSlice user_name, char out_code[RESET_CODE_CHARS + 1]) {
    if (db_path == NULL || out_code == NULL || !proto_user_name_is_valid(user_name)) {
        return ERR_INVALID_ARG;
    }
    out_code[0] = '\0';
    ServerDb *db = NULL;
    ErrCode err = sdb_open(db_path, &db);
    bool found = false;
    uint64_t user_id = 0;
    if (err == ERR_OK) {
        err = sdb_find_user_id(db, user_name, &found, &user_id);
    }
    if (err == ERR_OK && !found) {
        err = ERR_NOT_FOUND;
    }
    if (err == ERR_OK) {
        char code[RESET_CODE_CHARS + 1];
        uint8_t hash[AUTH_SECRET_HASH_BYTES];
        auth_reset_code_generate(code);
        auth_reset_code_hash(str_make(code, RESET_CODE_CHARS), hash);
        int64_t now = hub_wall_clock_ms();
        err = sdb_set_reset_code(db, user_id, hash, now, now + HUB_RESET_CODE_TTL_MS);
        if (err == ERR_OK) {
            memcpy(out_code, code, sizeof(code));
        }
        crypto_wipe(code, sizeof(code));
        crypto_wipe(hash, sizeof(hash));
    }
    sdb_close(&db);
    return err;
}
