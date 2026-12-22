# `server/hub/` Notes

Event loop, connection lifecycle, packet dispatch, worker thread, rate limiter and config.

## `hub.h`
- `#define HUB_MAX_HANDLE_SUFFIXES    8u` — The central relay ("hub"): one thread, one poll() loop, many encrypted client connections. See documentation/server_architecture.md.
- `#define HUB_MAX_HANDLE_SUFFIXES    8u` — Threading: hub_run blocks on the calling thread. hub_request_stop is the only function that may be called from another thread (or a signal handler).
- `#define HUB_MAX_FED_PEERS      4u` — Part 16 / Part 20 (v18): hub-to-hub federation. Each peer is another hub whose operator exchanged identity keys with ours; up to HUB_MAX_FED_CHANNELS channels (same name on both hubs) can be shared per peer. Remote people appear here as "name@label". Supports DNS hostnames, optional native TLS 1.3, symmetric/failover dialing, and clean history-scope handling.
- `char label[PROTO_MAX_PEER_LABEL_BYTES + 1];` — Theirs: [a-z0-9-], unique per hub.
- `char host[HUB_MAX_FED_HOST_BYTES];` — Numeric IPv4/IPv6 or DNS hostname to dial. Empty: they dial us. Both hubs may set each other's host for symmetric/failover dialing.
- `uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES];` — Their pinned hub key.
- `char channel[PROTO_MAX_NAME_BYTES + 1];` — Primary shared channel.
- `char extra_channels[HUB_MAX_FED_CHANNELS - 1u][PROTO_MAX_NAME_BYTES + 1];` — Part 20: additional shared channels on the same peer link.
- `bool use_tls;` — Part 20: optional native TLS 1.3 on the federation link.
- `uint8_t history_scope;` — Part 20: history scope when sharing a channel that already has history.
- `uint8_t history_scope;` — FedHistoryScope (0 = NEW_ONLY, 1 = SINCE).
- `#define HUB_MAX_SSO_DOMAINS      8u` — Part 21: OpenID Connect single sign-on. The hub never fetches anything from the identity provider: the operator puts the provider's JWKS in a file (re-read on SIGHUP), so a hub cannot be made to send requests (SSRF). Clients do the browser flow (loopback redirect, PKCE) and send the ID token. SAML 2.0 providers are bridged through an OIDC broker (documentation/ enterprise_self_hosting.md).
- `char issuer[PROTO_MAX_SSO_URL_BYTES + 1];` — Must equal the token's "iss".
- `char client_id[PROTO_MAX_SSO_CLIENT_ID_BYTES + 1];` — Must be in the token's "aud".
- `char authorize_url[PROTO_MAX_SSO_URL_BYTES + 1];` — Told to clients (WORKSPACE_INFO).
- `char allowed_domains[HUB_MAX_SSO_DOMAINS][HUB_MAX_SSO_DOMAIN_BYTES + 1];` — Only these e-mail domains may sign in (none = any verified e-mail).
- `bool auto_provision;` — Unknown subjects get an account on first sign-in.
- `bool disable_passwords;` — Password sign-in and registration are refused.
- `typedef struct {` — Settings that may change while the hub runs (SIGHUP, Part 13). Everything is owned (no borrowed pointers), so a reload can hand over a fresh copy.
- `RateLimit user_rate;` — Per-user budget for posts, channel creation, invites.
- `RateLimit register_rate;` — Hub-wide new accounts; burst 0 = defaults.
- `bool allow_member_invites;` — Members may create invite links in-app.
- `char handle_suffixes[HUB_MAX_HANDLE_SUFFIXES][HUB_MAX_HANDLE_SUFFIX_BYTES + 1];` — New handles must end with one of these (e.g. ".acme"); none = any name.
- `char tls_cert_path[HUB_MAX_PATH_BYTES];` — Native TLS 1.3 (both or neither). Reloaded on SIGHUP or when the files change on disk (certificate renewal).
- `char profile_fields[PROFILE_MAX_CUSTOM_FIELDS][PROFILE_MAX_FIELD_LABEL_BYTES + 1];` — Part 15: admin-defined profile fields (labels, in display order).
- `typedef ErrCode (*HubReloadFn)(void *ctx, HubLiveSettings *out);` — Fills *out with the settings to apply; called on the hub thread after hub_request_reload. A non-OK return keeps the current settings.
- `uint16_t port;` — 0 = let the OS choose (see hub_port).
- `bool is_loopback_only;` — Bind loopback (::1 and 127.0.0.1) instead of every interface.
- `const char *bind_host;` — Part 13: listen address. NULL/"" = every interface, IPv6 dual-stack ("::" with IPV6_V6ONLY off; falls back to 0.0.0.0 without IPv6).
- `bool has_admin_listener;` — Optional HTTP admin listener for GET /healthz and GET /metrics.
- `const char *admin_host;` — NULL = 127.0.0.1 (keep it private).
- `uint16_t admin_port;` — 0 = any free port (see hub_admin_port).
- `const char *workspace_name;` — NULL = HUB_DEFAULT_WORKSPACE_NAME (validated).
- `HubLiveSettings live;` — Registration policy, rate limits, TLS (see above).
- `HubReloadFn reload_fn;` — NULL: SIGHUP re-applies `live` unchanged.
- `const char *db_path;` — ":memory:" for tests.
- `const char *blob_dir;` — Attachment storage directory (created if missing).
- `AuthCost password_cost;` — Accounts (Part 5). Zero values mean the production defaults.
- `AuthCost password_cost;` — Tests use AUTH_COST_MIN.
- `int64_t session_ttl_ms;` — 0 = 30 days.
- `const char *seg_dir;` — Append-only segment storage & quotas (Part 8). Zero/NULL = defaults.
- `const char *seg_dir;` — NULL -> "<db>-segments" or "<blob_dir>/segments".
- `uint64_t max_segment_bytes;` — 0 = 16 MiB per segment file.
- `uint64_t user_byte_quota;` — 0 = 100 MiB per user (messages + blobs).
- `char fed_label[PROTO_MAX_PEER_LABEL_BYTES + 1];` — Part 16: federation (none when fed_peer_count is 0). fed_label is our own label as peers know us.
- `uint8_t compliance_flags;` — Part 21 (protocol v19). Compliance flags are operator-only (config, never the admin console) and are signed into WORKSPACE_INFO.
- `uint8_t compliance_flags;` — ProtoComplianceFlags.
- `const char *export_dir;` — NULL -> "<db>-exports" (or "<blob_dir>/exports").
- `bool has_scim_token;` — SCIM 2.0 on the admin listener: only a BLAKE2b hash of the bearer token is kept (auth_secret_hash), never the token itself.
- `ErrCode hub_create(const HubConfig *config, Hub **out_hub);` — Opens the database, loads state and binds the listener.
- `uint16_t hub_udp_port(const Hub *hub);` — UDP relay & STUN-lite port (Part 6). 0 if unavailable.
- `bool hub_listener_has_nodelay(const Hub *hub);` — True when TCP_NODELAY is enabled on the hub's TCP listener socket.
- `ErrCode hub_run(Hub *hub);` — Runs until hub_request_stop. Returns ERR_OK on a clean stop.
- `void hub_request_stop(Hub *hub);` — Async-signal-safe and thread-safe.
- `void hub_request_reload(Hub *hub);` — Async-signal-safe and thread-safe (SIGHUP): the hub thread calls the config's reload_fn and applies the result between two loop iterations.
- `ErrCode hub_apply_live_settings(Hub *hub, const HubLiveSettings *settings);` — Applies live settings now (hub thread only). On a TLS error the previous certificate stays in use and the error is returned.
- `uint16_t hub_admin_port(const Hub *hub);` — Part 13: the admin listener's port (0 when it is off), whether the hub also speaks TLS, and its identity fingerprint (AUTH_FINGERPRINT_CHARS).
- `void hub_identity_public(const Hub *hub, uint8_t out[AUTH_IDENTITY_PUBLIC_BYTES]);` — Part 16: the hub's public identity key (what federation peers pin).
- `bool hub_fed_is_linked(const Hub *hub, uint32_t index);` — Part 16: true once the federation link to peer `index` is up (both hellos).
- `ErrCode hub_bootstrap_invite(Hub *hub, char out_code[PROTO_INVITE_CODE_CHARS + 1], bool *out_...` — The first start of an invite-only hub with no accounts: creates a single- use, 7-day invite and returns its code once (*out_created). Later calls, or once accounts exist, create nothing.
- `void hub_destroy(Hub **hub);` — Closes every connection and the database. Call after hub_run returned.
- `ErrCode hub_issue_reset_code(const char *db_path, StrSlice user_name, char out_code[RESET_COD...` — Operator tool (clack_server --reset-code): opens the database at db_path (a running hub may have it open too), and gives `user_name` a fresh one-time password reset code valid for an hour, replacing any earlier one. ERR_NOT_FOUND when there is no such account.
- `typedef struct {` — --- Operator tools for invites (Part 13, safe while the hub runs) ---
- `uint64_t creator_id;` — 0 = operator.
- `int64_t expires_at_ms;` — 0 = never.
- `uint32_t max_uses;` — 0 = unlimited.
- `bool is_usable;` — Not revoked, not expired, not used up (now).
- `ErrCode hub_create_invite(const char *db_path, uint64_t expires_in_ms, uint32_t max_uses,` — expires_in_ms 0 = never (else <= PROTO_MAX_INVITE_TTL_MS); max_uses 0 = unlimited (else <= PROTO_MAX_INVITE_USES). The code is returned once and never stored or logged.
- `ErrCode hub_revoke_invite(const char *db_path, StrSlice code);` — `code` as typed (dashes, lower case and look-alikes are normalized). ERR_NOT_FOUND when no invite has that code.
- `typedef struct {` — --- Backups (Part 13, server/storage/backup.c) ---
- `ErrCode hub_backup(const char *db_path, const char *blob_dir, const char *seg_dir, const char...` — Consistent online copy into out_dir (created; must not exist or be empty): SQLite online backup of the database, then the blobs (verified against their SHA-256 names), then the segment logs up to their current length. Writes MANIFEST (SHA-256 of every file) and verifies the result. Safe while the hub runs. seg_dir NULL = the hub's default next to the database.
- `ErrCode hub_verify_backup(const char *backup_dir, HubBackupReport *out_report);` — Re-checks a backup: every file against MANIFEST, plus SQLite's integrity_check on the database copy.
- `ErrCode hub_set_role_offline(const char *db_path, StrSlice user_name, ProtoRole role);` — --- Part 21 operator tools (safe while the hub runs) --- Sets a local account's role (MEMBER, ADMIN or OWNER); audit-logged with actor 0 (the operator). ERR_NOT_FOUND when there is no such account.
- `ErrCode hub_audit_export(const char *db_path, FILE *out, uint64_t *out_entries);` — Verifies the audit log's hash chain, then writes it as JSON Lines to out (NULL: verify only).
- `ErrCode hub_export_offline(const char *db_path, const char *seg_dir, const char *user_name, c...` — Slack-compatible export (server/export/export.h) written to out_path; user_name NULL = the whole workspace. Run with the hub stopped (Admin Console exports work while it runs).
- `ErrCode hub_export_verify_file(const char *path, uint64_t *out_messages, uint32_t *out_files);` — Checks an export's ZIP structure and its manifest (every SHA-256).

