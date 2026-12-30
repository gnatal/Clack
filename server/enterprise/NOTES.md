# `server/enterprise/` Notes

Roles, admin operations, moderation, SCIM, SSO, federation, audit log and admin exports.

## `admin_api.h`
- `ErrCode hub_load_admin_state(Hub *hub);` — --- Roles and administration (hub_rbac.c, Part 21) --- Startup: roles, bans, quotas, posting policies, managers, retention rules, barriers and the emoji policy; makes sure the workspace has an owner.
- `ProtoRole hub_user_effective_role(const HubUser *user);` — The role the hub acts on (guest kinds map to the guest roles).
- `bool hub_may_manage_channel(const Hub *hub, int32_t user_index, int32_t channel_index, bool i...` — Rename / visibility / archive (and delete when is_delete) rights over a named channel: its creator, a manager (not delete) or a workspace admin.
- `void hub_note_new_account(Hub *hub, int32_t user_index);` — A new local account: the first one on a hub without an owner becomes it.
- `void hub_audit(Hub *hub, uint64_t actor_id, AuditAction action, AuditTarget target_kind, uint...` — Appends to the audit log; a failure is logged, never fatal.
- `void hub_fill_policy(Hub *hub, Packet *workspace_info);` — The signed compliance policy for WORKSPACE_INFO (hub_rbac.c).
- `ErrCode hub_export_run(Hub *hub, uint64_t user_id, char *out_name, size_t name_cap, uint64_t...` — --- Export (hub_export.c, Part 21) --- Writes a Slack-compatible ZIP of the workspace (user_id 0) or of one person's data into the export directory; *out_name is the file name.
- `ErrCode hub_sso_init(Hub *hub);` — --- Single sign-on (hub_sso.c, Part 21) ---
- `ErrCode hub_sso_start(Hub *hub, HubConn *conn, const Packet *packet);` — AUTH with method SSO: verifies the ID token and signs the account in.
- `ErrCode hub_provision_external_account(Hub *hub, StrSlice name, StrSlice subject, AuditAction...` — A password-less account bound to an identity-provider subject (OIDC "sub" or a SCIM externalId), joined to #general and audited as `action`.
- `bool hub_scim_is_request(const HubAdminConn *c);` — Part 21 (hub_scim.c): SCIM 2.0 on the admin listener.

