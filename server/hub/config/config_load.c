#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hub/config/config.h"
#include "hub/config/config_internal.h"
#include "platform/plat_fs.h"
#include "platform/plat_net.h"

bool server_config_flag_is_switch(const char *flag) {
    return flag != NULL && strcmp(flag, "--local") == 0;
}

ErrCode server_config_apply_flag(const char *flag, const char *value, ServerConfig *config, bool *out_is_known) {
    *out_is_known = false;
    for (size_t i = 0; i < SET_COUNT; i++) {
        const Setting *s = &CONFIG_SETTINGS[i];
        if (strcmp(flag, s->flag) == 0 || (s->alias != NULL && strcmp(flag, s->alias) == 0)) {
            *out_is_known = true;
            return config_apply_raw(s, value, config);
        }
    }
    return ERR_CONFIG;
}

ErrCode server_config_apply_env(const char *name, const char *value, ServerConfig *config, bool *out_is_known) {
    *out_is_known = false;
    for (size_t i = 0; i < SET_COUNT; i++) {
        if (strcmp(name, CONFIG_SETTINGS[i].env) == 0) {
            *out_is_known = true;
            return config_apply_raw(&CONFIG_SETTINGS[i], value, config);
        }
    }
    return ERR_CONFIG;
}

static ErrCode config_read_file(const char *path, char **out_text, size_t *out_len) {
    FILE *f = plat_fopen(path, "rb");
    if (f == NULL) {
        return ERR_IO;
    }
    ErrCode err = ERR_OK;
    char *buf = NULL;
    PlatStat st = {0};
    if (plat_fstat(fileno(f), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        (uint64_t)st.st_size > CONFIG_MAX_FILE_BYTES) {
        err = ERR_CONFIG;
        goto cleanup;
    }
    buf = malloc((size_t)st.st_size + 1u);
    if (buf == NULL) {
        err = ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    size_t len = fread(buf, 1, (size_t)st.st_size + 1u, f);
    if (len > (size_t)st.st_size || ferror(f)) {
        err = ERR_CONFIG;
        goto cleanup;
    }
    *out_text = buf;
    *out_len = len;
    buf = NULL;
cleanup:
    free(buf);
    fclose(f);
    return err;
}

static ErrCode config_load_toml(const char *path, ServerConfig *config, char error[CONFIG_MAX_ERROR_BYTES]) {
    char *text = NULL;
    size_t len = 0;
    ErrCode err = config_read_file(path, &text, &len);
    if (err != ERR_OK) {
        config_error(error, "cannot read (missing, not a file, or over 64 KiB)", "--config");
        return ERR_CONFIG;
    }
    err = server_config_apply_toml(str_make(text, len), config, error);
    free(text);
    text = NULL;
    return err;
}

static ErrCode config_load_env(ServerConfig *config, char error[CONFIG_MAX_ERROR_BYTES]) {
    for (size_t i = 0; i < SET_COUNT; i++) {
        const char *value = getenv(CONFIG_SETTINGS[i].env);
        if (value == NULL || value[0] == '\0') {
            continue;
        }
        bool is_known = false;
        if (server_config_apply_env(CONFIG_SETTINGS[i].env, value, config, &is_known) != ERR_OK) {
            config_error(error, "invalid value", CONFIG_SETTINGS[i].env);
            return ERR_CONFIG;
        }
    }
    return ERR_OK;
}

static ErrCode config_load_flags(const ServerConfigSource *source, ServerConfig *config,
                                 char error[CONFIG_MAX_ERROR_BYTES]) {
    int i = 0;
    while (i < source->argc) {
        const char *flag = source->argv[i];
        if (server_config_flag_is_switch(flag)) {
            config->is_loopback_only = true;
            i++;
            continue;
        }
        bool is_known = false;
        const char *value = (i + 1 < source->argc) ? source->argv[i + 1] : NULL;
        ErrCode err = (value != NULL) ? server_config_apply_flag(flag, value, config, &is_known) : ERR_CONFIG;
        if (err != ERR_OK) {
            config_error(error, is_known ? "invalid or missing value" : "unknown option", flag);
            return ERR_CONFIG;
        }
        i += 2;
    }
    return ERR_OK;
}

static ErrCode config_check(const ServerConfig *c, char error[CONFIG_MAX_ERROR_BYTES]) {
    bool has_cert = c->live.tls_cert_path[0] != '\0';
    bool has_key = c->live.tls_key_path[0] != '\0';
    if (has_cert != has_key) {
        config_error(error, "set both the certificate and the key, or neither", "tls");
        return ERR_CONFIG;
    }
    if (c->fed_peer_count > 0 && c->fed_label[0] == '\0') {
        config_error(error, "peers need this hub's own label too", "federation");
        return ERR_CONFIG;
    }
    return ERR_OK;
}

ErrCode server_config_load(const ServerConfigSource *source, ServerConfig *out,
                           char error[CONFIG_MAX_ERROR_BYTES]) {
    if (source == NULL || out == NULL) {
        return ERR_INVALID_ARG;
    }
    ServerConfig c;
    server_config_defaults(&c);
    ErrCode err = ERR_OK;
    if (source->toml_path != NULL) {
        err = config_load_toml(source->toml_path, &c, error);
    }
    if (err == ERR_OK) {
        err = config_load_env(&c, error);
    }
    if (err == ERR_OK) {
        err = config_load_flags(source, &c, error);
    }
    if (err == ERR_OK) {
        err = config_check(&c, error);
    }
    if (err == ERR_OK) {
        *out = c;
    }
    return err;
}

void server_config_to_hub(const ServerConfig *config, HubConfig *out) {
    HubConfig h = {0};
    h.port = config->port;
    h.is_loopback_only = config->is_loopback_only;
    h.bind_host = (config->bind_host[0] != '\0') ? config->bind_host : NULL;
    h.has_admin_listener = config->has_admin_listener;
    h.admin_host = (config->admin_host[0] != '\0') ? config->admin_host : NULL;
    h.admin_port = config->admin_port;
    h.has_webhook_listener = config->has_webhook_listener;
    h.webhook_host = (config->webhook_host[0] != '\0') ? config->webhook_host : NULL;
    h.webhook_port = config->webhook_port;
    h.webhook_public_url = (config->webhook_public_url[0] != '\0') ? config->webhook_public_url : NULL;
    h.workspace_name = config->workspace_name;
    h.live = config->live;
    h.db_path = config->db_path;
    h.blob_dir = config->blob_dir;
    h.seg_dir = config->seg_dir;
    h.max_segment_bytes = config->max_segment_bytes;
    h.user_byte_quota = config->user_byte_quota;
    memcpy(h.fed_label, config->fed_label, sizeof(h.fed_label));
    memcpy(h.fed_peers, config->fed_peers, sizeof(h.fed_peers));
    h.fed_peer_count = config->fed_peer_count;
    h.compliance_flags = config->compliance_flags;
    h.export_dir = (config->export_dir[0] != '\0') ? config->export_dir : NULL;
    h.sso = config->sso;
    h.saml_host = (config->saml_host[0] != '\0') ? config->saml_host : NULL;
    h.saml_port = config->saml_port;
    h.has_scim_token = config->has_scim_token;
    memcpy(h.scim_token_hash, config->scim_token_hash, sizeof(h.scim_token_hash));
    *out = h;
}

ErrCode server_config_reload(void *ctx, HubLiveSettings *out) {
    const ServerConfigSource *source = ctx;
    char error[CONFIG_MAX_ERROR_BYTES] = {0};
    ServerConfig *c = calloc(1, sizeof(*c));
    if (c == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = server_config_load(source, c, error);
    if (err == ERR_OK) {
        *out = c->live;
        log_set_level(c->log_level);
        log_set_format(c->log_format);
        LOG_INFO("configuration reloaded (registration %s)",
                 server_config_registration_name(c->live.registration));
    } else {
        LOG_WARN("configuration reload rejected, keeping the current settings: %s", error);
    }
    free(c);
    c = NULL;
    return err;
}

bool server_config_parse_duration_ms(StrSlice text, uint64_t *out_ms) {
    if (str_equals(text, str_from_cstr("never"))) {
        *out_ms = 0;
        return true;
    }
    if (text.len < 2) {
        return false;
    }
    uint64_t unit_ms = 0;
    switch (text.ptr[text.len - 1]) {
    case 'm': unit_ms = 60ull * 1000ull; break;
    case 'h': unit_ms = 3600ull * 1000ull; break;
    case 'd': unit_ms = 86400ull * 1000ull; break;
    default: return false;
    }
    uint64_t count = 0;
    if (!config_parse_uint(str_make(text.ptr, text.len - 1), &count) || count == 0 ||
        count > PROTO_MAX_INVITE_TTL_MS / unit_ms) {
        return false;
    }
    *out_ms = count * unit_ms;
    return true;
}

bool server_config_parse_max_uses(StrSlice text, uint32_t *out_uses) {
    if (str_equals(text, str_from_cstr("unlimited"))) {
        *out_uses = 0;
        return true;
    }
    uint64_t n = 0;
    if (!config_parse_uint(text, &n) || n == 0 || n > PROTO_MAX_INVITE_USES) {
        return false;
    }
    *out_uses = (uint32_t)n;
    return true;
}

void server_config_print_help(void *out_file) {
    FILE *out = out_file;
    fprintf(out, "Settings (flag | environment | TOML [section] key):\n");
    for (size_t i = 0; i < SET_COUNT; i++) {
        const Setting *s = &CONFIG_SETTINGS[i];
        fprintf(out, "  %-20s %-24s [%s] %s\n      %s\n", s->flag, s->env, s->section, s->key, s->help);
    }
    fprintf(out, "  %-20s %-24s %s\n      %s\n", "--local", "-", "-", "Listen on loopback only");
}
