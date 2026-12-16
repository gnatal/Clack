#ifndef CLACK_SERVER_HUB_H
#define CLACK_SERVER_HUB_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "core/err.h"
#include "core/profile.h"
#include "core/str.h"
#include "crypto/auth.h"
#include "net/protocol.h"
#include "rate_limit.h"
#include "version.h"

// The central relay ("hub"): one thread, one poll() loop, many encrypted
// client connections. See documentation/server_architecture.md.
//
// Threading: hub_run blocks on the calling thread. hub_request_stop is the
// only function that may be called from another thread (or a signal handler).

#define HUB_MAX_HANDLE_SUFFIXES    8u
#define HUB_MAX_HANDLE_SUFFIX_BYTES PROTO_MAX_NAME_BYTES
#define HUB_MAX_PATH_BYTES         1024u
#define HUB_DEFAULT_WORKSPACE_NAME "Clack"

// Part 16 / Part 20 (v18): hub-to-hub federation. Each peer is another hub
// whose operator exchanged identity keys with ours; up to HUB_MAX_FED_CHANNELS
// channels (same name on both hubs) can be shared per peer. Remote people
// appear here as "name@label". Supports DNS hostnames, optional native TLS 1.3,
// symmetric/failover dialing, and clean history-scope handling.
#define HUB_MAX_FED_PEERS      4u
#define HUB_MAX_FED_CHANNELS   8u
#define HUB_MAX_FED_HOST_BYTES 128u

typedef struct {
    char label[PROTO_MAX_PEER_LABEL_BYTES + 1];  // Theirs: [a-z0-9-], unique per hub.
    // Numeric IPv4/IPv6 or DNS hostname to dial. Empty: they dial us.
    // Both hubs may set each other's host for symmetric/failover dialing.
    char host[HUB_MAX_FED_HOST_BYTES];
    uint16_t port;
    uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES];  // Their pinned hub key.
    char channel[PROTO_MAX_NAME_BYTES + 1];        // Primary shared channel.
    // Part 20: additional shared channels on the same peer link.
    char extra_channels[HUB_MAX_FED_CHANNELS - 1u][PROTO_MAX_NAME_BYTES + 1];
    uint32_t extra_channel_count;
    // Part 20: optional native TLS 1.3 on the federation link.
    bool use_tls;
    char tls_ca_file[256];
    // Part 20: history scope when sharing a channel that already has history.
    uint8_t history_scope;     // FedHistoryScope (0 = NEW_ONLY, 1 = SINCE).
    int64_t history_since_ms;
} HubFedPeer;

// Part 21: OpenID Connect single sign-on. The hub never fetches anything
// from the identity provider: the operator puts the provider's JWKS in a
// file (re-read on SIGHUP), so a hub cannot be made to send requests (SSRF).
// Clients do the browser flow (loopback redirect, PKCE) and send the ID token.
// SAML 2.0 providers are bridged through an OIDC broker (documentation/
// enterprise_self_hosting.md).
#define HUB_MAX_SSO_DOMAINS      8u
#define HUB_MAX_SSO_DOMAIN_BYTES 63u

typedef struct {
    bool is_enabled;
    char issuer[PROTO_MAX_SSO_URL_BYTES + 1];         // Must equal the token's "iss".
    char client_id[PROTO_MAX_SSO_CLIENT_ID_BYTES + 1]; // Must be in the token's "aud".
    char authorize_url[PROTO_MAX_SSO_URL_BYTES + 1];  // Told to clients (WORKSPACE_INFO).
    char token_url[PROTO_MAX_SSO_URL_BYTES + 1];
    char jwks_path[HUB_MAX_PATH_BYTES];
    // Only these e-mail domains may sign in (none = any verified e-mail).
    char allowed_domains[HUB_MAX_SSO_DOMAINS][HUB_MAX_SSO_DOMAIN_BYTES + 1];
    uint32_t allowed_domain_count;
    bool auto_provision;     // Unknown subjects get an account on first sign-in.
    bool disable_passwords;  // Password sign-in and registration are refused.
} HubSsoConfig;

