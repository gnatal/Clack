# `server/features/auth/` Notes

Sign-in, password and TOTP security, invites and guest visibility.

## `auth_api.h`
- `ErrCode hub_load_keys(Hub *hub);` — --- Accounts (hub_auth.c) --- Loads the identity and token keys, creating them on first start.
- `void hub_auth_on_result(Hub *hub, HubJob *job);` — A password job came back from the worker.
- `void hub_user_load_profile(HubUser *user, const SdbUser *row);` — Applies a pending profile change for the appended user (startup).
- `void hub_accept_with_password(Hub *hub, HubConn *conn, int32_t index);` — Signs `index` in on `conn` after its password (and 2FA code) were accepted.
- `void hub_close_user_conns(Hub *hub, int32_t index, const HubConn *keep);` — Revokes the session-holding connections of a user except `keep`.
- `ErrCode hub_issue_session(Hub *hub, int32_t index, uint8_t out_token[AUTH_TOKEN_BYTES], uint6...` — A new session row and its signed token.
- `void hub_refuse(Hub *hub, HubConn *conn, ErrCode err);` — Refuses a sign-in: ERROR, then close.
- `ErrCode hub_handle_totp_verify(Hub *hub, HubConn *conn, const Packet *packet);` — A sign-in that passed the password: TOTP_VERIFY from a parked connection.
- `bool hub_totp_challenge_if_enabled(Hub *hub, HubConn *conn, int32_t index);` — After a correct password: true when the account needs a 2FA code first (the challenge has been sent and the connection is parked).
- `uint8_t hub_account_flags(Hub *hub, int32_t index);` — ProtoAccountFlags for WELCOME.
- `void hub_account_on_result(Hub *hub, HubJob *job);` — Account-scoped worker jobs (CHANGE_PASSWORD, VERIFY_FOR_ACTION).
- `bool hub_user_can_see(const Hub *hub, int32_t viewer_index, int32_t subject_index);` — --- Guests (hub_guest.c, Part 16) --- Whether `viewer` may learn about `subject` (directory, profile, keys, DMs). Members see everyone; a guest sees themselves and the people they share a (not deleted) channel with.
- `void hub_broadcast_about(Hub *hub, int32_t subject_index, const Packet *p);` — Sends `p` (about `subject_index`) to every chat connection allowed to see it.
- `void hub_broadcast_to_members_only(Hub *hub, const Packet *p);` — Sends `p` to every chat connection of a non-guest account.
- `void hub_guest_reveal_channel(Hub *hub, int32_t channel_index, int32_t user_index);` — After `user_index` joined a channel: guests on either side learn about the people they can now see (USER, PROFILE and identity key).
- `void hub_reveal_user(Hub *hub, int32_t viewer_index, int32_t subject_index);` — Sends USER, PROFILE (if any) and IDENTITY_KEY (if any) of subject to viewer.
- `ErrCode hub_handle_guest_invite_create(Hub *hub, HubConn *conn, const Packet *packet);` — hub_invite.c.
- `ErrCode hub_guest_apply_invite(Hub *hub, const uint8_t invite_hash[SDB_INVITE_HASH_BYTES], ui...` — After a REGISTER spent an invite: a guest invite marks the account a guest and stores its memberships (instead of #general). Runs inside the open account transaction; memory is updated by the caller after commit.
- `void hub_guest_join_granted(Hub *hub, int32_t user_index, const HubGuestGrant *grant);` — Applies a committed grant to the new account in memory and tells the channels' members.
- `uint64_t hub_global_user_id(const uint8_t hub_identity[AUTH_IDENTITY_PUBLIC_BYTES], uint64_t...` — The deterministic id E2EE binds for a local user in shared channels.
- `void hub_send_workspace_info(Hub *hub, HubConn *conn);` — --- Workspace info & invites (hub_invite.c, Part 13) ---
- `ErrCode hub_check_registration(Hub *hub, StrSlice name, bool has_invite, const char *invite_c...` — Registration policy for a new account named `name` with an optional invite (canonical code). ERR_OK, ERR_REGISTRATION_CLOSED or ERR_INVALID_INVITE. Read-only: the invite is spent in hub_create_account.

## `auth_state.h`
- `#define HUB_MAX_DATA_CONNS_PER_USER 2u` — Data connections (blob transfers) a single user may hold open at once.
- `#define HUB_MAX_SESSIONS_PER_USER  20u` — Accounts (Part 5). Sessions a user may hold at once (one per device): signing in on a 21st device signs the oldest one out.
- `#define HUB_FREE_LOGIN_FAILURES    5u` — Wrong passwords before an account starts to be locked out; each further failure doubles the lock, up to HUB_MAX_LOGIN_LOCK_MS.
- `#define HUB_MAX_LISTED_INVITES     100u` — Self-hosting (Part 13). Invites a member may list at once, and how often the hub checks whether its TLS certificate files were renewed on disk.
- `uint64_t link_id;` — 0 = free slot.
- `uint64_t requester_serial;` — The new device.
- `uint64_t responder_serial;` — 0 until a device OFFERs.
- `int64_t deadline_ms;` — Monotonic.
- `int64_t deadline_ms;` — Monotonic: the whole exchange must finish by then.
- `int32_t user_index;` — -1 until AUTH succeeds. Identity comes ONLY from here.
- `TokenBucket register_bucket;` — Hub-wide: new accounts per second.

## `db_invites.c`
- **File overview:** Invite links and guest invites. Owns its SQL as a `SdbStmtSql` list (`SDB_TABLE_INVITES`) that server_db.c prepares at open. Every query is a prepared statement with bound parameters; rows read back are validated like any stored input before they reach the wire.
- `{SDB_STMT_INSERT_INVITE,` — --- Part 13 (protocol v12): invites ---
- `{SDB_STMT_REDEEM_INVITE,` — One statement: SQLite applies it atomically, so two registrations can never both take the last use of an invite.
- `static bool sdb_read_invite(sqlite3_stmt *stmt, SdbInvite *out) {` — Columns: id, code_hash, creator_id, created_at_ms, expires_at_ms, max_uses, uses_count, revoked. Rows are validated like any stored input.
- `if (sdb_read_invite(stmt, &inv) &&` — The index found it; the constant-time compare is what decides.
- `return err;` — Expired, revoked or used up meanwhile.

## `db_invites.h`
- `bool sdb_invite_is_usable(const SdbInvite *invite, int64_t now_ms);` — Usable = not revoked, not expired at now_ms, and not used up.
- `ErrCode sdb_find_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], bool *o...` — out_found false when no invite has this hash. The stored hash is compared in constant time before a row counts as found.
- `ErrCode sdb_redeem_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint6...` — Spends one use if (and only if) the invite is usable at now_ms, in a single atomic statement; records who redeemed it. *out_redeemed false otherwise.
- `ErrCode sdb_revoke_invite(ServerDb *db, uint64_t invite_id, uint64_t creator_id, bool *out_fo...` — creator_id 0: any invite (operator). Otherwise only that creator's.
- `ErrCode sdb_visit_invites(ServerDb *db, uint64_t creator_id, uint64_t after_id, uint32_t limit,` — creator_id 0: every invite. At most `limit` rows with id > after_id.
- `ErrCode sdb_set_invite_guest(ServerDb *db, uint64_t invite_id, uint8_t guest_kind, ByteSlice...` — channel_ids: big-endian u64s (at most SDB_MAX_GUEST_CHANNELS).
- `ErrCode sdb_invite_guest(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint8_...` — The guest grant of the invite with this hash (kind 0 and no ids for a member invite). Ids are NOT validated here.

## `db_sessions.c`
- **File overview:** Passwords, sessions, reset codes, TOTP, recovery codes and key backups. Owns its SQL as a `SdbStmtSql` list (`SDB_TABLE_SESSIONS`) that server_db.c prepares at open. Every query is a prepared statement with bound parameters; rows read back are validated like any stored input before they reach the wire.
- `{SDB_STMT_PRUNE_USER_SESSIONS,` — Keeps a user's newest ?2 sessions (oldest devices are signed out).
- `ErrCode sdb_password_hash(ServerDb *db, uint64_t user_id, char out_hash[SDB_PASSWORD_HASH_CHA...` — Passwords and profiles
- `if (hash.len > 0 && hash.len < SDB_PASSWORD_HASH_CHARS) {` — A stored hash that does not fit is treated as no match, never cut.
- `ErrCode sdb_insert_session(ServerDb *db, uint64_t user_id, const uint8_t secret_hash[SDB_SECR...` — Sessions
- `return ERR_OK;` — A forged id beyond SQLite's range: simply unknown.
- `static ErrCode sdb_find_reset_code(ServerDb *db, uint64_t user_id, uint8_t out_hash[SDB_SECRE...` — The stored hash and expiry; *out_found false when the user has no code.
- `sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_RESET);` — Single use: spent before the new password is even hashed.
- `ErrCode sdb_get_totp(ServerDb *db, uint64_t user_id, bool *out_found, SdbTotp *out_totp) {` — TOTP
- `ErrCode sdb_get_key_backup(ServerDb *db, uint64_t user_id, bool *out_found, int64_t *out_upda...` — Key backups

## `db_sessions.h`
- `ErrCode sdb_password_hash(ServerDb *db, uint64_t user_id, char out_hash[SDB_PASSWORD_HASH_CHA...` — out_has false for an account without a password (pre-v5).
- `ErrCode sdb_prune_sessions(ServerDb *db, uint64_t user_id, int64_t now_ms, uint32_t keep);` — Deletes expired sessions, then all but the user's newest `keep` (if user_id != 0).
- `ErrCode sdb_refresh_session(ServerDb *db, uint64_t session_id, const uint8_t secret_hash[SDB_...` — Token refresh: the session gets a new secret and expiry (the old token dies).
- `ErrCode sdb_delete_user_sessions(ServerDb *db, uint64_t user_id);` — Revokes every session of the user (after a password reset).
- `ErrCode sdb_set_reset_code(ServerDb *db, uint64_t user_id, const uint8_t code_hash[SDB_SECRET...` — Password reset codes: one per user; setting replaces the previous one.
- `ErrCode sdb_take_reset_code(ServerDb *db, uint64_t user_id, const uint8_t code_hash[SDB_SECRE...` — Spends the user's code if `code_hash` matches it and it has not expired: out_matches true and the row is deleted. An expired row is deleted without matching. A wrong code leaves the row (the hub's lockout bounds the guesses).
- `ErrCode sdb_set_totp_pending(ServerDb *db, uint64_t user_id, const uint8_t secret[SDB_TOTP_SE...` — Stores a new pending (not yet enabled) secret; never replaces an enabled one.
- `ErrCode sdb_delete_totp(ServerDb *db, uint64_t user_id);` — Removes the secret and every recovery code.
- `ErrCode sdb_set_recovery_codes(ServerDb *db, uint64_t user_id, const uint8_t (*hashes)[SDB_SE...` — Replaces every recovery code of the user with these hashes.
- `ErrCode sdb_take_recovery_code(ServerDb *db, uint64_t user_id, const uint8_t hash[SDB_SECRET_...` — Spends a recovery code: *out_matched true when it existed (now deleted).

