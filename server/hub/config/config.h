#ifndef CLACK_SERVER_CONFIG_H
#define CLACK_SERVER_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/log.h"
#include "core/str.h"
#include "hub/hub.h"

#define CONFIG_MAX_FILE_BYTES   (64u * 1024u)
#define CONFIG_MAX_LINE_BYTES   1024u
#define CONFIG_MAX_HOST_BYTES   255u
#define CONFIG_MAX_ERROR_BYTES  256u

#define CONFIG_DEFAULT_PORT       7200u
#define CONFIG_DEFAULT_ADMIN_PORT 9200u
#define CONFIG_DEFAULT_WEBHOOK_PORT 9300u
#define CONFIG_DEFAULT_SAML_PORT  9400u
#define CONFIG_DEFAULT_DB_PATH    "clack-server.db"
#define CONFIG_DEFAULT_BLOB_DIR   "clack-server-blobs"
#define CONFIG_DEFAULT_SEG_DIR    "clack-server-segments"

typedef struct {
    char bind_host[CONFIG_MAX_HOST_BYTES + 1];
    uint16_t port;
    bool is_loopback_only;
    bool has_admin_listener;
    char admin_host[CONFIG_MAX_HOST_BYTES + 1];
    uint16_t admin_port;
    bool has_webhook_listener;
    char webhook_host[CONFIG_MAX_HOST_BYTES + 1];
    uint16_t webhook_port;
    char webhook_public_url[HUB_MAX_PUBLIC_URL_BYTES + 1];
    char db_path[HUB_MAX_PATH_BYTES];
    char blob_dir[HUB_MAX_PATH_BYTES];
    char seg_dir[HUB_MAX_PATH_BYTES];
    uint64_t max_segment_bytes;
    uint64_t user_byte_quota;
    char workspace_name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];
    LogLevel log_level;
    LogFormat log_format;
    HubLiveSettings live;
    char fed_label[PROTO_MAX_PEER_LABEL_BYTES + 1];
    HubFedPeer fed_peers[HUB_MAX_FED_PEERS];
    uint32_t fed_peer_count;
    uint8_t compliance_flags;
    char export_dir[HUB_MAX_PATH_BYTES];
    HubSsoConfig sso;
    char saml_host[CONFIG_MAX_HOST_BYTES + 1];
    uint16_t saml_port;
    bool has_scim_token;
    uint8_t scim_token_hash[AUTH_SECRET_HASH_BYTES];
} ServerConfig;

typedef struct {
    int argc;
    char **argv;
    const char *toml_path;
} ServerConfigSource;

void server_config_defaults(ServerConfig *out);

ErrCode server_config_load(const ServerConfigSource *source, ServerConfig *out,
                           char error[CONFIG_MAX_ERROR_BYTES]);

ErrCode server_config_apply_toml(StrSlice text, ServerConfig *config, char error[CONFIG_MAX_ERROR_BYTES]);

ErrCode server_config_apply_flag(const char *flag, const char *value, ServerConfig *config, bool *out_is_known);
ErrCode server_config_apply_env(const char *name, const char *value, ServerConfig *config, bool *out_is_known);
bool server_config_flag_is_switch(const char *flag);

void server_config_to_hub(const ServerConfig *config, HubConfig *out);

ErrCode server_config_reload(void *ctx, HubLiveSettings *out);

bool server_config_parse_duration_ms(StrSlice text, uint64_t *out_ms);
bool server_config_parse_max_uses(StrSlice text, uint32_t *out_uses);
const char *server_config_registration_name(ProtoRegistration mode);
void server_config_print_help(void *out_file);

#endif