// Settings that may change while the hub runs (SIGHUP, Part 13). Everything
// is owned (no borrowed pointers), so a reload can hand over a fresh copy.
typedef struct {
    RateLimit user_rate;          // Per-user budget for posts, channel creation, invites.
    RateLimit register_rate;      // Hub-wide new accounts; burst 0 = defaults.
    ProtoRegistration registration;
    bool allow_member_invites;    // Members may create invite links in-app.
    // New handles must end with one of these (e.g. ".acme"); none = any name.
    char handle_suffixes[HUB_MAX_HANDLE_SUFFIXES][HUB_MAX_HANDLE_SUFFIX_BYTES + 1];
    uint32_t handle_suffix_count;
    // Native TLS 1.3 (both or neither). Reloaded on SIGHUP or when the
    // files change on disk (certificate renewal).
    char tls_cert_path[HUB_MAX_PATH_BYTES];
    char tls_key_path[HUB_MAX_PATH_BYTES];
    // Part 15: admin-defined profile fields (labels, in display order).
    char profile_fields[PROFILE_MAX_CUSTOM_FIELDS][PROFILE_MAX_FIELD_LABEL_BYTES + 1];
    uint32_t profile_field_count;
} HubLiveSettings;

// Fills *out with the settings to apply; called on the hub thread after
// hub_request_reload. A non-OK return keeps the current settings.
typedef ErrCode (*HubReloadFn)(void *ctx, HubLiveSettings *out);

typedef struct {
    uint16_t port;           // 0 = let the OS choose (see hub_port).
    bool is_loopback_only;   // Bind loopback (::1 and 127.0.0.1) instead of every interface.
    // Part 13: listen address. NULL/"" = every interface, IPv6 dual-stack
    // ("::" with IPV6_V6ONLY off; falls back to 0.0.0.0 without IPv6).
    const char *bind_host;
    // Optional HTTP admin listener for GET /healthz and GET /metrics.
    bool has_admin_listener;
    const char *admin_host;  // NULL = 127.0.0.1 (keep it private).
    uint16_t admin_port;     // 0 = any free port (see hub_admin_port).
    const char *workspace_name;  // NULL = HUB_DEFAULT_WORKSPACE_NAME (validated).
    HubLiveSettings live;    // Registration policy, rate limits, TLS (see above).
    HubReloadFn reload_fn;   // NULL: SIGHUP re-applies `live` unchanged.
    void *reload_ctx;
    const char *db_path;     // ":memory:" for tests.
    const char *blob_dir;    // Attachment storage directory (created if missing).
    // Accounts (Part 5). Zero values mean the production defaults.
    AuthCost password_cost;  // Tests use AUTH_COST_MIN.
    int64_t session_ttl_ms;  // 0 = 30 days.
    // Append-only segment storage & quotas (Part 8). Zero/NULL = defaults.
    const char *seg_dir;        // NULL -> "<db>-segments" or "<blob_dir>/segments".
    uint64_t max_segment_bytes; // 0 = 16 MiB per segment file.
    uint64_t user_byte_quota;   // 0 = 100 MiB per user (messages + blobs).
    // Part 16: federation (none when fed_peer_count is 0). fed_label is our
    // own label as peers know us.
    char fed_label[PROTO_MAX_PEER_LABEL_BYTES + 1];
    HubFedPeer fed_peers[HUB_MAX_FED_PEERS];
    uint32_t fed_peer_count;
    // Part 21 (protocol v19). Compliance flags are operator-only (config, never
    // the admin console) and are signed into WORKSPACE_INFO.
    uint8_t compliance_flags;   // ProtoComplianceFlags.
    const char *export_dir;     // NULL -> "<db>-exports" (or "<blob_dir>/exports").
    HubSsoConfig sso;
    // SCIM 2.0 on the admin listener: only a BLAKE2b hash of the bearer token
    // is kept (auth_secret_hash), never the token itself.
    bool has_scim_token;
    uint8_t scim_token_hash[AUTH_SECRET_HASH_BYTES];
} HubConfig;

typedef struct Hub Hub;

// Opens the database, loads state and binds the listener.
ErrCode hub_create(const HubConfig *config, Hub **out_hub);
uint16_t hub_port(const Hub *hub);
// UDP relay & STUN-lite port (Part 6). 0 if unavailable.
uint16_t hub_udp_port(const Hub *hub);
// True when TCP_NODELAY is enabled on the hub's TCP listener socket.
bool hub_listener_has_nodelay(const Hub *hub);
// Runs until hub_request_stop. Returns ERR_OK on a clean stop.
ErrCode hub_run(Hub *hub);
// Async-signal-safe and thread-safe.
void hub_request_stop(Hub *hub);
// Async-signal-safe and thread-safe (SIGHUP): the hub thread calls the
// config's reload_fn and applies the result between two loop iterations.
void hub_request_reload(Hub *hub);
// Applies live settings now (hub thread only). On a TLS error the previous
// certificate stays in use and the error is returned.
ErrCode hub_apply_live_settings(Hub *hub, const HubLiveSettings *settings);
// Part 13: the admin listener's port (0 when it is off), whether the hub also
// speaks TLS, and its identity fingerprint (AUTH_FINGERPRINT_CHARS).
uint16_t hub_admin_port(const Hub *hub);
bool hub_uses_tls(const Hub *hub);
void hub_identity_fingerprint(const Hub *hub, char out[AUTH_FINGERPRINT_CHARS]);
// Part 16: the hub's public identity key (what federation peers pin).
void hub_identity_public(const Hub *hub, uint8_t out[AUTH_IDENTITY_PUBLIC_BYTES]);
// Part 16: true once the federation link to peer `index` is up (both hellos).
bool hub_fed_is_linked(const Hub *hub, uint32_t index);
// The first start of an invite-only hub with no accounts: creates a single-
// use, 7-day invite and returns its code once (*out_created). Later calls,
// or once accounts exist, create nothing.
ErrCode hub_bootstrap_invite(Hub *hub, char out_code[PROTO_INVITE_CODE_CHARS + 1], bool *out_created);
// Closes every connection and the database. Call after hub_run returned.
void hub_destroy(Hub **hub);

