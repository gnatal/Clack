#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "core/str.h"
#include "hub/config/config.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static bool fuzz_is_terminated(const char *text, size_t cap) {
    return memchr(text, '\0', cap) != NULL;
}

static bool fuzz_live_is_sane(const HubLiveSettings *live) {
    if (live->handle_suffix_count > HUB_MAX_HANDLE_SUFFIXES ||
        live->profile_field_count > PROFILE_MAX_CUSTOM_FIELDS) {
        return false;
    }
    for (uint32_t i = 0; i < live->handle_suffix_count; i++) {
        if (!fuzz_is_terminated(live->handle_suffixes[i], sizeof(live->handle_suffixes[i]))) {
            return false;
        }
    }
    for (uint32_t i = 0; i < live->profile_field_count; i++) {
        if (!fuzz_is_terminated(live->profile_fields[i], sizeof(live->profile_fields[i]))) {
            return false;
        }
    }
    return fuzz_is_terminated(live->tls_cert_path, sizeof(live->tls_cert_path)) &&
           fuzz_is_terminated(live->tls_key_path, sizeof(live->tls_key_path));
}

static bool fuzz_config_is_sane(const ServerConfig *c) {
    if (c->fed_peer_count > HUB_MAX_FED_PEERS || c->sso.allowed_domain_count > HUB_MAX_SSO_DOMAINS) {
        return false;
    }
    for (uint32_t i = 0; i < c->fed_peer_count; i++) {
        if (c->fed_peers[i].extra_channel_count > HUB_MAX_FED_CHANNELS - 1u ||
            !fuzz_is_terminated(c->fed_peers[i].host, sizeof(c->fed_peers[i].host))) {
            return false;
        }
    }
    return fuzz_live_is_sane(&c->live) && fuzz_is_terminated(c->bind_host, sizeof(c->bind_host)) &&
           fuzz_is_terminated(c->admin_host, sizeof(c->admin_host)) &&
           fuzz_is_terminated(c->db_path, sizeof(c->db_path)) &&
           fuzz_is_terminated(c->blob_dir, sizeof(c->blob_dir)) &&
           fuzz_is_terminated(c->seg_dir, sizeof(c->seg_dir)) &&
           fuzz_is_terminated(c->workspace_name, sizeof(c->workspace_name)) &&
           fuzz_is_terminated(c->export_dir, sizeof(c->export_dir)) &&
           fuzz_is_terminated(c->sso.jwks_path, sizeof(c->sso.jwks_path)) &&
           fuzz_is_terminated(c->sso.saml.idp_url, sizeof(c->sso.saml.idp_url)) &&
           fuzz_is_terminated(c->sso.saml.certificate_path, sizeof(c->sso.saml.certificate_path)) &&
           fuzz_is_terminated(c->sso.saml.public_url, sizeof(c->sso.saml.public_url)) &&
           fuzz_is_terminated(c->saml_host, sizeof(c->saml_host));
}

static void fuzz_value_parsers(StrSlice input) {
    uint64_t ms = 0;
    uint32_t uses = 0;
    (void)server_config_parse_duration_ms(input, &ms);
    (void)server_config_parse_max_uses(input, &uses);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    StrSlice input = str_make((const char *)data, size);
    static ServerConfig config;
    static HubConfig hub;
    char error[CONFIG_MAX_ERROR_BYTES];
    memset(error, 'x', sizeof(error));
    server_config_defaults(&config);
    ErrCode err = server_config_apply_toml(input, &config, error);
    if (err == ERR_CONFIG && !fuzz_is_terminated(error, sizeof(error))) {
        __builtin_trap();
    }
    if (!fuzz_config_is_sane(&config)) {
        __builtin_trap();
    }
    server_config_to_hub(&config, &hub);
    fuzz_value_parsers(input);
    return 0;
}
