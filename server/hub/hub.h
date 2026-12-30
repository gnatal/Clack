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
#include "hub/rate_limit.h"
#include "hub/version.h"

#define HUB_MAX_HANDLE_SUFFIXES    8u
#define HUB_MAX_HANDLE_SUFFIX_BYTES PROTO_MAX_NAME_BYTES
#define HUB_MAX_PATH_BYTES         1024u
#define HUB_DEFAULT_WORKSPACE_NAME "Clack"

#define HUB_MAX_PUBLIC_URL_BYTES   72u

#define HUB_MAX_FED_PEERS      4u
#define HUB_MAX_FED_CHANNELS   8u
#define HUB_MAX_FED_HOST_BYTES 128u

typedef struct {
    char label[PROTO_MAX_PEER_LABEL_BYTES + 1];
    char host[HUB_MAX_FED_HOST_BYTES];
    uint16_t port;
    uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES];
    char channel[PROTO_MAX_NAME_BYTES + 1];
    char extra_channels[HUB_MAX_FED_CHANNELS - 1u][PROTO_MAX_NAME_BYTES + 1];
    uint32_t extra_channel_count;
    bool use_tls;
    char tls_ca_file[256];
    uint8_t history_scope;
    int64_t history_since_ms;
} HubFedPeer;

#define HUB_MAX_SSO_DOMAINS      8u
#define HUB_MAX_SSO_DOMAIN_BYTES 63u
#define HUB_MAX_SAML_URL_BYTES   512u
#define HUB_MAX_SAML_BASE_BYTES  150u

typedef enum {
    HUB_SSO_OIDC,
    HUB_SSO_SAML,
} HubSsoProtocol;

typedef struct {
    char idp_url[HUB_MAX_SAML_URL_BYTES + 1];
    char certificate_path[HUB_MAX_PATH_BYTES];
    char public_url[HUB_MAX_SAML_BASE_BYTES + 1];
} HubSamlConfig;

typedef struct {
    bool is_enabled;
    char issuer[PROTO_MAX_SSO_URL_BYTES + 1];
    char client_id[PROTO_MAX_SSO_CLIENT_ID_BYTES + 1];
    char authorize_url[PROTO_MAX_SSO_URL_BYTES + 1];
    char token_url[PROTO_MAX_SSO_URL_BYTES + 1];
    char jwks_path[HUB_MAX_PATH_BYTES];
    char allowed_domains[HUB_MAX_SSO_DOMAINS][HUB_MAX_SSO_DOMAIN_BYTES + 1];
    uint32_t allowed_domain_count;
    bool auto_provision;
    bool disable_passwords;
    HubSsoProtocol protocol;
    HubSamlConfig saml;
} HubSsoConfig;

typedef struct {
    RateLimit user_rate;
    RateLimit register_rate;
    ProtoRegistration registration;
    bool allow_member_invites;
    char handle_suffixes[HUB_MAX_HANDLE_SUFFIXES][HUB_MAX_HANDLE_SUFFIX_BYTES + 1];
    uint32_t handle_suffix_count;
    char tls_cert_path[HUB_MAX_PATH_BYTES];
    char tls_key_path[HUB_MAX_PATH_BYTES];
    char profile_fields[PROFILE_MAX_CUSTOM_FIELDS][PROFILE_MAX_FIELD_LABEL_BYTES + 1];
    uint32_t profile_field_count;
} HubLiveSettings;

typedef ErrCode (*HubReloadFn)(void *ctx, HubLiveSettings *out);

typedef struct {
    uint16_t port;
    bool is_loopback_only;
    const char *bind_host;
    bool has_admin_listener;
    const char *admin_host;
    uint16_t admin_port;
    bool has_webhook_listener;
    const char *webhook_host;
    uint16_t webhook_port;
    const char *webhook_public_url;
    const char *workspace_name;
    HubLiveSettings live;
    HubReloadFn reload_fn;
    void *reload_ctx;
    const char *db_path;
    const char *blob_dir;
    AuthCost password_cost;
    int64_t session_ttl_ms;
    const char *seg_dir;
    uint64_t max_segment_bytes;
    uint64_t user_byte_quota;
    char fed_label[PROTO_MAX_PEER_LABEL_BYTES + 1];
    HubFedPeer fed_peers[HUB_MAX_FED_PEERS];
    uint32_t fed_peer_count;
    uint8_t compliance_flags;
    const char *export_dir;
    HubSsoConfig sso;
    const char *saml_host;
    uint16_t saml_port;
    bool has_scim_token;
    uint8_t scim_token_hash[AUTH_SECRET_HASH_BYTES];
} HubConfig;

typedef struct Hub Hub;

ErrCode hub_create(const HubConfig *config, Hub **out_hub);
uint16_t hub_port(const Hub *hub);
uint16_t hub_udp_port(const Hub *hub);
bool hub_listener_has_nodelay(const Hub *hub);
ErrCode hub_run(Hub *hub);
void hub_request_stop(Hub *hub);
void hub_request_reload(Hub *hub);
ErrCode hub_apply_live_settings(Hub *hub, const HubLiveSettings *settings);
uint16_t hub_admin_port(const Hub *hub);
uint16_t hub_webhook_port(const Hub *hub);
uint16_t hub_saml_port(const Hub *hub);
bool hub_uses_tls(const Hub *hub);
void hub_identity_fingerprint(const Hub *hub, char out[AUTH_FINGERPRINT_CHARS]);
void hub_identity_public(const Hub *hub, uint8_t out[AUTH_IDENTITY_PUBLIC_BYTES]);
bool hub_fed_is_linked(const Hub *hub, uint32_t index);
ErrCode hub_bootstrap_invite(Hub *hub, char out_code[PROTO_INVITE_CODE_CHARS + 1], bool *out_created);
void hub_destroy(Hub **hub);

ErrCode hub_issue_reset_code(const char *db_path, StrSlice user_name, char out_code[RESET_CODE_CHARS + 1]);

typedef struct {
    uint64_t id;
    uint64_t creator_id;
    int64_t created_at_ms;
    int64_t expires_at_ms;
    uint32_t max_uses;
    uint32_t uses_count;
    bool is_revoked;
    bool is_usable;
} HubInviteInfo;

typedef void (*HubInviteVisitor)(const HubInviteInfo *invite, void *userdata);

ErrCode hub_create_invite(const char *db_path, uint64_t expires_in_ms, uint32_t max_uses,
                          char out_code[PROTO_INVITE_CODE_CHARS + 1], uint64_t *out_id);
ErrCode hub_revoke_invite(const char *db_path, StrSlice code);
ErrCode hub_list_invites(const char *db_path, HubInviteVisitor visit, void *userdata);

typedef struct {
    uint64_t db_bytes;
    uint32_t segment_files;
    uint64_t segment_bytes;
    uint32_t blob_files;
    uint64_t blob_bytes;
} HubBackupReport;

ErrCode hub_backup(const char *db_path, const char *blob_dir, const char *seg_dir, const char *out_dir,
                   HubBackupReport *out_report);
ErrCode hub_verify_backup(const char *backup_dir, HubBackupReport *out_report);

ErrCode hub_set_role_offline(const char *db_path, StrSlice user_name, ProtoRole role);
ErrCode hub_audit_export(const char *db_path, FILE *out, uint64_t *out_entries);
ErrCode hub_export_offline(const char *db_path, const char *seg_dir, const char *user_name, const char *out_path,
                           uint64_t *out_messages, uint64_t *out_bytes);
ErrCode hub_export_verify_file(const char *path, uint64_t *out_messages, uint32_t *out_files);

#endif