## `hub_bootstrap.c`
- **File overview:** Streams a newly authenticated connection's initial state (users, profiles, identities, sender keys, channels, members, pins, ...) phase by phase, only while the TX buffer has room beyond the live reserve.
- `bool hub_boot_has_room(const HubConn *conn) {` — Bootstrap (initial state after AUTH)
- `static void hub_boot_members(Hub *hub, HubConn *conn) {` — boot_i walks channels, boot_j walks users within the current channel.

## `hub_ctx.h`
- **File overview:** Defines `struct Hub` (core fields plus one embedded state struct per feature) and the core API every handler uses: lookups, membership, send/broadcast, fan-out, bootstrap and dispatch. Feature prototypes live in each folder's `*_api.h`; feature types in `*_state.h`. Not part of the public hub API (`hub.h`).
- `int listen_fd_v6;` — Part 13: ::1 next to 127.0.0.1 for --local (-1 = none).
- `HubUser *users;` — Sorted by id (ids only grow), HUB_MAX_USERS capacity.
- `HubChannel *channels;` — Sorted by id, HUB_MAX_CHANNELS capacity.
- `LinkIdentity identity;` — Accounts (Part 5).
- `LinkIdentity identity;` — SECRET: signs every hello.
- `uint8_t token_key[AUTH_TOKEN_KEY_BYTES];` — SECRET: signs session tokens.
- `SegmentLog *seglog;` — Append-only mmap segment storage & zero-copy fan-out buffer (Part 8).
- `uint8_t *fanout_buf;` — PROTO_MAX_PACKET_BYTES, allocated once at startup.
- `char workspace_name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];` — Self-hosting (Part 13).
- `TlsContext *tls_ctx;` — Non-NULL: every connection is TLS 1.3.
- `uint64_t boot_segment_records;` — messages_stored_total = now - this.
- `char seg_dir[HUB_MAX_PATH_BYTES];` — Resolved segment directory (health, backup).
- `uint8_t *scratch_blob_buf;` — PROTO_MAX_BOOKMARK_BLOB_BYTES, allocated once.
- `uint8_t *scratch_ct_buf;` — PROTO_MAX_E2EE_BYTES, allocated once.
- `bool hub_bit_get(const uint8_t *bits, uint32_t index);` — --- Bit sets ---
- `int32_t hub_find_user_by_id(const Hub *hub, uint64_t id);` — --- Lookups (return -1 when absent) ---
- `void hub_set_membership(Hub *hub, int32_t channel_index, int32_t user_index, bool is_member);` — Part 16: the one place membership bits change (keeps member_count right). Persisting the change is the caller's job.
- `int32_t hub_find_group_dm(const Hub *hub, const uint64_t *member_ids, size_t count);` — Part 16: a group DM with exactly these members (ascending), or -1.
- `ErrCode hub_append_user(Hub *hub, uint64_t id, StrSlice name, const uint8_t *token_hash,` — --- State changes shared by startup and handlers --- Appends a user/channel (ids must be larger than every existing id).
- `ErrCode hub_append_dm_channel(Hub *hub, uint64_t id, uint64_t lo, uint64_t hi, int32_t *out_i...` — Both users must exist; lo <= hi.
- `int32_t hub_find_dm(const Hub *hub, uint64_t user_a, uint64_t user_b);` — The DM between two users (any order), or -1.
- `void hub_send(HubConn *conn, const Packet *packet);` — --- Outbound helpers (hub_send.c) --- Queues a packet; a full buffer marks the connection as a slow consumer.
- `void hub_send_raw(HubConn *conn, const ProtoFrameHeader *hdr, ByteSlice encoded_payload);` — Zero-copy raw-frame send (pre-encoded payload from fanout_buf or mmap).
- `void hub_broadcast_user(Hub *hub, int32_t user_index);` — Presence change or new user: tells every authenticated connection.
- `void hub_broadcast(Hub *hub, const Packet *packet);` — Sends a packet to every authenticated chat connection.
- `bool hub_boot_has_room(const HubConn *conn);` — True while bootstrap may queue another packet without eating the live reserve.
- `void hub_pump_bootstrap(Hub *hub, HubConn *conn);` — Streams the next part of the initial state, if any, while buffer room lasts.
- `ErrCode hub_handle_packet(Hub *hub, HubConn *conn, const Packet *packet);` — Dispatches one packet from an established connection.
- `bool hub_take_token(Hub *hub, HubConn *conn, uint64_t channel_id);` — Rate limiting shared by every handler: sends RATE_LIMITED and returns false when the user's bucket is empty.
- `bool hub_quota_allows(const Hub *hub, int32_t user_index, uint64_t add_bytes);` — Overflow-safe per-user storage byte quota check (Part 8).
- `void hub_send_to_user(Hub *hub, int32_t user_index, const Packet *p);` — Sends to every authenticated chat connection of one user.
- `void hub_send_to_members(Hub *hub, int32_t channel_index, const Packet *p);` — Sends to every authenticated chat connection of the channel's members.
- `Packet hub_identity_packet(const HubUser *user);` — hub_send.c (Part 9).
- `Packet hub_user_packet(const HubUser *user);` — hub_send.c.
- `Packet hub_member_packet(const Hub *hub, int32_t channel_index, int32_t user_index);` — hub_send.c.
- `ErrCode hub_open_tcp_listener(const char *host, uint16_t port, int backlog, int *out_fd, uint...` — --- Listening sockets (hub_lifecycle.c, Part 13) --- Binds host:port ("::" = IPv6 dual-stack with IPV6_V6ONLY off; IPv4, IPv6 literals and names resolved with getaddrinfo), non-blocking, listening.