## `admin_state.h`
- `#define HUB_ADMIN_PAGE             100u` — Rows per admin listing page.
- `#define HUB_SSO_REPLAY_SLOTS       256u` — Recently used ID token nonces.
- `typedef struct {` — What the hub announces about a user (PACKET_PROFILE). Validated text only.
- `typedef struct {` — Part 15: a named set of users (@group mentions). Only its creator edits it.
- `typedef struct {` — Part 15: one pairing in flight between two connections of one account.
- `typedef struct {` — Part 16 / Part 20: the state of one federation peer's link.
- `typedef struct HubSso HubSso;` — Part 21: single sign-on state (hub_sso.c).
- `int64_t scim_denied_audit_ms;` — Wall clock of the last audited bad SCIM token.
- `int64_t policy_issued_at_ms;` — When the signed compliance policy was made.
- `HubSso *sso;` — NULL when SSO is off (hub_sso.c).
- `HubSaml *saml;` — NULL unless `protocol = "saml"` (hub_saml.c).
- `HubHttpListener saml_http;` — A port of its own, so the public proxy can never reach `/metrics` or SCIM.
- `typedef struct {` — What a spent invite grants: nothing special (kind NONE: #general), or guest access to these channels.

## `audit_log.c`
- `static const char META_AUDIT_HEAD[] = "audit_head";` — u64 BE id || 32-byte hash.
- `static StrSlice audit_clean_detail(StrSlice detail) {` — Detail text is operator-facing: valid UTF-8, one line, bounded.
- `err = audit_store_head(db, row.id, row.hash);` — A crash between the two writes leaves the anchor one entry behind, which audit_verify accepts (it is never ahead of the table).
- `break;` — No more rows (or the first one did not link).
- `walk.first_bad_id = walk.head_id;` — The anchor names an entry that is no longer there: the log was cut.
- `static void audit_write_json_string(FILE *out, StrSlice s) {` — JSON Lines
- `cursor += ctx.count - before;` — Ids are dense (1, 2, 3, ...).

## `audit_log.h`
- `typedef enum {` — Part 21: the append-only, tamper-evident audit log (table audit_logs).
- `typedef enum {` — Each entry's hash is SHA-256 over a domain tag, the previous entry's hash (32 zero bytes for the first) and every field of the entry in a fixed big-endian layout (see audit_compute_hash). Changing, inserting or removing any entry breaks every later hash. The newest (id, hash) is also anchored in hub_meta, so cutting entries off the end is detected too. SQLite triggers refuse UPDATE and DELETE on the table; the chain is what catches someone who edits the file directly.
- `typedef enum {` — Details are short operator-readable text (never secrets: no codes, tokens or message content). Exported as JSON Lines for SIEM ingestion.
- `AUDIT_OWNER_BOOTSTRAP = 1,` — The hub made its first account the owner.
- `AUDIT_ROLE_CHANGED,` — detail: "member->admin".
- `AUDIT_AUTHZ_DENIED,` — detail: the operation that was refused.
- `uint64_t actor_id;` — 0 = the operator (CLI), SCIM or the hub itself.
- `StrSlice detail;` — Cut to SDB_MAX_AUDIT_DETAIL_BYTES at a UTF-8 boundary.
- `uint64_t first_bad_id;` — 0 when the chain is intact.
- `uint64_t head_id;` — The anchored newest id (0 = none yet).
- `ErrCode audit_append(ServerDb *db, int64_t now_ms, const AuditEntry *entry, uint64_t *out_id);` — Appends one entry; *out_id (optional) receives its id.
- `void audit_compute_hash(const uint8_t prev_hash[SDB_AUDIT_HASH_BYTES], const SdbAuditRow *row,` — The chain hash of `row` given its predecessor's hash (row->prev_hash is ignored).
- `ErrCode audit_verify(ServerDb *db, AuditVerifyReport *out_report);` — Walks the whole chain. ERR_INTEGRITY (with first_bad_id) when any entry or the anchor does not match.
- `ErrCode audit_write_jsonl(ServerDb *db, FILE *out, uint64_t after_id, uint64_t *out_count);` — One JSON object per line, oldest first, after after_id.

## `db_admin.c`
- **File overview:** Roles, bans, quotas, SSO subjects, channel policies and managers, retention rules and barriers. Owns its SQL as a `SdbStmtSql` list (`SDB_TABLE_ADMIN`) that server_db.c prepares at open. Every query is a prepared statement with bound parameters; rows read back are validated like any stored input before they reach the wire.
- `ErrCode sdb_load_user_admin(ServerDb *db, SdbUserAdminVisitor visit, void *userdata) {` — Users
- `ErrCode sdb_load_channel_policies(ServerDb *db, SdbIdPairVisitor visit, void *userdata) {` — Channels and emotes
- `ErrCode sdb_load_retention(ServerDb *db, SdbIdPairVisitor visit, void *userdata) {` — Retention and blob garbage collection
- `ErrCode sdb_load_barriers(ServerDb *db, SdbIdPairVisitor visit, void *userdata) {` — Information barriers and moderation

## `db_admin.h`
- `ErrCode sdb_get_user_role(ServerDb *db, uint64_t user_id, bool *out_found, uint8_t *out_role,...` — The stored role, read fresh for every admin request; *out_is_disabled when the account is banned or deleted.
- `ErrCode sdb_set_user_banned(ServerDb *db, uint64_t user_id, int64_t banned_at_ms);` — banned_at_ms 0 lifts the ban.
- `ErrCode sdb_load_channel_policies(ServerDb *db, SdbIdPairVisitor visit, void *userdata);` — (channel_id, posting_policy) for every channel whose policy is not 0.
- `ErrCode sdb_load_channel_managers(ServerDb *db, SdbIdPairVisitor visit, void *userdata);` — (channel_id, user_id), ascending.
- `ErrCode sdb_load_retention(ServerDb *db, SdbIdPairVisitor visit, void *userdata);` — (channel_id, days); channel 0 = the workspace default.
- `ErrCode sdb_set_retention(ServerDb *db, uint64_t channel_id, uint32_t days, bool clear);` — Stores the rule; clear removes it.
- `ErrCode sdb_load_barriers(ServerDb *db, SdbIdPairVisitor visit, void *userdata);` — (group_a, group_b) with group_a < group_b.

## `db_audit.c`
- **File overview:** Audit log rows. Owns its SQL as a `SdbStmtSql` list (`SDB_TABLE_AUDIT`) that server_db.c prepares at open. Every query is a prepared statement with bound parameters; rows read back are validated like any stored input before they reach the wire.
- `(void)sdb_copy_hash(stmt, 7, row.prev_hash);` — A malformed hash still reaches the visitor: verification fails on it.

## `db_audit.h`
- `ErrCode sdb_audit_last(ServerDb *db, bool *out_found, uint64_t *out_id, uint8_t out_hash[SDB_...` — The newest row's id and hash (*out_found false on an empty log).
- `ErrCode sdb_audit_insert(ServerDb *db, const SdbAuditRow *row);` — Inserts with the explicit id row->id (the chain covers it).
- `ErrCode sdb_audit_visit_after(ServerDb *db, uint64_t after_id, uint32_t limit, SdbAuditVisito...` — Ascending ids after after_id.
- `ErrCode sdb_audit_visit_before(ServerDb *db, uint64_t before_id, uint32_t limit, SdbAuditVisi...` — Descending ids before before_id (0 = from the newest).

## `db_reports.c`
- **File overview:** Message reports. Owns its SQL as a `SdbStmtSql` list (`SDB_TABLE_REPORTS`) that server_db.c prepares at open. Every query is a prepared statement with bound parameters; rows read back are validated like any stored input before they reach the wire.
- `static int sdb_bind_report(sqlite3_stmt *stmt, const SdbReport *r, int64_t now_ms) {` — Reports
- `static void sdb_read_report(sqlite3_stmt *stmt, int first, SdbReport *out) {` — Columns 0..7 of REPORT_BRIEF, or 1..8 of REPORTS_AFTER (offset 1).

## `db_reports.h`
- `ErrCode sdb_insert_report(ServerDb *db, const SdbReport *report, int64_t now_ms, uint64_t *ou...` — ERR_ALREADY_EXISTS when this reporter already reported this message.
- `ErrCode sdb_report_brief(ServerDb *db, uint64_t report_id, bool *out_found, SdbReport *out);` — Numeric fields only.
- `ErrCode sdb_insert_warning(ServerDb *db, const SdbWarning *warning, int64_t now_ms, uint64_t ...` — Queues an offline admin warning for later bootstrap delivery (`pending_warnings`).
- `ErrCode sdb_visit_warnings(ServerDb *db, uint64_t user_id, uint64_t after_id, uint32_t limit,...` — Ascending pending warnings for one user after `after_id`.
- `ErrCode sdb_delete_warnings_up_to(ServerDb *db, uint64_t user_id, uint64_t max_id);` — Deletes warnings up to `max_id` once queued to the user's connection.

## `fed_api.h`
- `void hub_fed_init(Hub *hub);` — --- Federation (hub_fed_*.c, Part 16) ---
- `ErrCode hub_fed_prepare(Hub *hub);` — Validates the peers; creates/marks the shared channels.
- `size_t hub_fed_poll_fds(const Hub *hub, PlatPollFd *fds);` — Pending outbound connects: appended to fds like the admin listener.
- `void hub_fed_tick(Hub *hub, int64_t now_ms);` — Starts connects that are due; the soonest redial time (INT64_MAX: none).
- `ErrCode hub_fed_on_packet(Hub *hub, HubConn *conn, const Packet *packet);` — PACKET_FED on any connection (only links ever accept it).
- `ErrCode hub_fed_on_secured(Hub *hub, HubConn *conn, const LinkPeer *peer);` — The dialing side checks the peer hub's identity once the link is secure.
- `void hub_fed_on_member(Hub *hub, int32_t channel_index, int32_t user_index, bool is_member);` — Hooks from the handlers: a local member joined / left a shared channel, posted to it, or sent a Sender Key to a remote member.
- `ErrCode hub_append_remote_user(Hub *hub, uint64_t id, StrSlice name, uint64_t global_id, int3...` — Remote users load from disk with this (name "user@label").

## `fed_internal.h`
- **File overview:** Private to the hub_fed_*.c files: the helpers the link, inbound and outbound halves share. Not part of the federation API (`fed_api.h`).

## `fed_state.h`
- `HubConn *conn;` — The live link, or NULL. Borrowed from Hub.conns.
- `int dial_fd;` — A connect in progress (-1 = none).
- `int64_t next_dial_ms;` — Monotonic.
- `uint64_t tx_seq;` — Last envelope seq sent (starts at boot wall time * 1000).
- `uint64_t rx_seq;` — Last envelope seq accepted.
- `bool has_hello_in;` — Their HELLO arrived on conn.
- `bool has_hello_out;` — Ours was sent on conn.
- `int32_t channel_index;` — Primary shared channel here (-1 until prepared).
- `uint64_t crypto_id;` — Primary channel crypto_id.
- `int32_t channel_indexes[HUB_MAX_FED_CHANNELS];` — Part 20: multi-channel table (includes primary at index 0).
- `HubFedRelayEntry relay_map[HUB_FED_RELAY_MAP_CAP];` — Part 20: remote <-> local message id map for threads, edits, deletes, reactions.
- `TlsContext *tls_client_ctx;` — Non-NULL when peer->use_tls is true.
- `HubFedLink links[HUB_MAX_FED_PEERS];` — Part 16: one link per federation peer (config.fed_peers).

## `hub_admin_ops.c`
- **File overview:** Part 21 (protocol v19): the Admin Console operations that are not about users or roles. Authorization already happened (hub_rbac.c); each handler still validates its own arguments like any wire input, replies with ADMIN_RESULT (or rows + ADMIN_LIST_DONE) and writes the audit log.
- `#define HUB_MAX_QUOTA_MIB     (1024u * 1024u)` — 1 TiB.
- `static int32_t hub_admin_target_channel(const AdminRequest *req) {` — Channels
- `static int32_t hub_admin_target_channel(const AdminRequest *req) {` — A named, not deleted channel by target_id (else the refusal is sent).
- `hub_admin_fail(req, PROTO_ERR_FORBIDDEN);` — #general and federated channels stay.
- `hub_pump_directory(req->hub, conn);` — CHANNEL_DIRECTORY rows, then CHANNEL_LIST_DONE.
- `static ErrCode hub_admin_emote(const AdminRequest *req, bool is_delete) {` — Emotes
- `static void hub_retention_memory_set(Hub *hub, uint64_t channel_id, uint32_t days, bool is_cl...` — Retention and storage
- `bool is_clear = channel_id != 0 && days == 0;` — The channel follows the workspace rule again.
- `typedef struct {` — Audit log
- `bool is_valid = proto_admin_text_is_valid(row->detail, PROTO_MAX_AUDIT_DETAIL_BYTES);` — Stored text is re-checked like wire input before it is sent on.
- `typedef struct {` — Reports
- `return true;` — A row that does not validate is skipped, never sent.
- `hub_admin_fail(req, PROTO_ERR_FORBIDDEN);` — Same rule as DEACTIVATE.
- `static bool hub_group_exists(const Hub *hub, uint64_t group_id) {` — Information barriers
- `static ErrCode hub_admin_export(const AdminRequest *req) {` — Export
- `ErrCode hub_admin_run_op(const AdminRequest *req) {` — Dispatch
- `break;` — hub_rbac.c.

## `hub_export.c`
- **File overview:** Part 21: workspace export from the Admin Console, plus the operator tools (--set-role, --audit-jsonl) that work on the database directly.
- **File overview:** An export is written to "<name>.zip.part" in the export directory and renamed into place only once complete, so a half-written archive is never mistaken for a finished one. The file name is built from the scope and time only: no user-controlled text reaches the filesystem.
- `static ErrCode hub_export_file_name(uint64_t user_id, int64_t now_ms, char *out, size_t cap) {` — "clack-export-workspace-20261216-093000.zip" or "...-user-42-...".
- `static ErrCode hub_offline_set_role(ServerDb *db, uint64_t user_id, ProtoRole role) {` — Operator tools
- `static ErrCode hub_offline_user_id(ServerDb *db, const char *user_name, uint64_t *out_id) {` — Offline export (clack_export / clack_server --export): run with the hub stopped, since opening the segment log may trim a torn tail.

## `hub_fed_inbound.c`
- **File overview:** Signed envelopes from a peer applied locally: remote users (created on first sight, never allowed to collide with a local or another peer's global id), membership, E2EE messages and their edits/deletes, reactions, attachments, doc ops, key rotations and sender keys. `hub_fed_dispatch` routes an envelope by kind after the link has verified it.
- `return remote_id;` — Fall back to direct id (e.g., if locally originated).
- `static int32_t hub_fed_find_remote(const Hub *hub, uint32_t peer_index, uint64_t global_id) {` — A remote person of this peer by their global id, or -1.
- `static ErrCode hub_fed_create_remote(Hub *hub, uint32_t peer_index, StrSlice name, uint64_t g...` — Receiving: people and membership
- `crypto_random_bytes(token_hash, sizeof(token_hash));` — Never issued to anyone.
- `return ERR_MALFORMED_PACKET;` — Too long once labelled: refused, not truncated.
- `return ERR_MALFORMED_PACKET;` — A name cannot move to another identity.
- `static ErrCode hub_fed_store_e2ee(Hub *hub, uint32_t peer_index, int32_t ch, int32_t author,...` — Receiving: messages, threads, edits, deletes, reactions, docs, keys
- `return ERR_OK;` — Over quota: dropped (the link stays up).
- `return ERR_OK;` — Unknown remote user (not in our shared channels yet).
- `return ERR_OK;` — They just left: dropped quietly, as for local keys.
- `return ERR_MALFORMED_PACKET;` — HELLO comes first.
- `return ERR_MALFORMED_PACKET;` — Users never speak FED; a link speaks for one peer.

## `hub_fed_link.c`
- **File overview:** Part 16: hub-to-hub federation (shared channels, "Slack Connect").
- **File overview:** Each configured peer is another hub whose identity key our operator pinned. One side dials (the peer has a host), the other accepts on its normal port; both run the usual signed handshake, so the link is encrypted and the dialer has already checked the peer's identity. Then both send a signed FED_HELLO naming the channel they share; from there on every envelope is signed, addressed to us, and in sequence (net/fed.c).
- `#include <errno.h>` — What crosses the link: the people in the shared channel (name, the id E2EE binds, their public identity bundle), their membership, top-level posts and Sender Keys. Message bodies and keys are end-to-end ciphertext the hubs cannot read; members bind the channel's crypto_id and everyone's global id, so the same ciphertext verifies on both hubs.
- `#include <errno.h>` — A remote person gets a local row named "name@label" with no password (such a name can never sign in: it is not a valid user name).
- `void hub_fed_init(Hub *hub) {` — State
- `uint64_t start = (uint64_t)hub_wall_clock_ms() * 1000u;` — Sequence numbers start at the boot time in microseconds, so they keep increasing across restarts (the peer remembers the last one it saw).
- `hub->fed.links[i].conn = NULL;` — hub_destroy frees the connections.
- `static uint64_t hub_fed_crypto_id(const uint8_t a[32], const uint8_t b[32], StrSlice name) {` — Both hubs derive the same id from the two keys (in byte order) and the name.
- `uint32_t hub_fed_peer_by_label(const Hub *hub, StrSlice label) {` — Remote people
- `void hub_fed_send(Hub *hub, uint32_t peer_index, FedEnvelope *env) {` — Sending
- `return;` — Not linked: the peer catches up on membership at the next link-up.
- `static uint8_t wire[PROTO_MAX_FED_BYTES];` — Hub thread only.
- `static void hub_fed_on_link_up(Hub *hub, uint32_t peer_index) {` — Link up: announce all shared channels (with history scope) and every local member.
- `static uint32_t hub_fed_claimed_peer(const Hub *hub, ByteSlice wire) {` — Receiving: the link itself
- `static uint32_t hub_fed_claimed_peer(const Hub *hub, ByteSlice wire) {` — Which configured peer an envelope claims to come from (its from-key), so exactly one signature check runs per envelope.
- `ErrCode hub_fed_on_hello(Hub *hub, HubConn *conn, uint32_t peer_index, const FedEnvelope *env) {` — The first HELLO turns a fresh connection into the peer's link.
- `bool keep_existing = link->has_hello_out && !link->has_hello_in &&` — Part 20: symmetric/failover dialing tie-breaker. When both hubs dial simultaneously, the hub with the lexicographically smaller identity key keeps its outbound connection and drops the duplicate inbound one.
- `conn->auth_deadline_ms = INT64_MAX;` — A link never times out like a sign-in.
- `static int hub_fed_dial(const HubFedPeer *peer) {` — Dialing
- `static int hub_fed_dial(const HubFedPeer *peer) {` — Part 20: supports both numeric IPv4/IPv6 addresses and DNS hostnames.
- `static void hub_fed_open_link(Hub *hub, uint32_t peer_index, int fd) {` — A finished connect becomes a connection like an accepted one, but we are the client of its handshake (and sign our side of it too).
- `conn->auth_deadline_ms = now + LINK_HANDSHAKE_TIMEOUT_MS;` — Until their HELLO.
- `plat_socket_close(fd);` — Retried at next_dial_ms.

- `static ErrCode hub_fed_prepare_one_channel(Hub *hub, uint32_t peer_index, StrSlice name, bool is_primary) {` — The name is checked again here, though config_settings.c already validated it: `hub_fed_crypto_id` copies it into a fixed buffer sized for PROTO_MAX_NAME_BYTES, so the bound lives next to the copy.

## `hub_fed_outbound.c`
- **File overview:** Local events forwarded to federation peers: membership, posts, thread replies, edits, deletes, reactions, attachments, doc ops, key rotations and sender keys in shared channels. Only ciphertext and ids leave the hub; local ids are mapped to the peer's through the relay map.
- `void hub_fed_on_member(Hub *hub, int32_t channel_index, int32_t user_index, bool is_member) {` — Hooks from the handlers
- `return;` — Remote posts never bounce back to their own hub.
- `return;` — A key for a remote person of another hub is dropped.

## `hub_moderation.c`
- **File overview:** Part 21 (protocol v19): message reports, bans, posting restrictions, information barriers and retention runs.
- **File overview:** Security model: A report names a message in a channel the reporter belongs to; the hub records who wrote it from its own segment log (never from the client). The decrypted copy travels sealed to the admins' X25519 keys (crypto/report_seal.h): the hub stores it but cannot read it. A ban signs the account out everywhere, refuses its sign-ins and removes it from every channel, so the remaining members rotate their Sender Keys (member epoch bump) and the banned devices can never read what is posted afterwards. Group DMs keep their fixed member set but get the same epoch bump. A ban is reversible (reactivation); memberships are not restored, except #general. Posting policy is enforced on every way a post enters a channel: SEND_TEXT, SEND_E2EE, SEND_ATTACHMENT and scheduled messages (both when scheduled and again when delivered). Information barriers forbid DMs, group DMs, joins and invites between two user groups. Named channels shared before a barrier was set keep their members (admins remove people explicitly). Retention never runs under legal hold.
- `ErrCode hub_warn_user(Hub *hub, int32_t user_index, uint64_t channel_id, uint64_t message_id,...` — Sends MODERATION warning live to every ready (`BOOT_DONE`) connection of the user; if none is ready, persists it in `pending_warnings` for `hub_boot_warnings`.
- `void hub_boot_warnings(Hub *hub, HubConn *conn) {` — Bootstrap phase `BOOT_WARNINGS`: streams queued offline warnings after users and channels are loaded, deleting rows only after they fit in the transmit buffer.
- `typedef struct {` — Reports
- `return false;` — One record is all we asked for.
- `static ErrCode hub_message_author(Hub *hub, uint64_t channel_id, uint64_t message_id, bool *o...` — The author of a stored message, from the hub's own log.
- `p.data.admin_result.op = 0;` — 0 = the answer to REPORT_MESSAGE.
- `p.data.admin_result.error = error;` — 0 = filed.
- `hub_send_to_admins(hub, &p);` — The moderation queue updates live.
- `hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);` — Unknown and hidden look alike.
- `hub_report_reply(conn, (uint8_t)PROTO_ERR_LIMIT_REACHED, 0);` — Already reported by this person.
- `ErrCode hub_moderate_remove_message(Hub *hub, int32_t channel_index, uint64_t message_id, uin...` — Moderation actions
- `return ERR_OK;` — Already gone (retention).
- `continue;` — A DM's other side can no longer reach anyone: nothing to rotate.
- `hub_close_user_conns(hub, user_index, NULL);` — Every device, data links included.
- `hub_broadcast_about(hub, user_index, &announce);` — Shown as deactivated.
- `static bool hub_group_has(const HubUserGroup *group, uint64_t user_id) {` — Posting and barriers
- `static void hub_retention_on_record(uint64_t author_id, uint64_t bytes, void *ctx) {` — Retention
- `return ERR_FORBIDDEN;` — Legal hold: nothing may expire.

## `hub_rbac.c`
- **File overview:** Part 21 (protocol v19): roles, the signed workspace policy, and the PACKET_ADMIN entry point with the user and role operations.
- **File overview:** Security model: Every admin request re-reads the actor's role (and ban/deletion) from server_db before anything else; a stale in-memory copy can never grant more than the database says. The permission check is rbac.c's matrix. Admins can never act on an owner nor grant OWNER; the last owner can never be demoted or deactivated (the workspace always has one). Every refusal is written to the audit log (AUDIT_AUTHZ_DENIED) and answered with the same FORBIDDEN, whatever the reason. Reset codes go to the admin who asked, once (ADMIN_RESULT text); they are never logged or audited.
- `static const char META_LAST_GC[] = "last_gc";` — u64 BE at_ms || u64 BE bytes.
- `static const char META_DEFAULT_QUOTA[] = "default_quota";` — u64 BE bytes.
- `ProtoRole hub_user_effective_role(const HubUser *user) {` — Roles
- `return PROTO_ROLE_SINGLE_GUEST;` — The least privileged answer.
- `static void hub_load_user_admin_row(const SdbUserAdmin *row, void *userdata) {` — Startup
- `user->role = is_stored_role ? (ProtoRole)row->role : PROTO_ROLE_MEMBER;` — Unknown: least privilege.
- `channel->manager_ids[channel->manager_count++] = user_id;` — Rows arrive ascending.
- `hub->config.user_byte_quota = hub_be64(quota);` — Set in the Admin Console; overrides config.
- `static ErrCode hub_ensure_owner(Hub *hub) {` — A workspace always has an owner: on the first start after the upgrade (or on a new hub, with its first account) the oldest eligible account becomes it, and the audit log says so.
- `return ERR_OK;` — No accounts yet: hub_note_new_account handles the first.
- `hub_sign_policy(hub);` — Needs the identity key (hub_load_keys ran first).
- `void hub_admin_reply(const AdminRequest *req, uint8_t error, uint64_t target_id, uint64_t val...` — Replies
- `crypto_wipe(&p, sizeof(p));` — The text may be a reset code.
- `static bool hub_admin_targets_workspace(const Packet *p) {` — Authorization
- `static ErrCode hub_admin_read_role(Hub *hub, int32_t actor_index, ProtoRole *out_role) {` — The actor's role from the database (the in-memory copy is refreshed).
- `static int32_t hub_admin_target_user(const AdminRequest *req) {` — Users and roles
- `static int32_t hub_admin_target_user(const AdminRequest *req) {` — The target user, if the actor may act on them at all (sends the refusal).
- `hub_admin_deny(req);` — Nobody locks themselves (or the last owner) out.
- `static ErrCode hub_admin_dispatch(const AdminRequest *req) {` — Entry point
- `return hub_admin_run_op(req);` — hub_admin_ops.c.

## `hub_rbac.h`
- **File overview:** Shared by hub_rbac.c (authorization, users, roles) and hub_admin_ops.c (channels, emotes, retention, audit, reports, storage, barriers, export). Not part of the hub API.
- `typedef struct {` — The identity of the admin request being served. actor_role was read from server_db for this request, never taken from the client.
- `#define HUB_ADMIN_OK 0u` — ADMIN_RESULT for the request's op: error HUB_ADMIN_OK (done) or a ProtoError.
- `void hub_admin_done(const AdminRequest *req);` — Success, no payload.
- `ErrCode hub_admin_run_op(const AdminRequest *req);` — hub_admin_ops.c: every op that is not about users or roles. Returns ERR_OK after replying; another value drops the connection (storage error).

## `hub_scim.c`
- **File overview:** SCIM 2.0 (RFC 7643/7644) user provisioning on the admin listener (Part 21).
- **File overview:** GET /scim/v2/ServiceProviderConfig GET /scim/v2/Users[?filter=userName eq "x"&startIndex=1&count=50] GET /scim/v2/Users/<id> POST /scim/v2/Users {userName, externalId, active} PUT /scim/v2/Users/<id> {active} PATCH /scim/v2/Users/<id> {Operations:[{op:"replace", path:"active", value:false}]} DELETE /scim/v2/Users/<id> -> deactivated (history is kept)
- `#include <inttypes.h>` — Groups are not provisioned (Clack user groups belong to their creators).
- `#include <inttypes.h>` — Security: only "Authorization: Bearer clack-scim-<32 hex>" whose hash matches [scim] token_hash is served; the token itself is never stored or logged. The body must fit the connection's fixed request buffer and is parsed with the strict JSON reader. Responses never echo request bytes. "Deactivated" here is the same reversible ban as the Admin Console's.
- `#define SCIM_DENY_AUDIT_MS 60000` — At most one audit entry a minute for bad tokens.
- `StrSlice path;` — Without the query.
- `StrSlice query;` — After '?', may be empty.
- `StrSlice headers;` — After the request line.
- `static size_t scim_header_end(const HubAdminConn *c) {` — Request framing
- `static StrSlice scim_header(StrSlice headers, const char *name) {` — The value of header `name` ("content-length:"), trimmed; empty if absent.
- `if (!scim_parse_size(length, sizeof(c->request) - head, &body_len)) {` — A bad or too-large length is answered (413/400) by the router at once.
- `static bool scim_parse_request(const HubAdminConn *c, ScimRequest *out) {` — false: malformed (400).
- `static void scim_raw(ScimOut *o, const char *text, size_t len) {` — Output
- `static void scim_str(ScimOut *o, StrSlice s) {` — Names and display names are validated UTF-8 already; escape for JSON.
- `static int scim_hex(char ch) {` — Authorization
- `return;` — Rate-limited: a scanner cannot flood the audit log.
- `static bool scim_user_listed(const HubUser *u) {` — Users
- `static int32_t scim_user_from_path(const Hub *hub, StrSlice path) {` — "/scim/v2/Users/<id>" -> the user index, or -1.
- `static bool scim_url_decode(StrSlice in, char *out, size_t cap) {` — Percent-decodes one query value into out (NUL-terminated). false if bad.
- `static bool scim_query_value(StrSlice query, const char *key, char *out, size_t cap) {` — The value of `key` in "a=1&b=2", decoded; empty when absent.
- `static bool scim_filter_name(const char *filter, StrSlice *out_name) {` — filter=userName eq "alice": the only filter identity providers need.
- `static bool scim_filter_handle(StrSlice name, char *out, size_t cap) {` — The handle a filtered userName maps to, the same way creation derives it, so an identity provider finds "dana@corp.com" as the account "dana". False when it cannot name any account (the list is then empty).
- `static bool scim_may_change(const Hub *hub, int32_t index) {` — Owners are never deactivated by provisioning: a misconfigured identity provider must not lock everyone out of the workspace.
- `typedef struct {` — Bodies
- `static bool scim_handle_from(const char *user_name, char *out, size_t cap) {` — A Clack handle from userName ("Alice.Smith@corp.com" -> "alice.smith").
- `(void)scim_json_bool(j, 0, "active", &is_active);` — Absent: active.
- `StrSlice subject = str_from_cstr((external[0] != '\0') ? external : user_name);` — The subject binds later OIDC sign-ins: externalId, else the userName.
- `static bool scim_patch_active(const ScimJson *j, bool *out_active) {` — PATCH Operations: replace active (by path, or inside a value object).
- `scim_send_user(c, 200, "OK", &hub->users[index]);` — Other attributes are kept as they are.

## `hub_sso.c`
- **File overview:** Part 21 (protocol v19): OpenID Connect single sign-on.
- **File overview:** Flow: the client opens the provider's authorize URL in the system browser with a loopback redirect (http://127.0.0.1:<port>/callback), PKCE and a fresh nonce; it exchanges the code for an ID token at the token URL and sends AUTH { method SSO, nonce, id_token }. The hub verifies the token against the operator's JWKS file (crypto/oidc_jwt.c) and signs the account whose stored subject matches in, exactly as after a password.
- `#include <stdio.h>` — Security model: The hub makes no outbound request (no SSRF): keys come from a file, re-read when it changes on disk. The nonce binds the token to this sign-in; a nonce the hub has accepted recently is refused again (replay of a stolen token). With an e-mail domain allowlist, the token must carry a verified e-mail in one of those domains. Accounts are matched by the provider's subject only, never by name or e-mail. Unknown subjects get an account only with auto_provision on (else an operator links them through SCIM). A banned account is refused like any other sign-in path.
- `return err;` — The previous key set (if any) stays in use.
- `static bool hub_sso_nonce_seen(HubSso *sso, const char *nonce) {` — Checks
- `if (strcmp(at + 1, c->allowed_domains[i]) == 0) {` — Case as configured (IdPs lower-case).
- `(void)hub_sso_load_jwks(sso, hub->config.sso.jwks_path);` — Key rotation at the provider.
- `ErrCode hub_provision_external_account(Hub *hub, StrSlice name, StrSlice subject, AuditAction...` — Accounts
- `err = sdb_insert_user(hub->db, name, unusable, NULL, now, &id);` — No password: SSO only.
- `hub_accept_with_password(hub, conn, index);` — Multi-factor is the provider's job.
- `return err;` — A refusal is sent by hub_handle_auth.
- `if (hub_find_user_by_name(hub, p->data.auth.name) != index) {` — Session tokens are checked against the account name, so a sign-in under another name would work once and fail on the next connection.

- `static ErrCode hub_sso_verify(Hub *hub, const Packet *p, OidcClaims *out_claims) {` — With SAML the ID token is a ticket from hub_saml.c; the account rules after it are shared.

## `hub_saml.c`
- **File overview:** The hub as a SAML 2.0 service provider. To the client it looks like an OpenID Connect provider with PKCE (`/saml/login`, `/saml/token`), so the client's browser flow works unchanged. To the identity provider it is a service with an ACS address (`/saml/acs`). The SAML answer itself never reaches the client: a native app has no fixed HTTPS address to receive it, and it would not fit in AUTH.
- `typedef struct {` (`SamlLogin`) — One sign-in, moving through provider, code and ticket. Each step replaces or clears the secret of the step before, so every value works once. Kept in memory only: a restart ends sign-ins in progress.
- `static SamlLogin *saml_login_new(HubSaml *saml, int64_t now_ms) {` — Starting a sign-in needs no authentication, so the table is fixed and gives up the oldest one still at the provider. Sign-ins the provider already confirmed are never dropped.
- `static bool saml_redirect_is_loopback(const char *uri) {` — Anything but the client's own listener would make the hub an open redirector that leaks codes.
- `snprintf(fresh.request_id, sizeof(fresh.request_id), "_%s", random);` — An XML ID cannot start with a digit. It is also the RelayState, which SAML limits to 80 bytes.
- `if (!rate_bucket_take(&saml->verify_bucket, &VERIFY_RATE, link_now_ms())) {` — XML and RSA work happens on the hub thread before anyone is authenticated, so it must not be able to stall the chat.
- `saml_send_to_client(c, login, "error", "access_denied");` — The client stops waiting at once instead of after 5 minutes. The reason goes to the log only.
- `saml_login_clear(login);` in `saml_route_token` — A wrong verifier means someone else has the code: it is spent.

## `sso_internal.h`
- **File overview:** Shared by hub_sso.c and hub_saml.c only.

## `saml/`
- **File overview:** Everything that reads or writes SAML XML. libxml2 parses and canonicalizes, OpenSSL checks signatures; neither is reimplemented here. `saml_response_none.c` replaces the readers in builds without libxml2.

## `saml/saml_xml.c`
- `static bool saml_xml_is_plain(StrSlice xml) {` — Refuses `<!` and `<?` anywhere after the XML declaration. That removes DTDs and entities (XXE, entity bombs), and comments, which have split Name IDs in other SAML libraries (`admin<!---->.evil`). In well-formed XML `<` cannot appear in text or attribute values, so nothing legitimate is lost.
- `xmlCtxtReadMemory(ctx, xml.ptr, (int)xml.len, NULL, "UTF-8", options);` — The explicit encoding overrides the document's own declaration, so the parser reads the same characters that were checked.
- `xmlSetGenericErrorFunc(NULL, saml_xml_discard_error);` — libxml2 prints canonicalization errors to stderr even with `XML_PARSE_NOERROR`. The setting is per thread.
- `static int saml_c14n_is_visible(void *ctx, xmlNode *node, xmlNode *parent) {` — Attributes and namespaces are visible with their element (`parent`). Leaving out `excluded` is the enveloped-signature transform.
- `static int saml_c14n_write(void *ctx, const char *data, int len) {` — Canonical XML repeats namespace declarations, so a 64 KiB document can grow to many megabytes. The cap stops that.

## `saml/saml_signature.c`
- `bool saml_signature_verify(const xmlNode *signature, const xmlNode *signed_element, const SamlKeys *keys) {` — The digest is taken over the element passed in, never over one looked up by ID. The claims are later read from that same node, which is what defeats signature wrapping.
- `static const SamlAlgorithm SIGNATURE_METHODS[] = {` — No SHA-1 and no HMAC.
- `static bool saml_read_transforms(const xmlNode *reference, char prefixes[SAML_MAX_URI_BYTES]) {` — Exactly the two transforms SAML allows, in that order. XPath and XSLT would let the sender choose what is signed.
- `static bool saml_ecdsa_to_der(const uint8_t *sig, size_t len, uint8_t der[SAML_EC_DER_BYTES], size_t *out_len) {` — XML signatures hold the two numbers side by side; OpenSSL wants DER.
- `static int saml_no_passphrase(char *buf, int size, int is_writing, void *ctx) {` — Otherwise OpenSSL would ask on the terminal.

## `saml/saml_response.c`
- `assertions += (strcmp((const char *)n->name, "Assertion") == 0) ? 1u : 0u;` — Counted at any depth and in any namespace: a second one is only useful for wrapping attacks.
- `static const char *saml_check_signatures(const xmlNode *response, const xmlNode *assertion, const SamlKeys *keys) {` — One valid signature is enough, but a bad one next to it is still a refusal.

## `saml/saml_claims.c`
- `const char *saml_claims_check(const xmlNode *response, const xmlNode *assertion, const SamlExpect *expect,` — NULL, or the reason for the operator's log. When only the assertion is signed, the status, destination and request ID on the response are not protected, so the recipient and request ID are checked again inside the assertion.
- `static bool saml_confirmation_is_valid(const xmlNode *confirmation, const SamlExpect *expect) {` — The bearer rules of the SAML web browser profile, which also forbids `NotBefore` here.
- `static void saml_read_email(const xmlNode *assertion, const xmlNode *subject, SamlIdentity *out) {` — Lower case, because the allowed domains are.

## `saml/saml_request.c`
- `static size_t saml_deflate_stored(const char *data, size_t len, uint8_t *out) {` — The redirect binding requires DEFLATE. A stored block is valid DEFLATE without a compressor.

## `moderation_api.h`
- `ErrCode hub_handle_report_message(Hub *hub, HubConn *conn, const Packet *packet);` — --- Moderation, bans, posting, barriers, retention (hub_moderation.c, Part 21) ---
- `ErrCode hub_ban_user(Hub *hub, int32_t user_index, uint64_t by_user_id);` — Signs the account out everywhere, removes it from its channels (members then rotate Sender Keys) and refuses its sign-ins until reactivated.
- `ErrCode hub_moderate_remove_message(Hub *hub, int32_t channel_index, uint64_t message_id, uin...` — Removes a message for everyone (moderation) and tells the members.
- `bool hub_refuse_if_cannot_post(Hub *hub, HubConn *conn, int32_t channel_index, bool is_thread...` — True (and POSTING_RESTRICTED or INFO_BARRIER sent) when the user may not post.
- `bool hub_barrier_blocks_channel(const Hub *hub, int32_t channel_index, int32_t user_index);` — A barrier between `user_index` and any member of the channel.
- `ErrCode hub_run_retention(Hub *hub, RetentionReport *out_report);` — Runs retention + blob GC now (skipped under legal hold).
- `void hub_retention_tick(Hub *hub, int64_t now_wall_ms);` — Maintenance tick: an automatic run every HUB_RETENTION_INTERVAL_MS.
- `ErrCode hub_warn_user(Hub *hub, int32_t user_index, uint64_t channel_id, uint64_t message_id,...` — Delivers a MODERATION warning live or queues it for offline delivery on next sign-in.
- `void hub_boot_warnings(Hub *hub, HubConn *conn);` — Bootstrap phase `BOOT_WARNINGS`: delivers queued offline warnings once users and channels are sent.

## `moderation_state.h`
- `uint32_t retention_default_days;` — 0 = keep forever.
- `RetentionRule *retention_rules;` — Per-channel overrides, HUB_MAX_CHANNELS capacity.
- `uint64_t barriers[HUB_MAX_BARRIERS][2];` — User group id pairs, lower first.

## `rbac.c`
- `RBAC_MANAGE_APPS` — Bots, scopes, webhooks and the delivery log. Bots themselves are never targets of user administration: they cannot be given a role, a reset code or ownership.
- `return false;` — Members and guests: no admin operation at all.
- `{PROTO_ADMIN_SET_ROLE, RBAC_ASSIGN_ROLES, RBAC_ASSIGN_ROLES},` — Granting OWNER is checked by rbac_can_set_role.
- `if (!rbac_is_assignable(current) || !rbac_is_assignable(wanted) || !rbac_can_act_on(actor, cu...` — Guests become members by invitation, not by a role change.
- `return is_privileged;` — An unknown policy is as strict as the strictest.
- `static const RbacOpRule RBAC_OP_RULES[] = {` — One row per admin op: the permission it needs, and the one it needs when it targets the whole workspace (set quota, export). An op missing from the table is refused.

## `rbac.h`
- `typedef enum {` — Part 21: role-based access control as pure functions over ProtoRole, so the whole permission matrix is unit-testable without a hub. The hub reads the actor's role from its own tables (loaded from server_db) on every admin request; nothing a client sends can raise it.
- `typedef enum {` — OWNER everything, including granting and removing OWNER. ADMIN every admin operation except: touching an owner, granting OWNER, exporting the whole workspace, information barriers. MEMBER no admin operations. Channel managers (per channel) may post in restricted channels and change their channel's posting policy. _GUEST no admin operations.
- `RBAC_MANAGE_USERS = 1,` — Deactivate, reactivate, reset codes, sessions, quotas.
- `RBAC_ASSIGN_ROLES,` — MEMBER <-> ADMIN.
- `RBAC_ASSIGN_OWNER,` — Grant or remove OWNER.
- `RBAC_MANAGE_CHANNELS,` — Posting policy, managers, archive, delete, list all.
- `RBAC_MANAGE_EMOTES,` — Delete, rename, who may add.
- `RBAC_MANAGE_RETENTION,` — Rules and running the GC.
- `RBAC_MODERATE,` — The report queue.
- `RBAC_EXPORT_USER,` — One person's data.
- `const char *rbac_role_name(ProtoRole role);` — Lowercase name for audit details and logs ("owner", "admin", ...).
- `bool rbac_role_is_admin(ProtoRole role);` — ADMIN or OWNER.
- `bool rbac_op_permission(ProtoAdminOp op, bool targets_workspace, RbacPermission *out_permissi...` — The permission an admin operation needs (false for an unknown op). EXPORT and SET_QUOTA depend on their target (0 = the whole workspace).
- `bool rbac_can_act_on(ProtoRole actor, ProtoRole target_role);` — Whether `actor` may change a user whose role is `target_role` at all (deactivate, reset, revoke, quota, role). Admins never touch owners; nobody acts on a guest's role through SET_ROLE.
- `bool rbac_can_set_role(ProtoRole actor, ProtoRole current, ProtoRole wanted);` — SET_ROLE from `current` to `wanted`, by `actor`.
- `bool rbac_channel_manager_may(ProtoAdminOp op);` — Operations a channel's managers (and its creator) may run on that channel without being workspace admins: only its posting policy.
- `bool rbac_can_post(ProtoPostingPolicy policy, ProtoRole role, bool is_manager, bool is_creator,` — Posting in a channel under `policy`.
