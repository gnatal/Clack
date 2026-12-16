#ifndef CLACK_SERVER_CONFIG_H
#define CLACK_SERVER_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/log.h"
#include "core/str.h"
#include "hub.h"

// clack_server configuration (Part 13).
//
// Sources, strongest first: command-line flags > CLACK_* environment
// variables > the TOML file named by --config > built-in defaults.
//
// The TOML reader accepts a strict subset: [section] headers, `key = value`
// with basic "strings", integers, true/false and one-line arrays of strings,
// and # comments. Unknown sections or keys, duplicates, wrong types,
// out-of-range numbers and invalid UTF-8 are all errors, never ignored: a
// typo in a security setting must not silently fall back to a default.
//
// No secret ever lives in this file. TLS keys are referenced by path.

#define CONFIG_MAX_FILE_BYTES   (64u * 1024u)
#define CONFIG_MAX_LINE_BYTES   1024u
#define CONFIG_MAX_HOST_BYTES   255u
#define CONFIG_MAX_ERROR_BYTES  256u

#define CONFIG_DEFAULT_PORT       7200u
#define CONFIG_DEFAULT_ADMIN_PORT 9200u
#define CONFIG_DEFAULT_DB_PATH    "clack-server.db"
#define CONFIG_DEFAULT_BLOB_DIR   "clack-server-blobs"
#define CONFIG_DEFAULT_SEG_DIR    "clack-server-segments"

// Every value is owned (fixed buffers), so a ServerConfig can be copied and
// rebuilt on reload without dangling pointers into a freed file buffer.
typedef struct {
    char bind_host[CONFIG_MAX_HOST_BYTES + 1];  // "" = every interface (dual-stack).
    uint16_t port;
    bool is_loopback_only;
    bool has_admin_listener;
    char admin_host[CONFIG_MAX_HOST_BYTES + 1];  // "" = 127.0.0.1.
    uint16_t admin_port;
    char db_path[HUB_MAX_PATH_BYTES];
    char blob_dir[HUB_MAX_PATH_BYTES];
    char seg_dir[HUB_MAX_PATH_BYTES];
    uint64_t max_segment_bytes;  // 0 = hub default.
    uint64_t user_byte_quota;    // 0 = hub default.
    char workspace_name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];
    LogLevel log_level;
    HubLiveSettings live;
    // Part 16: federation (not reloaded by SIGHUP; a restart applies it).
    char fed_label[PROTO_MAX_PEER_LABEL_BYTES + 1];
    HubFedPeer fed_peers[HUB_MAX_FED_PEERS];
    uint32_t fed_peer_count;
    // Part 21 (restart to apply). The SCIM bearer token is never stored:
    // only its hash (clack_server --scim-token prints both once).
    uint8_t compliance_flags;
    char export_dir[HUB_MAX_PATH_BYTES];
    HubSsoConfig sso;
    bool has_scim_token;
    uint8_t scim_token_hash[AUTH_SECRET_HASH_BYTES];
} ServerConfig;

// Where the configuration came from; kept so SIGHUP can rebuild it with the
// same precedence. argv must outlive the source (it is main's argv).
typedef struct {
    int argc;
    char **argv;           // Only the settings flags (subcommands removed).
    const char *toml_path; // NULL = no file.
} ServerConfigSource;

// Fills defaults: invite-only registration, port 7200, admin listener off.
void server_config_defaults(ServerConfig *out);

// Builds the configuration from all sources. On ERR_CONFIG a one-line reason
// (never a value that could be a secret) is written to `error`.
ErrCode server_config_load(const ServerConfigSource *source, ServerConfig *out,
                           char error[CONFIG_MAX_ERROR_BYTES]);

// Parses only the TOML text (tests, fuzzing): applies it over *config.
ErrCode server_config_apply_toml(StrSlice text, ServerConfig *config, char error[CONFIG_MAX_ERROR_BYTES]);

// One setting by its command-line flag (e.g. "--port") or environment
// variable name (e.g. "CLACK_PORT"). *out_is_known false when no setting has
// that name.
ErrCode server_config_apply_flag(const char *flag, const char *value, ServerConfig *config, bool *out_is_known);
ErrCode server_config_apply_env(const char *name, const char *value, ServerConfig *config, bool *out_is_known);
// Flags that take no value (e.g. "--local").
bool server_config_flag_is_switch(const char *flag);

// HubConfig view of a ServerConfig; points into *config, which must outlive
// the hub.
void server_config_to_hub(const ServerConfig *config, HubConfig *out);

// HubReloadFn: ctx is a ServerConfigSource. Errors are logged and keep the
// current settings.
ErrCode server_config_reload(void *ctx, HubLiveSettings *out);

// "24h", "7d", "30m", "never" (0) -> milliseconds, at most
// PROTO_MAX_INVITE_TTL_MS.
bool server_config_parse_duration_ms(StrSlice text, uint64_t *out_ms);
// "1".."100000" or "unlimited" (0).
bool server_config_parse_max_uses(StrSlice text, uint32_t *out_uses);
const char *server_config_registration_name(ProtoRegistration mode);
// Prints the supported settings (flag, environment, TOML key) to `out`.
void server_config_print_help(void *out_file);

#endif
