// Part 15 (protocol v14): account security for a signed-in user.
//
//   CHANGE_PASSWORD  the worker checks the old password and hashes the new
//                    one; then every session is revoked, this connection
//                    gets a fresh token and every other device is signed out.
//   DELETE_ACCOUNT   password checked on the worker, then the account is
//                    emptied in one transaction (sdb_deactivate_user). The
//                    row and its name stay, so history keeps its author and
//                    nobody can register the name to impersonate them.
//   TOTP             BEGIN (password) -> PENDING with a fresh secret;
//                    CONFIRM (code) -> ENABLED with 8 one-time recovery
//                    codes (stored hashed); DISABLE (password + code).
//   Sign-in 2FA      after a correct password the connection is parked
//                    and asked for a code (TOTP_VERIFY). Wrong codes are
//                    counted per account in a persisted window, and an
//                    accepted step can never be used again (replay).
//   KEY_BACKUP       an opaque sealed identity, stored as-is.
//
// Passwords, codes and secrets are never logged and are wiped after use.

#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub_internal.h"

_Static_assert(SDB_TOTP_SECRET_BYTES == PROTO_TOTP_SECRET_BYTES, "TOTP secret size mismatch");
_Static_assert(TOTP_SECRET_BYTES == PROTO_TOTP_SECRET_BYTES, "TOTP secret size mismatch");
_Static_assert(SDB_MAX_KEY_BACKUP_BYTES == PROTO_MAX_KEY_BACKUP_BYTES, "key backup size mismatch");

// ===========================================================================
// Account flags (WELCOME)
// ===========================================================================

static bool hub_totp_is_enabled(Hub *hub, uint64_t user_id) {
    SdbTotp totp = {0};
    bool found = false;
    ErrCode err = sdb_get_totp(hub->db, user_id, &found, &totp);
    bool is_enabled = err == ERR_OK && found && totp.is_enabled;
    crypto_wipe(&totp, sizeof(totp));
    return is_enabled;
}

static bool hub_has_key_backup(Hub *hub, uint64_t user_id) {
    uint8_t blob[SDB_MAX_KEY_BACKUP_BYTES];
    size_t len = 0;
    int64_t updated = 0;
    bool found = false;
    ErrCode err = sdb_get_key_backup(hub->db, user_id, &found, &updated, blob, sizeof(blob), &len);
    return err == ERR_OK && found;
}

uint8_t hub_account_flags(Hub *hub, int32_t index) {
    const HubUser *user = &hub->users[index];
    uint8_t flags = 0;
    if (user->has_e2ee_key) {
        flags |= (uint8_t)PROTO_ACCOUNT_HAS_IDENTITY;
    }
    if (hub_totp_is_enabled(hub, user->id)) {
        flags |= (uint8_t)PROTO_ACCOUNT_TOTP_ENABLED;
    }
    if (hub_has_key_backup(hub, user->id)) {
        flags |= (uint8_t)PROTO_ACCOUNT_HAS_KEY_BACKUP;
    }
    if (user->guest_kind != PROTO_GUEST_NONE) {
        flags |= (uint8_t)PROTO_ACCOUNT_GUEST;  // Part 16: the client hides what guests cannot do.
    }
    return flags;
}

// ===========================================================================
// Worker jobs
// ===========================================================================