## `hub_lifecycle.c`
- **File overview:** `hub_create` / `hub_destroy`, the TCP listeners (IPv4 and IPv6) and the small public accessors in hub.h.
- `static uint16_t hub_sockaddr_port(const struct sockaddr_storage *addr) {` — Lifecycle
- `static int hub_listen_on(const struct addrinfo *ai, int backlog) {` — Binds and listens on one resolved address. Returns the fd or -1 (errno set).
- `(void)plat_setsockopt_int(fd, IPPROTO_TCP, TCP_NODELAY, 1);` — Inherit TCP_NODELAY on accepted connections right away (Part 8).
- `(void)plat_setsockopt_int(fd, IPPROTO_IPV6, IPV6_V6ONLY, 0);` — Dual-stack: "::" also accepts IPv4 (as ::ffff:a.b.c.d).
- `static ErrCode hub_open_listener(Hub *hub) {` — The chat listener. Every interface by default: "::" with IPv6 dual-stack (a host without IPv6 falls back to 0.0.0.0). --local binds 127.0.0.1 and, best effort, ::1 on the same port (a v6 loopback socket never accepts v4).
- `hub_fed_init(hub);` — Before any failure path: hub_destroy closes its fds.
- `hub->users = calloc(HUB_MAX_USERS, sizeof(HubUser));` — Fixed tables: pages are only committed as rows are actually used.
- `err = hub_ops_init(hub);` — Workspace name, TLS: fail before any I/O.
- `err = hub_fed_prepare(hub);` — Shared channels exist before anyone joins.
- `atomic_store(&hub->should_stop, true);` — Only an atomic store and write(2) / send(): async-signal-safe.
- `plat_socket_close(*fd);` — Every fd closed here is a socket.
- `hub_worker_stop(&hub->worker);` — Before anything a result could touch.