## `hub_auth.c`
- `ErrCode hub_issue_bot_session(Hub *hub, int32_t index, uint8_t out_token[AUTH_TOKEN_BYTES]) {` — A bot has no usable password: this session token is its only way in, and it is deleted on rotate and revoke.
- **File overview:** Accounts (Part 5): the hub's keys, AUTH in its three forms, sessions and sign-out. See documentation/auth_and_profiles.md.
- **File overview:** TOKEN checked right here: the mac (auth_token_verify), then the session row (revocation, expiry, secret). LOGIN the stored Argon2id hash and the password go to the worker; the connection is parked (is_auth_pending) until it answers. REGISTER the worker hashes the password, then the account is created (or, with a valid pre-v5 token, its first password is set). RESET the operator's one-time code is checked (and spent) here, the worker hashes the new password, then every older session of the account is revoked (v6). SSO (v19) an OpenID Connect ID token, verified in hub_sso.c.
- `#include <stdlib.h>` — Part 21: an account an admin deactivated is refused on every path (ERR_ACCOUNT_DISABLED), and a hub in SSO-only mode refuses passwords.
- `#include <stdlib.h>` — Sessions slide: a token used in the second half of its life is replaced by a fresh one in WELCOME (the old one stops working).
- `#include <stdlib.h>` — Passwords and tokens are never logged; every copy is wiped after use.
- `static ErrCode hub_load_or_create(Hub *hub, const char *key, uint8_t *value, size_t len, bool...` — Keys
- `auth_identity_generate(hub->identity.public_key, hub->identity.secret_key);` — First start (or a half-written pair): a fresh identity. Clients that pinned an older one will refuse this hub, by design.
- `static size_t hub_copy_valid(char *out, size_t cap, StrSlice text, bool (*is_valid)(StrSlice)) {` — Startup: stored profiles are validated like wire input
- `user->is_deactivated = row->is_deactivated;` — Part 15: extras are kept in wire form, and only if they decode.
- `static uint64_t hub_session_ttl(const Hub *hub) {` — Accepting a connection
- `ErrCode hub_issue_session(Hub *hub, int32_t index, uint8_t out_token[AUTH_TOKEN_BYTES], uint6...` — A new session row and its signed token.
- `static void hub_accept_chat(Hub *hub, HubConn *conn, int32_t index, uint64_t session_id,` — The chat connection is now `index`: WELCOME (with a token after a password), presence, then the bootstrap stream.
- `hub_refresh_presence(hub, index, conn, NULL);` — Before this conn is authed: it gets bootstrap.
- `hub_send_workspace_info(hub, conn);` — v12: name and policy before WELCOME.
- `void hub_accept_with_password(Hub *hub, HubConn *conn, int32_t index) {` — A password was accepted: open a session and let the connection in.
- `LOG_INFO("auth refused: %s", err_str(err));` — Never the name, password or invite.
- `hub_send_workspace_info(hub, conn);` — Tells the client what this hub wants.
- `hub_close_conn_later(conn, err);` — After a best-effort flush.
- `static ErrCode hub_check_token(Hub *hub, StrSlice name, const uint8_t token[AUTH_TOKEN_BYTES],` — TOKEN
- `static ErrCode hub_check_token(Hub *hub, StrSlice name, const uint8_t token[AUTH_TOKEN_BYTES],` — ERR_OK with *out_index and *out_session_id, or the refusal to send.
- `err = ERR_AUTH_FAILED;` — Someone else's token.
- `err = ERR_ACCOUNT_DISABLED;` — Part 21 (its sessions are gone too; belt and braces).
- `if (!found || session.user_id != claims.user_id ||` — A missing row is a revoked (signed out) or pruned session.
- `static bool hub_session_needs_refresh(const Hub *hub, int64_t expires_at_ms) {` — In the second half of its life? Then the next chat sign-in replaces it.
- `static ErrCode hub_refresh_session(Hub *hub, int32_t index, uint64_t session_id,` — Same session row, new secret and expiry: the token the client holds now is dead, and the one written to out_token lasts a full TTL again.
- `static ErrCode hub_accept_token(Hub *hub, HubConn *conn, const Packet *p) {` — A chat sign-in with a token: WELCOME, with a refreshed token when due. A failed refresh is not fatal: the old token is still valid.
- `static ErrCode hub_handle_data_auth(Hub *hub, HubConn *conn, const Packet *p) {` — A data connection needs a session token. It gets no bootstrap, no presence and no chat traffic.
- `int64_t expires_ms = 0;` — Data links never refresh: they reuse the chat link's token.
- `static ErrCode hub_submit_password_job(Hub *hub, HubConn *conn, const Packet *p, HubJobType t...` — LOGIN and REGISTER: handed to the worker
- `job.has_invite = true;` — Only the hash travels with the job; it is spent with the insert.
- `err = hub_worker_submit(hub->worker, &job);` — Wipes `job` on success.
- `if (index < 0 || !hub->users[index].has_password) {` — Unknown name and wrong password get the same answer.
- `const HubUser *user = &hub->users[index];` — Only a pre-v5 account, claimed with the token it was issued.
- `return ERR_AUTH_FAILED;` — A stale client: never silently re-register.
- `return ERR_NAME_TAKEN;` — @mentions must stay unambiguous (Part 15).
- `if (!rate_bucket_take(&hub->auth.register_bucket, &hub->config.live.register_rate, link_now_ms())) {` — The token is taken first so invite guessing is rate limited too.
- `static ErrCode hub_start_reset(Hub *hub, HubConn *conn, const Packet *p) {` — The code is spent before the new password is hashed: it works once. Wrong codes count as failed sign-ins, so the usual lockout applies.
- `return ERR_AUTH_FAILED;` — A deleted account can never be brought back.
- `hub_refuse(hub, conn, ERR_FORBIDDEN);` — Part 21: SSO-only workspace.
- `if (p->data.auth.method == PROTO_AUTH_SSO) {` — A client learns the identity provider's addresses from this refusal (documentation/protocol_v19.md, section 4).
- `return ERR_OK;` — Refusals close the connection themselves.
- `static ErrCode hub_insert_account_row(Hub *hub, const HubJob *job, StrSlice name, const uint8...` — Worker results
- `static ErrCode hub_insert_account_row(Hub *hub, const HubJob *job, StrSlice name, const uint8...` — The user row and the invite use commit together: a full invite or a failed insert leaves neither behind.
- `err = hub_guest_apply_invite(hub, job->invite_hash, *out_id, now, out_grant);` — Part 16.
- `static ErrCode hub_create_account(Hub *hub, const HubJob *job, int32_t *out_index) {` — Creates the account (its token_hash column is random: unusable) and joins it to #general, or (Part 16) to the channels its guest invite grants.
- `return ERR_NAME_TAKEN;` — Registered by someone else while hashing.
- `hub_note_new_account(hub, *out_index);` — Part 21: a new hub's first account owns it.
- `return ERR_NAME_TAKEN;` — Claimed by another connection meanwhile.
- `void hub_close_user_conns(Hub *hub, int32_t index, const HubConn *keep) {` — Every connection of the user except `keep` (the one that reset): their sessions are gone, so their reconnects will be refused.
- `static ErrCode hub_finish_reset(Hub *hub, const HubJob *job, const HubConn *conn, int32_t *ou...` — The new password replaces the old one and signs out every device: if someone else had the account, the reset locks them out.
- `hub_note_failed_login(hub, job->user_id);` — Even if the conn left.
- `return;` — Gone meanwhile; an account it registered still exists.
- `err = ERR_INVALID_ARG;` — Routed to hub_profile.c / hub_account.c, never here.
- `return;` — Parked until the 2FA code arrives (Part 15).
- `ErrCode hub_handle_sign_out(Hub *hub, HubConn *conn) {` — SIGN_OUT
- `ErrCode hub_handle_sign_out(Hub *hub, HubConn *conn) {` — Revokes the session and closes every connection that used it (the chat link and any data links of that device).
- `ErrCode hub_issue_reset_code(const char *db_path, StrSlice user_name, char out_code[RESET_COD...` — Reset codes (operator, offline: clack_server --reset-code NAME)