// Queues a password check for the signed-in user. The connection keeps
// working meanwhile; only one such job at a time.
static ErrCode hub_submit_account_job(Hub *hub, HubConn *conn, HubJob *job, StrSlice password) {
    HubUser *user = &hub->users[conn->user_index];
    if (conn->is_account_job_pending) {
        hub_send_error(conn, PROTO_ERR_BUSY, 0);
        return ERR_OK;
    }
    if (link_now_ms() < user->locked_until_ms) {
        hub_send_error(conn, PROTO_ERR_RATE_LIMITED, 0);
        return ERR_OK;
    }
    bool has_hash = false;
    ErrCode err = sdb_password_hash(hub->db, user->id, job->hash, &has_hash);
    if (err != ERR_OK || !has_hash) {
        hub_send_error(conn, PROTO_ERR_AUTH_FAILED, 0);
        return ERR_OK;
    }
    job->conn_serial = conn->serial;
    job->user_id = user->id;
    job->cost = hub->config.password_cost;
    memcpy(job->password, password.ptr, password.len);
    job->password_len = password.len;
    err = hub_worker_submit(hub->worker, job);  // Wipes `job` on success.
    if (err != ERR_OK) {
        hub_send_error(conn, PROTO_ERR_BUSY, 0);
        return ERR_OK;
    }
    conn->is_account_job_pending = true;
    return ERR_OK;
}

ErrCode hub_handle_change_password(Hub *hub, HubConn *conn, const Packet *p) {
    HubJob job = {0};
    job.type = HUB_JOB_CHANGE_PASSWORD;
    StrSlice next = p->data.change_password.new_password;
    memcpy(job.new_password, next.ptr, next.len);
    job.new_password_len = next.len;
    ErrCode err = hub_submit_account_job(hub, conn, &job, p->data.change_password.old_password);
    crypto_wipe(&job, sizeof(job));
    return err;
}

ErrCode hub_handle_delete_account(Hub *hub, HubConn *conn, const Packet *p) {
    HubJob job = {0};
    job.type = HUB_JOB_VERIFY_FOR_ACTION;
    job.action = HUB_ACTION_DELETE_ACCOUNT;
    ErrCode err = hub_submit_account_job(hub, conn, &job, p->data.delete_account.password);
    crypto_wipe(&job, sizeof(job));
    return err;
}

// ===========================================================================
// TOTP codes
// ===========================================================================

static Packet hub_totp_state_packet(ProtoTotpState state) {
    Packet p = {0};
    p.type = PACKET_TOTP;
    p.data.totp.is_from_server = true;
    p.data.totp.state = state;
    return p;
}

// Whether the account is inside a window that has used up its wrong codes.
static bool hub_totp_is_locked(const SdbTotp *totp, int64_t now) {
    bool is_window_open = totp->fail_window_ms > 0 && now - totp->fail_window_ms < HUB_TOTP_FAIL_WINDOW_MS;
    return is_window_open && totp->fail_count >= HUB_TOTP_MAX_FAILURES;
}

static void hub_totp_note_failure(SdbTotp *totp, int64_t now) {
    if (totp->fail_window_ms == 0 || now - totp->fail_window_ms >= HUB_TOTP_FAIL_WINDOW_MS) {
        totp->fail_window_ms = now;
        totp->fail_count = 0;
    }
    totp->fail_count++;
}

// ERR_OK (step recorded), ERR_AUTH_FAILED (counted) or ERR_RATE_LIMITED.
// `require_enabled` false: the code confirms a pending enrollment.
static ErrCode hub_totp_check(Hub *hub, uint64_t user_id, uint32_t code, bool require_enabled) {
    SdbTotp totp = {0};
    bool found = false;
    ErrCode err = sdb_get_totp(hub->db, user_id, &found, &totp);
    if (err != ERR_OK || !found || totp.is_enabled != require_enabled) {
        crypto_wipe(&totp, sizeof(totp));
        return (err == ERR_OK) ? ERR_AUTH_FAILED : err;
    }
    int64_t now = hub_wall_clock_ms();
    if (hub_totp_is_locked(&totp, now)) {
        crypto_wipe(&totp, sizeof(totp));
        return ERR_RATE_LIMITED;
    }
    uint64_t step = 0;
    ErrCode verdict = totp_verify(totp.secret, code, now / 1000, totp.last_step, &step);
    if (verdict == ERR_OK) {
        totp.last_step = step;
        totp.fail_count = 0;
        totp.fail_window_ms = 0;
    } else {
        hub_totp_note_failure(&totp, now);
        verdict = ERR_AUTH_FAILED;
    }
    err = sdb_update_totp_state(hub->db, user_id, &totp);
    crypto_wipe(&totp, sizeof(totp));
    return (err != ERR_OK) ? err : verdict;
}