// Operator tool (clack_server --reset-code): opens the database at db_path
// (a running hub may have it open too), and gives `user_name` a fresh
// one-time password reset code valid for an hour, replacing any earlier
// one. ERR_NOT_FOUND when there is no such account.
ErrCode hub_issue_reset_code(const char *db_path, StrSlice user_name, char out_code[RESET_CODE_CHARS + 1]);

// --- Operator tools for invites (Part 13, safe while the hub runs) ---
typedef struct {
    uint64_t id;
    uint64_t creator_id;   // 0 = operator.
    int64_t created_at_ms;
    int64_t expires_at_ms; // 0 = never.
    uint32_t max_uses;     // 0 = unlimited.
    uint32_t uses_count;
    bool is_revoked;
    bool is_usable;        // Not revoked, not expired, not used up (now).
} HubInviteInfo;

typedef void (*HubInviteVisitor)(const HubInviteInfo *invite, void *userdata);

// expires_in_ms 0 = never (else <= PROTO_MAX_INVITE_TTL_MS); max_uses 0 =
// unlimited (else <= PROTO_MAX_INVITE_USES). The code is returned once and
// never stored or logged.
ErrCode hub_create_invite(const char *db_path, uint64_t expires_in_ms, uint32_t max_uses,
                          char out_code[PROTO_INVITE_CODE_CHARS + 1], uint64_t *out_id);
// `code` as typed (dashes, lower case and look-alikes are normalized).
// ERR_NOT_FOUND when no invite has that code.
ErrCode hub_revoke_invite(const char *db_path, StrSlice code);
ErrCode hub_list_invites(const char *db_path, HubInviteVisitor visit, void *userdata);

// --- Backups (Part 13, server/backup.c) ---
typedef struct {
    uint64_t db_bytes;
    uint32_t segment_files;
    uint64_t segment_bytes;
    uint32_t blob_files;
    uint64_t blob_bytes;
} HubBackupReport;

// Consistent online copy into out_dir (created; must not exist or be empty):
// SQLite online backup of the database, then the blobs (verified against
// their SHA-256 names), then the segment logs up to their current length.
// Writes MANIFEST (SHA-256 of every file) and verifies the result. Safe while
// the hub runs. seg_dir NULL = the hub's default next to the database.
ErrCode hub_backup(const char *db_path, const char *blob_dir, const char *seg_dir, const char *out_dir,
                   HubBackupReport *out_report);
// Re-checks a backup: every file against MANIFEST, plus SQLite's
// integrity_check on the database copy.
ErrCode hub_verify_backup(const char *backup_dir, HubBackupReport *out_report);

// --- Part 21 operator tools (safe while the hub runs) ---
// Sets a local account's role (MEMBER, ADMIN or OWNER); audit-logged with
// actor 0 (the operator). ERR_NOT_FOUND when there is no such account.
ErrCode hub_set_role_offline(const char *db_path, StrSlice user_name, ProtoRole role);
// Verifies the audit log's hash chain, then writes it as JSON Lines to out
// (NULL: verify only).
ErrCode hub_audit_export(const char *db_path, FILE *out, uint64_t *out_entries);
// Slack-compatible export (server/export.h) written to out_path; user_name
// NULL = the whole workspace. Run with the hub stopped (Admin Console
// exports work while it runs).
ErrCode hub_export_offline(const char *db_path, const char *seg_dir, const char *user_name, const char *out_path,
                           uint64_t *out_messages, uint64_t *out_bytes);
// Checks an export's ZIP structure and its manifest (every SHA-256).
ErrCode hub_export_verify_file(const char *path, uint64_t *out_messages, uint32_t *out_files);

#endif