## `hub_limits.h`
- `#define HUB_MAX_USERS          16384u` — Capacity limits. Every table is allocated once at startup, so memory use is bounded and known up front.
- `#define HUB_MAX_CHANNELS       4096u` — Channels and DMs share this table (v6): one DM per pair that ever talked.
- `#define HUB_TX_BUFFER_BYTES    (256u * 1024u)` — Per-connection transmit buffer, and how it is shared between kinds of traffic. Backfill and bootstrap only use space above HUB_LIVE_RESERVE_BYTES, so live messages always have room unless the client stops reading.
- `#define HUB_RESET_CODE_TTL_MS      (60ll * 60 * 1000)` — An operator's reset code lasts an hour.
- `#define HUB_REGISTER_BURST         10u` — New accounts hub-wide (each one costs an Argon2id hash).
- `#define HUB_MAX_CALLS              128u` — Calls (Part 6).
- `#define HUB_DEFAULT_USER_BYTE_QUOTA (100ull * 1024ull * 1024ull)` — Storage quotas (Part 8): default 100 MiB per user across messages + blobs.
- `#define HUB_SENDER_KEY_BURST       512u` — Sender Keys (Part 10). A rotation sends one key per member, so these get their own (larger) bucket instead of the per-message one. The mailbox keeps the newest epochs per (channel, sender, recipient) for offline members.
- `#define HUB_ADMIN_MAX_CONNS        8u` — Admin HTTP listener (/healthz, /metrics): a handful of short-lived connections with fixed buffers and a hard deadline (no slowloris).
- `#define HUB_MAX_USER_GROUPS        256u` — Part 15 (protocol v14). User groups are hub-wide and few; device links are short-lived pairings between two connections of one account. 2FA allows HUB_TOTP_MAX_FAILURES wrong codes per window and gives a person HUB_TOTP_CHALLENGE_MS to type one after the password was accepted.
- `#define HUB_MAX_HUDDLES            32u` — Part 19 (protocol v17): Group Huddles SFU relay & per-sender rate limits.
- `#define HUB_MAX_BARRIERS           64u` — Part 21 (protocol v19): administration, moderation, retention, compliance.
- `#define HUB_RETENTION_INTERVAL_MS  (6ll * 60 * 60 * 1000)` — Automatic runs (wall clock).

## `hub_load.c`
- **File overview:** Startup: loads users, channels and members from SQLite into the in-memory tables, ensures the default channel, opens the segment log (replaying it to count per-user stored bytes) and migrates legacy SQLite message rows into segments once.
- `static void hub_load_user_row(const SdbUser *row, void *userdata) {` — --- Startup load: rows from disk are validated like network input. ---
- `if (hub_append_remote_user(hub, row->id, row->name, row->remote_global_id, &index) != ERR_OK) {` — Part 16: a federated person; the same checks as when they arrived.
- `ProtoGuestKind kind = PROTO_GUEST_SINGLE;` — Fail closed: an unknown stored kind is the most restricted guest.
- `static void hub_load_channel_extras(HubChannel *channel, const SdbChannel *row) {` — Part 16: what a named channel row adds (rows from disk are untrusted).
- `ErrCode err = hub_append_group_dm_channel(hub, row->id, out_index);` — Kept as a tombstone slot so ids stay sorted; it has no members.
- `bool is_allowed = !hub->channels[ch].is_dm || hub->channels[ch].dm_user_ids[0] == user_id ||` — A DM's members are its two users and nobody else, whatever the rows say.
- `if (!hub->users[i].is_remote) {` — Remote people keep their home hub's id.
- `err = hub_load_user_groups(hub);` — Part 15; also finds the next status expiry.
- `hub_assign_global_ids(hub);` — Part 16: needs the hub identity (above).
- `err = hub_load_admin_state(hub);` — Part 21: roles, policies; signs with the identity.
- `err = hub_sso_init(hub);` — Part 21: validates the SSO settings and loads the JWKS.
- `err = sdb_prune_sessions(hub->db, 0, hub_wall_clock_ms(), 0);` — Expired ones.