// A wrong recovery code counts against the same window as a wrong code.
static ErrCode hub_totp_take_recovery(Hub *hub, uint64_t user_id, const char code[RESET_CODE_CHARS]) {
    SdbTotp totp = {0};
    bool found = false;
    ErrCode err = sdb_get_totp(hub->db, user_id, &found, &totp);
    if (err != ERR_OK || !found || !totp.is_enabled) {
        crypto_wipe(&totp, sizeof(totp));
        return (err == ERR_OK) ? ERR_AUTH_FAILED : err;
    }
    int64_t now = hub_wall_clock_ms();
    ErrCode verdict = ERR_RATE_LIMITED;
    if (!hub_totp_is_locked(&totp, now)) {
        uint8_t hash[AUTH_SECRET_HASH_BYTES];
        bool matched = false;
        auth_reset_code_hash(str_make(code, RESET_CODE_CHARS), hash);
        err = sdb_take_recovery_code(hub->db, user_id, hash, &matched);
        crypto_wipe(hash, sizeof(hash));
        verdict = matched ? ERR_OK : ERR_AUTH_FAILED;
        if (err == ERR_OK && !matched) {
            hub_totp_note_failure(&totp, now);
            err = sdb_update_totp_state(hub->db, user_id, &totp);
        }
    }
    crypto_wipe(&totp, sizeof(totp));
    return (err != ERR_OK) ? err : verdict;
}

// Eight fresh recovery codes: shown once, stored only as hashes.
static ErrCode hub_totp_issue_recovery(Hub *hub, uint64_t user_id, Packet *out) {
    uint8_t hashes[PROTO_TOTP_RECOVERY_CODES][SDB_SECRET_HASH_BYTES];
    for (uint32_t i = 0; i < PROTO_TOTP_RECOVERY_CODES; i++) {
        char code[RESET_CODE_CHARS + 1];
        auth_reset_code_generate(code);
        auth_reset_code_hash(str_make(code, RESET_CODE_CHARS), hashes[i]);
        memcpy(out->data.totp.recovery_codes[i], code, RESET_CODE_CHARS);
        crypto_wipe(code, sizeof(code));
    }
    out->data.totp.recovery_count = PROTO_TOTP_RECOVERY_CODES;
    ErrCode err = sdb_set_recovery_codes(hub->db, user_id, (const uint8_t (*)[SDB_SECRET_HASH_BYTES])hashes,
                                         PROTO_TOTP_RECOVERY_CODES);
    crypto_wipe(hashes, sizeof(hashes));
    return err;
}

static ErrCode hub_totp_confirm(Hub *hub, HubConn *conn, uint32_t code) {
    uint64_t user_id = hub->users[conn->user_index].id;
    ErrCode err = hub_totp_check(hub, user_id, code, false);
    if (err == ERR_AUTH_FAILED || err == ERR_RATE_LIMITED) {
        hub_send_error(conn, proto_error_from_err(err), 0);
        return ERR_OK;
    }
    if (err != ERR_OK) {
        return err;
    }
    SdbTotp totp = {0};
    bool found = false;
    err = sdb_get_totp(hub->db, user_id, &found, &totp);
    if (err == ERR_OK && found) {
        totp.is_enabled = true;
        err = sdb_update_totp_state(hub->db, user_id, &totp);
    }
    crypto_wipe(&totp, sizeof(totp));
    Packet reply = hub_totp_state_packet(PROTO_TOTP_STATE_ENABLED);
    if (err == ERR_OK) {
        err = hub_totp_issue_recovery(hub, user_id, &reply);
    }
    if (err == ERR_OK) {
        hub_send(conn, &reply);
        LOG_INFO("user id %llu enabled 2FA", (unsigned long long)user_id);
    }
    crypto_wipe(&reply, sizeof(reply));
    return err;
}