## `hub_guest.c`
- **File overview:** Part 16 (protocol v15): guest accounts and the visibility graph.
- **File overview:** Security model: A guest is created only by spending a guest invite, which names the channels it may enter (each made by the invite's creator). The grant is stored in the same transaction as the account. A guest sees itself and the people it shares a (not deleted) channel with: nobody else's USER, PROFILE or IDENTITY_KEY ever reaches its connections, and a hidden user looks exactly like a missing one. Guests never browse, join, create or update channels, invite anyone or see user groups (checked by each handler). Members see everyone, guests included (USER carries is_guest).
- `const uint8_t *a = hub->users[viewer_index].channel_bits;` — Deleted channels have no members, so any shared bit is a live channel.
- `id &= 0x7FFFFFFFFFFFFFFFull;` — Fits SQLite's signed INTEGER on every hub.
- `static bool hub_grant_channel_is_open(const Hub *hub, uint64_t channel_id) {` — Registration through a guest invite
- `static bool hub_grant_channel_is_open(const Hub *hub, uint64_t channel_id) {` — A channel a guest grant may still name: a live #channel that is not archived (anything else is skipped, not trusted).
- `grant->kind = (kind == (uint8_t)PROTO_GUEST_MULTI) ? PROTO_GUEST_MULTI : PROTO_GUEST_SINGLE;` — Fail closed: an unknown stored kind is the most restricted one.
- `return (grant->count == 0) ? ERR_INVALID_INVITE : ERR_OK;` — Every channel it named is gone or archived: the invite is useless.
- `Packet user = hub_user_packet(&hub->users[user_index]);` — The channels' members learn about the guest (its own connection is not up yet: its bootstrap introduces everything it may see).

## `hub_invite.c`
- **File overview:** Workspace metadata and invite links (Part 13, protocol v12).
- **File overview:** Invite codes are 20 symbols of the reset-code alphabet (100 random bits). The hub stores only auth_invite_code_hash(code) and shows a code exactly once: to the operator who ran --create-invite, or in the INVITE_LINK answer to the member who created it. Codes are never logged.
- `#include <stdio.h>` — A code is checked (read-only) before the password is hashed, then spent atomically together with the account insert (hub_auth.c), so two people can never both take the last use.
- `static uint32_t hub_features(const Hub *hub) {` — Workspace info
- `features |= PROTO_FEATURE_TOTP;` — Part 15: needs HMAC-SHA1 (OpenSSL).
- `features |= PROTO_FEATURE_FEDERATION;` — Part 16: shared channels exist.
- `features |= PROTO_FEATURE_ADMIN;` — Part 21: roles, the Admin Console, reports.
- `hub_fill_policy(hub, &info);` — Part 21: signed compliance policy, emoji policy, SSO.
- `static bool hub_name_has_allowed_suffix(const HubLiveSettings *live, StrSlice name) {` — Registration policy
- `uint8_t hash[SDB_INVITE_HASH_BYTES];` — An invite on an open hub is still checked: a bad one is an error, not silently ignored (the person would think they joined through it).
- `static void hub_invite_fill(Packet *p, const SdbInvite *inv) {` — Protocol: create / revoke / list
- `static ErrCode hub_invite_insert(ServerDb *db, uint64_t creator_id, uint64_t expires_in_ms, u...` — A fresh code and its stored row. The code leaves only through out_code.
- `bool is_guest = hub_user_is_guest(hub, conn->user_index);` — Part 16: guests never invite.
- `static bool hub_guest_channels_allowed(const Hub *hub, int32_t user_index, ByteSlice ids) {` — Part 16: a guest invite names channels the creator made (and that can still take people); the code and its grant are stored together, so a failure can never leave a full member invite behind.
- `static void hub_invite_reply_with_code(HubConn *conn, const SdbInvite *inv, char code[PROTO_I...` — The one INVITE_LINK that carries the code; the copies are wiped after.
- `hub_send_error(conn, PROTO_ERR_INVALID_INVITE, 0);` — Someone else's invite and no such invite get the same answer.
- `return hub_handle_invite_link_list(hub, conn);` — The caller sees the new state.
- `ErrCode hub_bootstrap_invite(Hub *hub, char out_code[PROTO_INVITE_CODE_CHARS + 1], bool *out_...` — Bootstrap invite (first start of an invite-only hub)
- `ErrCode hub_create_invite(const char *db_path, uint64_t expires_in_ms, uint32_t max_uses,` — Operator tools (offline database access; safe while the hub runs)

## `hub_security.c`
- **File overview:** Part 15 (protocol v14): account security for a signed-in user.
- **File overview:** CHANGE_PASSWORD the worker checks the old password and hashes the new one; then every session is revoked, this connection gets a fresh token and every other device is signed out. DELETE_ACCOUNT password checked on the worker, then the account is emptied in one transaction (sdb_deactivate_user). The row and its name stay, so history keeps its author and nobody can register the name to impersonate them. TOTP BEGIN (password) -> PENDING with a fresh secret; CONFIRM (code) -> ENABLED with 8 one-time recovery codes (stored hashed); DISABLE (password + code). Sign-in 2FA after a correct password the connection is parked and asked for a code (TOTP_VERIFY). Wrong codes are counted per account in a persisted window, and an accepted step can never be used again (replay). KEY_BACKUP an opaque sealed identity, stored as-is.
- `#include <stdlib.h>` — Passwords, codes and secrets are never logged and are wiped after use.
- `static bool hub_totp_is_enabled(Hub *hub, uint64_t user_id) {` — Account flags (WELCOME)
- `flags |= (uint8_t)PROTO_ACCOUNT_GUEST;` — Part 16: the client hides what guests cannot do.
- `static ErrCode hub_submit_account_job(Hub *hub, HubConn *conn, HubJob *job, StrSlice password) {` — Worker jobs
- `static ErrCode hub_submit_account_job(Hub *hub, HubConn *conn, HubJob *job, StrSlice password) {` — Queues a password check for the signed-in user. The connection keeps working meanwhile; only one such job at a time. Each job also spends a token from the user's chat bucket, which all their connections share: otherwise a user with several connections could keep several 64 MiB Argon2 jobs queued and delay everyone else's sign-in.
- `err = hub_worker_submit(hub->worker, job);` — Wipes `job` on success.
- `static Packet hub_totp_state_packet(ProtoTotpState state) {` — TOTP codes
- `static bool hub_totp_is_locked(const SdbTotp *totp, int64_t now) {` — Whether the account is inside a window that has used up its wrong codes.
- `static ErrCode hub_totp_check(Hub *hub, uint64_t user_id, uint32_t code, bool require_enabled) {` — ERR_OK (step recorded), ERR_AUTH_FAILED (counted) or ERR_RATE_LIMITED. `require_enabled` false: the code confirms a pending enrollment.
- `static ErrCode hub_totp_take_recovery(Hub *hub, uint64_t user_id, const char code[RESET_CODE_...` — A wrong recovery code counts against the same window as a wrong code.
- `static ErrCode hub_totp_issue_recovery(Hub *hub, uint64_t user_id, Packet *out) {` — Eight fresh recovery codes: shown once, stored only as hashes.
- `hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);` — PROTO_FEATURE_TOTP is clear.
- `hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);` — Disable first.
- `static void hub_send_totp_challenge(HubConn *conn, bool is_retry) {` — Sign-in challenge
- `static ErrCode hub_finish_change_password(Hub *hub, HubConn *conn, const HubJob *job) {` — Password change and account deletion
- `hub_close_user_conns(hub, index, conn);` — Every other device signs in again.
- `hub_send_to_user(hub, index, &gone);` — Every device: stop reconnecting.
- `hub_note_failed_login(hub, job->user_id);` — Even if the conn left.
- `static Packet hub_key_backup_packet(bool has_backup, int64_t updated_at_ms, ByteSlice blob) {` — Key backups
- `memcpy(blob, p->data.key_backup.blob.ptr, len);` — Decoder capped it at 1024.