## `hub_load.h`
- **File overview:** Startup steps `hub_create` runs from hub_lifecycle.c: loading state and opening the segment log.

## `hub_loop.c`
- **File overview:** The single-threaded readiness loop (kqueue/epoll/poll through plat_pollset): accepts connections, services reads and writes, drains finished worker jobs, enforces deadlines, and removes closed connections only between dispatches.
- `static void hub_conn_destroy(Hub *hub, HubConn **conn_ptr) {` — Connections
- `link_flush(conn->link);` — Best effort: lets a final ERROR (e.g. "name taken") reach the client.
- `conn->auth_deadline_ms = now + LINK_HANDSHAKE_TIMEOUT_MS;` — The whole handshake plus AUTH must finish in this window, so idle sockets cannot hold connection slots.
- `TlsConn *tls = NULL;` — TLS 1.3 outside, the signed Clack handshake inside (Part 13).
- `link_destroy(&conn->link);` — Closes fd.
- `return;` — EAGAIN: nothing more to accept.
- `static ErrCode hub_on_secured(void *ctx, const LinkPeer *peer) {` — Part 16: only links we dialed check the peer here (see hub_fed_link.c).
- `revents |= POLLIN;` — TLS holds decrypted bytes poll() cannot see.
- `#define HUB_KEY_WAKE (UINT64_MAX - 0u)` — Pollset keys for the fds that live as long as the loop. Connection serials count up from 1, so they never reach these values, and 0 (refresh every call) is used for the short admin and fed dial lists.
- `size_t slots = HUB_MAX_CONNS + 4u + HUB_ADMIN_MAX_CONNS + 1u + HUB_MAX_FED_PEERS;` — 4 fixed fds (wake, listen, listen v6, UDP relay), the admin listener plus its connections, and the fed dial sockets.
- `static void hub_sweep_closed(Hub *hub) {` — Removes closed connections. Runs only between dispatches, so no handler ever sees a connection freed underneath it.
- `if (conn->user_index < 0 && !conn->is_auth_pending && now >= conn->auth_deadline_ms) {` — A connection whose password is on the worker is waiting on us, not stalling: the worker always answers.
- `static void hub_flush_all(Hub *hub) {` — Flushes output and streams pending bootstrap state for every connection.
- `hub_pump_directory(hub, conn);` — Part 16: CHANNEL_LIST_PUBLIC.
- `static short hub_conn_poll_events(const HubConn *conn) {` — Event loop
- `if (!conn->is_auth_pending &&` — Back-pressure: stop reading from a client whose output is backing up, so requests (e.g. SYNC floods) cannot outrun its own download speed. Nor while its AUTH is on the worker: nothing may overtake it.
- `wait = 0;` — Bootstrap can make progress right away.
- `wait = 0;` — More of a download fits in the buffer now.
- `wait = 0;` — TLS already decrypted more input.
- `static void hub_drain_worker(Hub *hub) {` — Finishes the requests the worker threads have answered.
- `for (size_t i = conn_start; i < count; i++) {` — Connections accepted below are appended after the polled range, so the fds <-> polled mapping stays valid for this iteration.
- `hub_fed_on_poll(hub, &fds[fed_start], fed_count);` — Finished connects become links.
- `size_t slots = HUB_MAX_CONNS + 4u + HUB_ADMIN_MAX_CONNS + HUB_MAX_FED_PEERS;` — +3 for the wake pipe, TCP listener, and UDP call relay; then the admin listener and its connections.