ErrCode hub_handle_totp(Hub *hub, HubConn *conn, const Packet *p) {
    if (!totp_is_available()) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);  // PROTO_FEATURE_TOTP is clear.
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    HubJob job = {0};
    ErrCode err = ERR_OK;
    switch (p->data.totp.action) {
    case PROTO_TOTP_CONFIRM:
        return hub_totp_confirm(hub, conn, p->data.totp.code);
    case PROTO_TOTP_BEGIN:
        if (hub_totp_is_enabled(hub, hub->users[conn->user_index].id)) {
            hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);  // Disable first.
            return ERR_OK;
        }
        job.action = HUB_ACTION_TOTP_BEGIN;
        break;
    case PROTO_TOTP_DISABLE:
        job.action = HUB_ACTION_TOTP_DISABLE;
        job.totp_code = p->data.totp.code;
        break;
    }
    job.type = HUB_JOB_VERIFY_FOR_ACTION;
    err = hub_submit_account_job(hub, conn, &job, p->data.totp.password);
    crypto_wipe(&job, sizeof(job));
    return err;
}

static ErrCode hub_totp_begin(Hub *hub, HubConn *conn, uint64_t user_id) {
    Packet reply = hub_totp_state_packet(PROTO_TOTP_STATE_PENDING);
    crypto_random_bytes(reply.data.totp.secret, PROTO_TOTP_SECRET_BYTES);
    ErrCode err = sdb_set_totp_pending(hub->db, user_id, reply.data.totp.secret);
    if (err == ERR_OK) {
        hub_send(conn, &reply);
    }
    crypto_wipe(&reply, sizeof(reply));
    return err;
}

static ErrCode hub_totp_disable(Hub *hub, HubConn *conn, uint64_t user_id, uint32_t code) {
    ErrCode err = hub_totp_check(hub, user_id, code, true);
    if (err == ERR_AUTH_FAILED || err == ERR_RATE_LIMITED) {
        hub_send_error(conn, proto_error_from_err(err), 0);
        return ERR_OK;
    }
    if (err == ERR_OK) {
        err = sdb_delete_totp(hub->db, user_id);
    }
    if (err == ERR_OK) {
        Packet reply = hub_totp_state_packet(PROTO_TOTP_STATE_DISABLED);
        hub_send(conn, &reply);
        LOG_INFO("user id %llu disabled 2FA", (unsigned long long)user_id);
    }
    return err;
}

// ===========================================================================
// Sign-in challenge
// ===========================================================================

static void hub_send_totp_challenge(HubConn *conn, bool is_retry) {
    Packet p = {0};
    p.type = PACKET_TOTP_VERIFY;
    p.data.totp_verify.is_from_server = true;
    p.data.totp_verify.is_retry = is_retry;
    hub_send(conn, &p);
}

bool hub_totp_challenge_if_enabled(Hub *hub, HubConn *conn, int32_t index) {
    if (!hub_totp_is_enabled(hub, hub->users[index].id)) {
        return false;
    }
    conn->is_totp_pending = true;
    conn->totp_user_index = index;
    conn->auth_deadline_ms = link_now_ms() + HUB_TOTP_CHALLENGE_MS;
    hub_send_totp_challenge(conn, false);
    return true;
}

ErrCode hub_handle_totp_verify(Hub *hub, HubConn *conn, const Packet *p) {
    int32_t index = conn->totp_user_index;
    if (index < 0 || (uint32_t)index >= hub->user_count || hub->users[index].is_deactivated) {
        hub_refuse(hub, conn, ERR_AUTH_FAILED);
        return ERR_OK;
    }
    uint64_t user_id = hub->users[index].id;
    ErrCode err = p->data.totp_verify.is_recovery
                      ? hub_totp_take_recovery(hub, user_id, p->data.totp_verify.recovery_code)
                      : hub_totp_check(hub, user_id, p->data.totp_verify.code, true);
    if (err == ERR_AUTH_FAILED) {
        hub_note_failed_login(hub, user_id);
        hub_send_totp_challenge(conn, true);
        return ERR_OK;
    }
    if (err != ERR_OK) {
        hub_refuse(hub, conn, (err == ERR_RATE_LIMITED) ? err : ERR_AUTH_FAILED);
        return ERR_OK;
    }
    conn->is_totp_pending = false;
    conn->totp_user_index = -1;
    hub_accept_with_password(hub, conn, index);
    return ERR_OK;
}

// ===========================================================================
// Password change and account deletion
// ===========================================================================

static ErrCode hub_finish_change_password(Hub *hub, HubConn *conn, const HubJob *job) {
    int32_t index = conn->user_index;
    ErrCode err = sdb_set_password_hash(hub->db, job->user_id, job->new_hash);
    if (err == ERR_OK) {
        err = sdb_delete_user_sessions(hub->db, job->user_id);
    }
    Packet reply = {0};
    reply.type = PACKET_CHANGE_PASSWORD;
    reply.data.change_password.is_from_server = true;
    uint64_t session_id = 0;
    if (err == ERR_OK) {
        err = hub_issue_session(hub, index, reply.data.change_password.token, &session_id);
    }
    if (err == ERR_OK) {
        conn->session_id = session_id;
        hub->users[index].failed_logins = 0;
        hub_close_user_conns(hub, index, conn);  // Every other device signs in again.
        hub_send(conn, &reply);
        LOG_INFO("user id %llu changed their password", (unsigned long long)job->user_id);
    }
    crypto_wipe(&reply, sizeof(reply));
    return err;
}

static void hub_clear_memberships(Hub *hub, int32_t index) {
    HubUser *user = &hub->users[index];
    for (uint32_t ch = 0; ch < hub->channel_count; ch++) {
        if (!hub_bit_get(user->channel_bits, ch)) {
            continue;
        }
        hub_set_membership(hub, (int32_t)ch, index, false);
        Packet left = {0};
        left.type = PACKET_MEMBER_LEFT;
        left.data.member_left.channel_id = hub->channels[ch].id;
        left.data.member_left.user_id = user->id;
        hub_send_to_members(hub, (int32_t)ch, &left);
        if (hub_note_departure(hub, (int32_t)ch) != ERR_OK) {
            LOG_WARN("could not bump the member epoch of channel %llu", (unsigned long long)hub->channels[ch].id);
        }
    }
}

static void hub_clear_user_memory(HubUser *user, const uint8_t token_hash[SDB_TOKEN_HASH_BYTES], uint64_t revision) {
    HubProfile *profile = &user->profile;
    free(profile->extras_wire);
    memset(profile, 0, sizeof(*profile));
    profile->revision = revision;
    memcpy(user->token_hash, token_hash, SDB_TOKEN_HASH_BYTES);
    user->has_password = false;
    user->has_e2ee_key = false;
    memset(&user->e2ee_key, 0, sizeof(user->e2ee_key));
    user->is_deactivated = true;
    user->presence = PROTO_PRESENCE_OFFLINE;
}

static ErrCode hub_delete_account(Hub *hub, HubConn *conn) {
    int32_t index = conn->user_index;
    HubUser *user = &hub->users[index];
    uint8_t unusable[SDB_TOKEN_HASH_BYTES];
    crypto_random_bytes(unusable, sizeof(unusable));
    uint64_t revision = user->profile.revision + 1u;
    ErrCode err = sdb_deactivate_user(hub->db, user->id, unusable, revision, hub_wall_clock_ms());
    if (err != ERR_OK) {
        return err;
    }
    Packet gone = {0};
    gone.type = PACKET_DELETE_ACCOUNT;
    gone.data.delete_account.is_from_server = true;
    hub_send_to_user(hub, index, &gone);  // Every device: stop reconnecting.
    hub_clear_memberships(hub, index);
    hub_clear_user_memory(user, unusable, revision);
    hub_user_groups_forget_user(hub, user->id);
    hub_close_user_conns(hub, index, NULL);
    hub_broadcast_user(hub, index);
    Packet profile = hub_profile_packet(user);
    hub_broadcast_about(hub, index, &profile);
    LOG_INFO("user id %llu deleted their account", (unsigned long long)user->id);
    return ERR_OK;
}