## `hub_model.h`
- `uint64_t revision;` — Starts at 1; bumped on every change.
- `uint8_t *extras_wire;` — Part 15: the extras in validated wire form (heap-owned; NULL = all defaults) and the status expiry they carry (wall clock, 0 = never).
- `uint8_t token_hash[SDB_TOKEN_HASH_BYTES];` — Pre-v5 claim only.
- `uint32_t online_count;` — Open authenticated connections.
- `uint8_t channel_bits[HUB_CHANNEL_BITS];` — Bit i: member of channels[i].
- `uint32_t failed_logins;` — Login throttling (memory only: a restart forgives, which is fine).
- `int64_t locked_until_ms;` — Monotonic clock.
- `bool is_avatar_pending;` — One avatar normalization at a time.
- `uint64_t stored_bytes;` — Storage DoS quota (Part 8): persisted message + blob bytes and in-flight upload reservations, enforced prior to disk append.
- `bool has_e2ee_key;` — Part 9: published signed E2EE identity bundle.
- `TokenBucket sender_key_bucket;` — Part 10: Sender Key relays (separate from the message bucket).
- `ProtoPresence presence;` — Part 15: aggregated presence of the user's chat connections, and account deletion (the row and name stay; nobody can sign in).
- `ProtoGuestKind guest_kind;` — Part 16: guests see only the people they share a channel with.
- `uint64_t global_id;` — Part 16: the id E2EE binds in shared channels (hub_global_user_id).
- `bool is_remote;` — Part 16: a person on a federated hub ("name@label"): no password, no connections; their messages and keys arrive through fed_peer's link.
- `ProtoRole role;` — Part 21: the stored role (MEMBER, ADMIN or OWNER; guests are told apart by guest_kind), an admin ban (reversible), the per-user quota override (0 = the hub default) and whether the account signs in via SSO.
- `bool is_dm;` — Direct messages (v6): exactly these two users (lower id first; equal for notes to self) are its members, forever. Nobody can be invited.
- `bool is_group_dm;` — Part 16 (protocol v15).
- `bool is_group_dm;` — 3..9 fixed members; no name on the wire.
- `bool is_archived;` — Read-only.
- `bool is_deleted;` — Gone: no members, never announced, name freed.
- `uint32_t member_epoch;` — Bumped whenever someone leaves or is removed.
- `uint64_t docs_rev;` — Highest document op seq (0 = none).
- `uint32_t doc_count;` — Documents (key shares' pseudo-document included).
- `bool is_shared;` — Federation: shared with fed_peer's hub; members bind crypto_id.
- `ProtoPostingPolicy posting_policy;` — Part 21: who may post, and the channel's managers (ascending ids).
- `typedef enum {` — After AUTH the hub streams the initial state in phases, a little at a time as the transmit buffer drains (a large directory never blocks the loop).
- `BOOT_USERS,` — Every user, with presence.
- `BOOT_PROFILES,` — Every profile that was ever changed (revision > 1).
- `BOOT_IDENTITIES,` — Every published signed E2EE public key bundle (Part 9).
- `BOOT_SENDER_KEYS,` — Sender Keys addressed to this user (Part 10). Before BOOT_CHANNELS so every key arrives before the client can SYNC the channel it decrypts.
- `BOOT_CHANNELS,` — Channels this user belongs to.
- `BOOT_MEMBERS,` — Members of those channels.
- `BOOT_PINS,` — Pinned messages of those channels (Part 14A).
- `BOOT_READ_CURSORS,` — Own read cursors, plus members' shared ones (Part 14A).
- `BOOT_BOOKMARKS,` — User's own encrypted Later/Reminders sync blob (Part 14B).
- `BOOT_EMOTES,` — Custom emotes (hub-wide).
- `BOOT_USER_GROUPS,` — User groups (hub-wide, Part 15).
- `BOOT_HUDDLES,` — Active channel huddles (Part 19).
- `uint64_t serial;` — Unique per connection: how worker results find it again.
- `bool is_auth_pending;` — A password is being checked on the worker. The connection is not read meanwhile (no POLLIN), so nothing can be pipelined behind the AUTH.
- `uint64_t session_id;` — The session this connection signed in with.
- `bool should_close;` — Closed at the end of the loop iteration (never mid-dispatch).
- `uint64_t boot_sender_key_row;` — BOOT_SENDER_KEYS cursor (mailbox row id).
- `uint64_t boot_after_id;` — BOOT_PINS / BOOT_READ_CURSORS cursor within boot_i's channel.
- `int64_t last_typing_ms;` — Part 14A: per-connection limits for ephemeral and cursor traffic.
- `int64_t last_typing_ms;` — Monotonic; 0 = never.
- `bool is_fed;` — Part 16: a federation link to peer fed_peer (never a user session).
- `bool is_listing_directory;` — Part 16: the public channel directory being streamed (CHANNEL_LIST_PUBLIC).
- `bool is_admin_listing;` — Part 21: the listing includes private channels.
- `ProtoPresence presence;` — Part 15: what this device asked for (ONLINE until it says otherwise), one password check at a time, and the sign-in 2FA challenge (the password was right; user_index stays -1 until the code is too).
- `uint8_t synced_bits[HUB_CHANNEL_BITS];` — Bit i: this connection finished SYNC for channels[i] and now receives live messages for it. Until then live messages are held back, so every client sees each channel's ids strictly increasing (see docs).
- `bool is_data;` — --- Data connections only (AUTH purpose = data, Part 3) ---
- `BlobWriter *upload;` — Active upload, or NULL.
- `uint64_t upload_reserved_bytes;` — Quota bytes reserved for active upload.
- `int download_fd;` — Active download (-1 = none).

## `hub_routes.c`
- **File overview:** The packet route table (one const `HubRoute` per `PacketType` value, indexed by the type byte) and the guard that decides whether a connection may send a packet. Replaces the hand-written checks and the big switch that used to sit in `hub_handle_packet`.
- **Security model:** a connection's identity is `conn->user_index`, set only by a successful AUTH. No packet carries a "from user" field, so a client can never act as someone else. Every channel operation checks membership on the server, in the handler, before touching state.
- `static ErrCode route_sign_out(Hub *hub, HubConn *conn, const Packet *packet) {` — Adapters for the four handlers that take no packet, so every route has the same `HubPacketHandler` signature.
- `static const HubRoute HUB_ROUTES[HUB_ROUTE_SLOTS] = {` — Every `PacketType` has an explicit entry; server->client types are `HUB_ROUTE_OUTBOUND` with no handler (the decoder already rejects them from clients, so those entries only document intent). A zero (`HUB_ROUTE_UNSET`) slot means "not a packet type"; test_hub_routes fails if a known type is left unset.
- `const HubRoute *hub_route_find(PacketType type) {` — Out-of-range values get a reject route, never an out-of-bounds read.
- `HubConnPhase hub_conn_phase(const HubConn *conn) {` — Precedence matters and mirrors the old checks: a federation link carries FED envelopes only; while a 2FA code is outstanding nothing but TOTP_VERIFY is allowed; nothing may follow AUTH while its password is being checked (the connection is not polled for reads then); before sign-in only AUTH is allowed, so exactly one AUTH comes first; a data connection carries blob packets only. `is_data` is only ever set together with `user_index` (hub_auth.c), so UNAUTHED never hides a data connection.
- `bool hub_route_admits(HubRouteAccess access, HubConnPhase phase) {` — `HUB_ROUTE_FED` is admitted in every phase: only a connection that never signed in may become a federation link, and hub_fed_link.c enforces that.
- `bool hub_route_within_limit(HubConn *conn, HubRouteLimit limit, int64_t now_ms) {` — The route's rate class, checked by the dispatcher before the handler runs. `HUB_ROUTE_LIMIT_SIGNAL` covers CALL_MEDIA_STATE, HUDDLE_STATE and HUDDLE_KEY: each is forwarded to other participants (HUDDLE_STATE to all of them), so without a limit one client could fill its peers' send buffers until the hub dropped them as slow consumers. The bucket is per connection and separate from the per-user chat bucket (5/s by default): speaking-indicator flips would drain that and block chat. Packets over the limit are dropped silently, as typing is: the next state update carries the full state anyway.
- `ErrCode hub_handle_packet(Hub *hub, HubConn *conn, const Packet *packet) {` — Dispatch: looks up the packet's route (hub_routes.c), lets the guard `hub_route_admits` decide from the connection's phase, checks the route's rate class, then calls the route's handler. A refused packet returns ERR_MALFORMED_PACKET, which closes the connection.
- **Rate-limit audit (server §6):** CHAT/DATA routes that spend no token, and why that is safe.
  - SYNC, BACKFILL_ALL, DOC_SYNC, INVITE_LINK_LIST: read-only and scoped to the caller. Each reply is capped by `hub_sync_budget` (or a row limit), and the loop stops reading a connection whose send buffer is below `HUB_LIVE_RESERVE_BYTES`, so a client cannot ask faster than it drains the answers. Boot sends one SYNC per channel; a token per SYNC would stall sign-in on large workspaces.
  - BLOB_GET: one download at a time per connection (`download_fd`), paced by the same send buffer. BLOB_CHUNK: only inside an upload that BLOB_PUT admitted, which spent the token and reserved quota.
  - TYPING: its own interval (`HUB_TYPING_INTERVAL_MS`).
  - CALL_ACCEPT, CALL_HANGUP, HUDDLE_LEAVE: state transitions that end or answer a call that CALL_START or HUDDLE_JOIN (both tokened) created; repeating them does nothing.
  - SIGN_OUT: closes the connection.
- **RBAC audit (server §6):** every CHAT route that reaches SQLite or the segment log first runs a membership, role or ownership check, except four that only touch the caller's own rows: SIGN_OUT (own session), INVITE_LINK_LIST (invites the caller created), CHANGE_PASSWORD and DELETE_ACCOUNT (own password hash).
- **Copy bounds:** fixed-size name/topic/password fields in `HubUser`, `HubChannel` and `HubJob` are sized from the same `PROTO_MAX_*` / `PASSWORD_MAX_BYTES` constants the protocol decoder enforces (`reader_short_text`), so handlers copy decoded slices without re-checking. Data from elsewhere is validated where it enters: SQLite rows in hub_load.c (`proto_topic_is_valid`, ...), federation names in hub_fed_inbound.c and hub_fed_link.c, config values in config_settings.c.
- `return ERR_OK;` — Already leaving; ignore anything else it sent.

## `hub_routes.h`
- `#define HUB_ROUTE_SLOTS 256u` — One slot per possible type byte.
- `typedef enum {` — `HubRouteAccess`: which connection phase may send the packet. `HUB_ROUTE_UNSET` must stay 0 so an omitted table entry is detectably unset.
- `typedef struct {` — `HubRoute`: Command-pattern entry: who may send it (`access`), which shared rate class applies before the handler (`limit`), and the handler. The per-user chat bucket stays inside handlers, because it is spent only after validation and its error names the channel; `limit` is for classes that are dropped without a reply.
- `void hub_route_init_conn(HubConn *conn, int64_t now_ms);` — Fills the per-connection route buckets. Called wherever a HubConn is created (hub_loop.c accept, hub_fed_link.c dial).

## `hub_send.c`
- **File overview:** Outbound helpers every handler uses: queue a packet, send an error, broadcast to everyone, one user or a channel's members; the shared rate-limit (`hub_take_token`) and storage-quota checks; and the user/member/identity packet builders.
- `void hub_close_conn_later(HubConn *conn, ErrCode reason) {` — Outbound helpers
- `hub_close_conn_later(conn, ERR_SLOW_CONSUMER);` — The client is not reading fast enough. Dropping it is safe: on reconnect it re-syncs every channel and misses nothing.
- `p.data.user.is_deactivated = user->is_deactivated || user->is_banned;` — Part 21: bans look alike.
- `static bool hub_conn_is_authed(const HubConn *conn) {` — Chat connections only: data connections never receive chat traffic.
- `hub_broadcast_about(hub, user_index, &p);` — Part 16: guests see only some people.
- `void hub_send_to_user(Hub *hub, int32_t user_index, const Packet *p) {` — Sends to every open connection of one user (they may have several).
- `void hub_send_to_members(Hub *hub, int32_t channel_index, const Packet *p) {` — Sends to every connection whose user belongs to the channel.
- `bool hub_take_token(Hub *hub, HubConn *conn, uint64_t channel_id) {` — Channel management
- `uint64_t quota = hub_user_quota(hub, user_index);` — Part 21: per-user override.

## `hub_state.c`
- **File overview:** The in-memory model handlers work on: bit sets, user and channel lookups (sorted by id), membership changes, and appending users, channels, DMs and group DMs.
- `bool hub_bit_get(const uint8_t *bits, uint32_t index) {` — Bit sets and lookups
- `int32_t hub_find_user_by_id(const Hub *hub, uint64_t id) {` — Both tables are sorted by id because ids only ever grow (AUTOINCREMENT).
- `int32_t hub_find_user_by_name(const Hub *hub, StrSlice name) {` — Linear scans: names are looked up only on AUTH, INVITE and CREATE, which are rate limited and rare compared to messages.
- `bool is_named = !hub->channels[i].is_dm && !hub->channels[i].is_group_dm && !hub->channels[i]...` — DMs have no name; a deleted channel's name is free again (Part 16).
- `static bool hub_group_dm_matches(const Hub *hub, int32_t channel_index, const uint64_t *membe...` — Whether the group DM's members are exactly `member_ids` (ascending).
- `ErrCode hub_append_user(Hub *hub, uint64_t id, StrSlice name, const uint8_t *token_hash,` — State tables
- `static HubChannel *hub_channel_slot(Hub *hub, uint64_t id, ErrCode *out_err) {` — The next free slot for a channel with this id (ids must keep increasing).

## `hub_worker.c`
- `bigbuf_free(job->bytes);` — The source is not needed any more.
- `job->err = auth_password_verify(job->hash, password);` — The new password is hashed only once the old one is proven.
- `crypto_wipe(job->password, sizeof(job->password));` — The password has been used: it never travels back to the hub thread.
- `plat_wake_signal(w->wake_fd);` — A full channel is already a wake-up.
- `ErrCode err = queue_create(HUB_WORKER_QUEUE, sizeof(HubJob), &w->jobs);` — Results get as much room as jobs, so a finished job always has a slot unless the hub stopped draining (then the worker waits, see above).
- `crypto_wipe(job, sizeof(*job));` — Ownership moved: scrub our copy (it may hold a password).

## `hub_worker.h`
- `#define HUB_WORKER_THREADS 2u` — Background threads for the hub's slow work (Part 5): Argon2id takes tens of milliseconds and 64 MiB by design, and decoding an avatar runs FFmpeg. Neither may stall the single-threaded poll loop.
- `#define HUB_WORKER_THREADS 2u` — A job carries everything the hub needs to finish the request once the result comes back (the hub does not keep per-job state): the connection it came from is found again by `conn_serial`, and may be gone by then.
- `#define HUB_WORKER_THREADS 2u` — Ownership: the worker owns a job after a successful submit; the hub owns a result after a successful poll and must call hub_job_release.
- `HUB_JOB_HASH_PASSWORD,` — password -> hash (new account or claim).
- `HUB_JOB_VERIFY_PASSWORD,` — (hash, password) -> err OK / AUTH_FAILED.
- `HUB_JOB_RESET_PASSWORD,` — new password -> hash (reset code already spent).
- `HUB_JOB_NORMALIZE_AVATAR,` — bytes -> renditions.
- `HUB_JOB_CHANGE_PASSWORD,` — Part 15: account actions of a signed-in user.
- `HUB_JOB_CHANGE_PASSWORD,` — (hash, old password) verified, then new password -> hash.
- `HUB_JOB_VERIFY_FOR_ACTION,` — (hash, password) -> err; `action` says what follows.
- `typedef enum {` — What a HUB_JOB_VERIFY_FOR_ACTION unlocks once the password checks out.
- `uint64_t user_id;` — 0 for a new account.
- `AuthCost cost;` — Passwords. SECRET: wiped by hub_job_release and as soon as hashed.
- `char hash[AUTH_PASSWORD_HASH_CHARS];` — VERIFY input, HASH output.
- `char new_password[PASSWORD_MAX_BYTES + 1];` — Part 15. CHANGE_PASSWORD: the new password (SECRET, wiped after hashing) and its hash (output). VERIFY_FOR_ACTION: the action and, for TOTP_DISABLE, the code to check once the password is right.
- `bool has_invite;` — New account through an invite (Part 13): only the code's hash.
- `uint8_t source_sha[ATTACH_SHA256_BYTES];` — Avatars.
- `uint8_t *bytes;` — NORMALIZE input: owned (bigbuf).
- `ErrCode err;` — Result.
- `AvatarRenditions renditions;` — NORMALIZE output: owned.
- `ErrCode hub_worker_start(int wake_fd, HubWorker **out_worker);` — wake_fd: written (one byte) whenever a result is ready.
- `void hub_worker_stop(HubWorker **worker);` — Joins the threads; pending jobs and results are released.
- `ErrCode hub_worker_submit(HubWorker *worker, HubJob *job);` — Never blocks. ERR_BUSY when the queue is full. On ERR_OK *job is zeroed.

## `rate_limit.c`
- `return;` — Clock did not advance (or went backwards): nothing to add.
- `uint64_t full_refill_ms = capacity / limit->per_second + 1u;` — Clamp elapsed time to how long a full refill takes, so the product below cannot overflow however long the bucket sat idle.
- `uint64_t added = elapsed * limit->per_second;` — per_second tokens/s == per_second milli-tokens/ms.

## `rate_limit.h`
- `typedef struct {` — Token bucket rate limiter (pure integer math, no clock reads: callers pass a monotonic "now" so tests are deterministic).
- `typedef struct {` — A bucket holds up to `burst` tokens and refills at `per_second` tokens per second. Every request costs one token; with none left it is refused. Tokens are tracked in thousandths so sub-second refills are exact.
- `uint32_t burst;` — Max tokens (>= 1).
- `uint32_t per_second;` — Refill rate (>= 1).
- `void rate_bucket_init(TokenBucket *bucket, const RateLimit *limit, int64_t now_ms);` — Starts full.
- `bool rate_bucket_take(TokenBucket *bucket, const RateLimit *limit, int64_t now_ms);` — Returns true and spends one token if one is available.

## `version.h`
- **File overview:** Reported in WORKSPACE_INFO, /healthz and --version (printable ASCII only: proto_server_version_is_valid).