static ErrCode hub_finish_action(Hub *hub, HubConn *conn, const HubJob *job) {
    switch (job->action) {
    case HUB_ACTION_DELETE_ACCOUNT: return hub_delete_account(hub, conn);
    case HUB_ACTION_TOTP_BEGIN:     return hub_totp_begin(hub, conn, job->user_id);
    case HUB_ACTION_TOTP_DISABLE:   return hub_totp_disable(hub, conn, job->user_id, job->totp_code);
    }
    return ERR_INVALID_ARG;
}

void hub_account_on_result(Hub *hub, HubJob *job) {
    HubConn *conn = hub_find_conn_by_serial(hub, job->conn_serial);
    if (job->err == ERR_AUTH_FAILED) {
        hub_note_failed_login(hub, job->user_id);  // Even if the conn left.
    }
    if (conn == NULL || conn->should_close || conn->user_index < 0 ||
        hub->users[conn->user_index].id != job->user_id) {
        return;
    }
    conn->is_account_job_pending = false;
    if (job->err != ERR_OK) {
        hub_send_error(conn, proto_error_from_err(job->err), 0);
        return;
    }
    ErrCode err = (job->type == HUB_JOB_CHANGE_PASSWORD) ? hub_finish_change_password(hub, conn, job)
                                                          : hub_finish_action(hub, conn, job);
    if (err != ERR_OK) {
        LOG_ERROR("account action failed: %s", err_str(err));
        hub_close_conn_later(conn, err);
    }
}

// ===========================================================================
// Key backups
// ===========================================================================

static Packet hub_key_backup_packet(bool has_backup, int64_t updated_at_ms, ByteSlice blob) {
    Packet p = {0};
    p.type = PACKET_KEY_BACKUP;
    p.data.key_backup.is_from_server = true;
    p.data.key_backup.has_backup = has_backup;
    if (has_backup) {
        p.data.key_backup.updated_at_ms = updated_at_ms;
        p.data.key_backup.blob = blob;
    }
    return p;
}

ErrCode hub_handle_key_backup(Hub *hub, HubConn *conn, const Packet *p) {
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    uint64_t user_id = hub->users[conn->user_index].id;
    uint8_t blob[SDB_MAX_KEY_BACKUP_BYTES];
    size_t len = 0;
    int64_t updated = hub_wall_clock_ms();
    bool found = false;
    ErrCode err = ERR_OK;
    switch (p->data.key_backup.op) {
    case PROTO_KEY_BACKUP_PUT:
        err = sdb_set_key_backup(hub->db, user_id, updated, p->data.key_backup.blob);
        found = err == ERR_OK;
        len = p->data.key_backup.blob.len;
        memcpy(blob, p->data.key_backup.blob.ptr, len);  // Decoder capped it at 1024.
        break;
    case PROTO_KEY_BACKUP_GET:
        err = sdb_get_key_backup(hub->db, user_id, &found, &updated, blob, sizeof(blob), &len);
        break;
    case PROTO_KEY_BACKUP_DELETE:
        err = sdb_delete_key_backup(hub->db, user_id);
        break;
    }
    if (err != ERR_OK) {
        return err;
    }
    Packet reply = hub_key_backup_packet(found, updated, bytes_make(blob, len));
    hub_send(conn, &reply);
    return ERR_OK;
}
