#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hub/config/config.h"
#include "hub/config/config_internal.h"
#include "platform/plat_fs.h"
#include "platform/plat_net.h"

const Setting CONFIG_SETTINGS[SET_COUNT] = {
    {SET_BIND, VALUE_STRING, "server", "bind", "CLACK_BIND", "--bind", NULL,
     "Listen address (default every interface, IPv6 dual-stack)"},
    {SET_PORT, VALUE_INTEGER, "server", "port", "CLACK_PORT", "--port", NULL, "TCP port (default 7200; 0 = any)"},
    {SET_WORKSPACE_NAME, VALUE_STRING, "workspace", "name", "CLACK_WORKSPACE_NAME", "--workspace-name", NULL,
     "Name shown in clients (default Clack)"},
    {SET_REGISTRATION, VALUE_STRING, "workspace", "registration", "CLACK_REGISTRATION", "--registration", NULL,
     "open | invite_only | closed (default invite_only)"},
    {SET_MEMBER_INVITES, VALUE_BOOL, "workspace", "member_invites", "CLACK_MEMBER_INVITES", "--member-invites",
     NULL, "Members may create invite links in-app (default false)"},
    {SET_HANDLE_SUFFIXES, VALUE_STRING_ARRAY, "workspace", "handle_suffixes", "CLACK_HANDLE_SUFFIXES",
     "--handle-suffixes", NULL, "New handles must end with one of these (comma list)"},
    {SET_PROFILE_FIELDS, VALUE_STRING_ARRAY, "workspace", "profile_fields", "CLACK_PROFILE_FIELDS",
     "--profile-fields", NULL, "Custom profile field labels, at most 8 (comma list)"},
    {SET_ADMIN_ENABLED, VALUE_BOOL, "admin", "enabled", "CLACK_ADMIN_ENABLED", "--admin-enabled", NULL,
     "Serve GET /healthz and GET /metrics (default false)"},
    {SET_ADMIN_BIND, VALUE_STRING, "admin", "bind", "CLACK_ADMIN_BIND", "--admin-bind", NULL,
     "Admin listen address (default 127.0.0.1)"},
    {SET_ADMIN_PORT, VALUE_INTEGER, "admin", "port", "CLACK_ADMIN_PORT", "--admin-port", "--metrics-port",
     "Admin port (default 9200; setting it enables the listener)"},
    {SET_TLS_CERT, VALUE_STRING, "tls", "cert", "CLACK_TLS_CERT", "--tls-cert", NULL,
     "PEM certificate chain (TLS 1.3; needs --tls-key)"},
    {SET_TLS_KEY, VALUE_STRING, "tls", "key", "CLACK_TLS_KEY", "--tls-key", NULL, "PEM private key file"},
    {SET_DB, VALUE_STRING, "storage", "db", "CLACK_DB", "--db", NULL, "Server database (default clack-server.db)"},
    {SET_BLOB_DIR, VALUE_STRING, "storage", "blob_dir", "CLACK_BLOB_DIR", "--blob-dir", NULL,
     "Attachment directory (default clack-server-blobs)"},
    {SET_SEG_DIR, VALUE_STRING, "storage", "segment_dir", "CLACK_SEGMENT_DIR", "--seg-dir", NULL,
     "Message segment directory (default clack-server-segments)"},
    {SET_MAX_SEG_BYTES, VALUE_INTEGER, "storage", "max_segment_bytes", "CLACK_MAX_SEGMENT_BYTES",
     "--max-seg-bytes", NULL, "Segment rotation size (default 16 MiB)"},
    {SET_USER_BYTE_QUOTA, VALUE_INTEGER, "limits", "user_byte_quota", "CLACK_USER_BYTE_QUOTA",
     "--user-byte-quota", NULL, "Per-user storage quota in bytes (default 100 MiB)"},
    {SET_RATE_BURST, VALUE_INTEGER, "limits", "rate_burst", "CLACK_RATE_BURST", "--rate-burst", NULL,
     "Per-user burst (default 20)"},
    {SET_RATE_PER_SEC, VALUE_INTEGER, "limits", "rate_per_sec", "CLACK_RATE_PER_SEC", "--rate-per-sec", NULL,
     "Per-user sustained rate (default 5)"},
    {SET_REGISTER_BURST, VALUE_INTEGER, "limits", "register_burst", "CLACK_REGISTER_BURST", "--register-burst",
     NULL, "Hub-wide burst of sign-ups (default 10)"},
    {SET_REGISTER_PER_SEC, VALUE_INTEGER, "limits", "register_per_sec", "CLACK_REGISTER_PER_SEC",
     "--register-per-sec", NULL, "Hub-wide sustained sign-ups per second (default 2)"},
    {SET_LOG_LEVEL, VALUE_STRING, "log", "level", "CLACK_LOG_LEVEL", "--log-level", NULL,
     "debug | info | warn | error (default info)"},
    {SET_LOG_FORMAT, VALUE_STRING, "log", "format", "CLACK_LOG_FORMAT", "--log-format", NULL,
     "text | json (default text)"},
    {SET_FED_LABEL, VALUE_STRING, "federation", "label", "CLACK_FED_LABEL", "--fed-label", NULL,
     "This hub's label as federation peers know it ([a-z0-9-], 1..15)"},
    {SET_FED_PEERS, VALUE_STRING, "federation", "peers", "CLACK_FED_PEERS", "--fed-peers", NULL,
     "label,host,port,identity-hex,chan1|chan2...[,tls]; ... (empty host: they dial us)"},
    {SET_LEGAL_HOLD, VALUE_BOOL, "compliance", "legal_hold", "CLACK_LEGAL_HOLD", "--legal-hold", NULL,
     "Legal hold / eDiscovery: nothing expires; clients show a shield badge"},
    {SET_EKM, VALUE_BOOL, "compliance", "ekm", "CLACK_EKM", "--ekm", NULL,
     "Announce Enterprise Key Management (org-held escrow key); clients show a shield badge"},
    {SET_EXPORT_DIR, VALUE_STRING, "storage", "export_dir", "CLACK_EXPORT_DIR", "--export-dir", NULL,
     "Where Admin Console exports are written (default <db>-exports)"},
    {SET_SSO_ENABLED, VALUE_BOOL, "sso", "enabled", "CLACK_SSO_ENABLED", "--sso-enabled", NULL,
     "Single sign-on with the protocol below (default false)"},
    {SET_SSO_ISSUER, VALUE_STRING, "sso", "issuer", "CLACK_SSO_ISSUER", "--sso-issuer", NULL,
     "The identity provider's issuer or SAML entity ID (must match exactly)"},
    {SET_SSO_CLIENT_ID, VALUE_STRING, "sso", "client_id", "CLACK_SSO_CLIENT_ID", "--sso-client-id", NULL,
     "This workspace's OIDC client id or SAML entity ID"},
    {SET_SSO_AUTHORIZE_URL, VALUE_STRING, "sso", "authorize_url", "CLACK_SSO_AUTHORIZE_URL", "--sso-authorize-url",
     NULL, "Authorization endpoint (https)"},
    {SET_SSO_TOKEN_URL, VALUE_STRING, "sso", "token_url", "CLACK_SSO_TOKEN_URL", "--sso-token-url", NULL,
     "Token endpoint (https)"},
    {SET_SSO_JWKS, VALUE_STRING, "sso", "jwks_file", "CLACK_SSO_JWKS_FILE", "--sso-jwks-file", NULL,
     "The provider's JWKS saved to a file (re-read when it changes)"},
    {SET_SSO_DOMAINS, VALUE_STRING, "sso", "allowed_domains", "CLACK_SSO_ALLOWED_DOMAINS", "--sso-allowed-domains",
     NULL, "Comma list of e-mail domains that may sign in (empty: any verified e-mail)"},
    {SET_SSO_AUTO_PROVISION, VALUE_BOOL, "sso", "auto_provision", "CLACK_SSO_AUTO_PROVISION",
     "--sso-auto-provision", NULL, "Create an account on a first SSO sign-in (default false: use SCIM)"},
    {SET_SSO_DISABLE_PASSWORDS, VALUE_BOOL, "sso", "disable_passwords", "CLACK_SSO_DISABLE_PASSWORDS",
     "--sso-disable-passwords", NULL, "Refuse password sign-in and sign-up (SSO only)"},
    {SET_SSO_PROTOCOL, VALUE_STRING, "sso", "protocol", "CLACK_SSO_PROTOCOL", "--sso-protocol", NULL,
     "oidc | saml (default oidc; saml needs the [saml] settings)"},
    {SET_SAML_IDP_URL, VALUE_STRING, "saml", "idp_url", "CLACK_SAML_IDP_URL", "--saml-idp-url", NULL,
     "The provider's sign-in URL (HTTP-Redirect binding, https)"},
    {SET_SAML_CERTIFICATE, VALUE_STRING, "saml", "certificate_file", "CLACK_SAML_CERTIFICATE_FILE",
     "--saml-certificate-file", NULL, "The provider's signing certificates, PEM (re-read when the file changes)"},
    {SET_SAML_PUBLIC_URL, VALUE_STRING, "saml", "public_url", "CLACK_SAML_PUBLIC_URL", "--saml-public-url", NULL,
     "Where browsers reach /saml/ on this hub, such as https://chat.example.com"},
    {SET_SAML_BIND, VALUE_STRING, "saml", "bind", "CLACK_SAML_BIND", "--saml-bind", NULL,
     "SAML listen address (default 127.0.0.1; put a TLS proxy in front)"},
    {SET_SAML_PORT, VALUE_INTEGER, "saml", "port", "CLACK_SAML_PORT", "--saml-port", NULL,
     "SAML port (default 9400; open only with protocol = \"saml\")"},
    {SET_SCIM_TOKEN_HASH, VALUE_STRING, "scim", "token_hash", "CLACK_SCIM_TOKEN_HASH", "--scim-token-hash", NULL,
     "Hash of the SCIM bearer token (from --scim-token); enables /scim/v2 on the admin listener"},
    {SET_WEBHOOKS_ENABLED, VALUE_BOOL, "webhooks", "enabled", "CLACK_WEBHOOKS_ENABLED", "--webhooks-enabled", NULL,
     "Accept POST /hooks/<secret> from other services (default false)"},
    {SET_WEBHOOKS_BIND, VALUE_STRING, "webhooks", "bind", "CLACK_WEBHOOKS_BIND", "--webhooks-bind", NULL,
     "Webhook listen address (default 127.0.0.1; put a TLS proxy in front)"},
    {SET_WEBHOOKS_PORT, VALUE_INTEGER, "webhooks", "port", "CLACK_WEBHOOKS_PORT", "--webhooks-port", NULL,
     "Webhook port (default 9300; setting it enables the listener)"},
    {SET_WEBHOOKS_PUBLIC_URL, VALUE_STRING, "webhooks", "public_url", "CLACK_WEBHOOKS_PUBLIC_URL",
     "--webhooks-public-url", NULL, "Base of the webhook URLs shown to admins, such as https://chat.example.com"},
};

void config_error(char error[CONFIG_MAX_ERROR_BYTES], const char *what, const char *name) {
    if (error != NULL) {
        snprintf(error, CONFIG_MAX_ERROR_BYTES, "%s: %s", name, what);
    }
}

void server_config_defaults(ServerConfig *out) {
    ServerConfig c = {0};
    c.port = CONFIG_DEFAULT_PORT;
    c.admin_port = CONFIG_DEFAULT_ADMIN_PORT;
    c.webhook_port = CONFIG_DEFAULT_WEBHOOK_PORT;
    c.saml_port = CONFIG_DEFAULT_SAML_PORT;
    snprintf(c.db_path, sizeof(c.db_path), "%s", CONFIG_DEFAULT_DB_PATH);
    snprintf(c.blob_dir, sizeof(c.blob_dir), "%s", CONFIG_DEFAULT_BLOB_DIR);
    snprintf(c.seg_dir, sizeof(c.seg_dir), "%s", CONFIG_DEFAULT_SEG_DIR);
    snprintf(c.workspace_name, sizeof(c.workspace_name), "%s", HUB_DEFAULT_WORKSPACE_NAME);
    c.log_level = LOG_LEVEL_INFO;
    c.log_format = LOG_FORMAT_TEXT;
    c.live.user_rate.burst = 20u;
    c.live.user_rate.per_second = 5u;
    c.live.register_rate.burst = 10u;
    c.live.register_rate.per_second = 2u;
    c.live.registration = PROTO_REGISTRATION_INVITE_ONLY;
    *out = c;
}

const char *server_config_registration_name(ProtoRegistration mode) {
    switch (mode) {
    case PROTO_REGISTRATION_OPEN: return "open";
    case PROTO_REGISTRATION_INVITE_ONLY: return "invite_only";
    case PROTO_REGISTRATION_CLOSED: return "closed";
    }
    return "unknown";
}

static bool config_text_is_clean(StrSlice text) {
    return text.len > 0 && utf8_is_valid(text.ptr, text.len) && !str_has_control_chars(text, false);
}

static bool config_copy_host(StrSlice text, char out[CONFIG_MAX_HOST_BYTES + 1]) {
    if (text.len >= 2 && text.ptr[0] == '[' && text.ptr[text.len - 1] == ']') {
        text = str_make(text.ptr + 1, text.len - 2);
    }
    if (text.len == 0 || text.len > CONFIG_MAX_HOST_BYTES) {
        return false;
    }
    for (size_t i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        bool is_alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!is_alnum && c != '.' && c != '-' && c != ':' && c != '%') {
            return false;
        }
    }
    memcpy(out, text.ptr, text.len);
    out[text.len] = '\0';
    return true;
}

static bool config_copy_path(StrSlice text, char out[HUB_MAX_PATH_BYTES]) {
    if (!config_text_is_clean(text) || text.len >= HUB_MAX_PATH_BYTES) {
        return false;
    }
    memcpy(out, text.ptr, text.len);
    out[text.len] = '\0';
    return true;
}

bool config_parse_uint(StrSlice text, uint64_t *out) {
    if (text.len == 0 || text.len > CONFIG_MAX_UINT_DIGITS) {
        return false;
    }
    uint64_t value = 0;
    for (size_t i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (c < '0' || c > '9') {
            return false;
        }
        value = value * 10u + (uint64_t)(c - '0');
    }
    *out = value;
    return true;
}

bool config_parse_bool(StrSlice text, bool *out) {
    if (str_equals(text, str_from_cstr("true")) || str_equals(text, str_from_cstr("1")) ||
        str_equals(text, str_from_cstr("yes"))) {
        *out = true;
        return true;
    }
    if (str_equals(text, str_from_cstr("false")) || str_equals(text, str_from_cstr("0")) ||
        str_equals(text, str_from_cstr("no"))) {
        *out = false;
        return true;
    }
    return false;
}

static bool config_parse_registration(StrSlice text, ProtoRegistration *out) {
    static const ProtoRegistration modes[] = {PROTO_REGISTRATION_OPEN, PROTO_REGISTRATION_INVITE_ONLY,
                                              PROTO_REGISTRATION_CLOSED};
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        if (str_equals(text, str_from_cstr(server_config_registration_name(modes[i])))) {
            *out = modes[i];
            return true;
        }
    }
    return false;
}

static bool config_parse_log_level(StrSlice text, LogLevel *out) {
    static const char *const names[] = {"debug", "info", "warn", "error"};
    static const LogLevel levels[] = {LOG_LEVEL_DEBUG, LOG_LEVEL_INFO, LOG_LEVEL_WARN, LOG_LEVEL_ERROR};
    for (size_t i = 0; i < sizeof(levels) / sizeof(levels[0]); i++) {
        if (str_equals(text, str_from_cstr(names[i]))) {
            *out = levels[i];
            return true;
        }
    }
    return false;
}

static bool config_parse_log_format(StrSlice text, LogFormat *out) {
    if (str_equals(text, str_from_cstr("text"))) {
        *out = LOG_FORMAT_TEXT;
        return true;
    }
    if (str_equals(text, str_from_cstr("json"))) {
        *out = LOG_FORMAT_JSON;
        return true;
    }
    return false;
}

static bool config_store_u32(uint64_t value, uint32_t min, uint32_t max, uint32_t *out) {
    if (value < min || value > max) {
        return false;
    }
    *out = (uint32_t)value;
    return true;
}

static bool config_store_port(uint64_t value, uint16_t *out) {
    if (value > 65535u) {
        return false;
    }
    *out = (uint16_t)value;
    return true;
}

static bool config_store_suffixes(const ConfigValue *v, HubLiveSettings *live) {
    for (uint32_t i = 0; i < v->item_count; i++) {
        if (!proto_user_name_is_valid(str_from_cstr(v->items[i]))) {
            return false;
        }
    }
    memset(live->handle_suffixes, 0, sizeof(live->handle_suffixes));
    memcpy(live->handle_suffixes, v->items, sizeof(v->items[0]) * v->item_count);
    live->handle_suffix_count = v->item_count;
    return true;
}

static bool config_store_profile_fields(const ConfigValue *v, HubLiveSettings *live) {
    if (v->item_count > PROFILE_MAX_CUSTOM_FIELDS) {
        return false;
    }
    memset(live->profile_fields, 0, sizeof(live->profile_fields));
    for (uint32_t i = 0; i < v->item_count; i++) {
        StrSlice label = str_from_cstr(v->items[i]);
        if (!profile_field_label_is_valid(label)) {
            return false;
        }
        memcpy(live->profile_fields[i], label.ptr, label.len);
    }
    live->profile_field_count = v->item_count;
    return true;
}

static StrSlice config_take_field(StrSlice *rest, char sep) {
    size_t i = 0;
    while (i < rest->len && rest->ptr[i] != sep) {
        i++;
    }
    StrSlice field = str_make(rest->ptr, i);
    size_t skip = (i < rest->len) ? i + 1u : i;
    *rest = str_make(rest->ptr + skip, rest->len - skip);
    while (field.len > 0 && field.ptr[0] == ' ') {
        field = str_make(field.ptr + 1, field.len - 1u);
    }
    while (field.len > 0 && field.ptr[field.len - 1u] == ' ') {
        field.len--;
    }
    return field;
}

static int config_hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static bool config_parse_key_hex(StrSlice text, uint8_t out[AUTH_IDENTITY_PUBLIC_BYTES]) {
    if (text.len != 2u * AUTH_IDENTITY_PUBLIC_BYTES) {
        return false;
    }
    for (size_t i = 0; i < AUTH_IDENTITY_PUBLIC_BYTES; i++) {
        int hi = config_hex_value(text.ptr[2u * i]);
        int lo = config_hex_value(text.ptr[2u * i + 1u]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

static bool config_host_is_valid(StrSlice host) {
    char text[HUB_MAX_FED_HOST_BYTES];
    if (host.len == 0 || host.len >= sizeof(text)) {
        return false;
    }
    memcpy(text, host.ptr, host.len);
    text[host.len] = '\0';
    uint8_t addr[16];
    if (inet_pton(AF_INET, text, addr) == 1 || inet_pton(AF_INET6, text, addr) == 1) {
        return true;
    }
    if (text[0] == '.' || text[0] == '-' || text[host.len - 1u] == '.' || text[host.len - 1u] == '-') {
        return false;
    }
    bool prev_dot = false;
    for (size_t i = 0; i < host.len; i++) {
        char c = text[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '.';
        if (!ok || (c == '.' && prev_dot)) {
            return false;
        }
        prev_dot = (c == '.');
    }
    return true;
}

static bool config_parse_fed_peer(StrSlice text, HubFedPeer *out) {
    HubFedPeer peer = {0};
    StrSlice label = config_take_field(&text, ',');
    StrSlice host = config_take_field(&text, ',');
    StrSlice port_text = config_take_field(&text, ',');
    StrSlice key = config_take_field(&text, ',');
    StrSlice channels = config_take_field(&text, ',');
    StrSlice opt = (text.len > 0) ? config_take_field(&text, ',') : str_make("", 0);
    if (text.len != 0) {
        return false;
    }
    if (opt.len > 0) {
        if (!str_equals(opt, str_from_cstr("tls"))) {
            return false;
        }
        peer.use_tls = true;
    }
    uint64_t port = 0;
    bool is_dialed = host.len > 0;
    if (!proto_peer_label_is_valid(label) || !config_parse_key_hex(key, peer.identity) ||
        (port_text.len > 0 && !config_parse_uint(port_text, &port)) ||
        (is_dialed && (!config_host_is_valid(host) || port == 0 || port > UINT16_MAX))) {
        return false;
    }
    StrSlice ch_rem = channels;
    StrSlice first_ch = config_take_field(&ch_rem, '|');
    if (!proto_channel_name_is_valid(first_ch)) {
        return false;
    }
    memcpy(peer.channel, first_ch.ptr, first_ch.len);
    while (ch_rem.len > 0) {
        StrSlice extra = config_take_field(&ch_rem, '|');
        if (!proto_channel_name_is_valid(extra) || peer.extra_channel_count >= HUB_MAX_FED_CHANNELS - 1u) {
            return false;
        }
        memcpy(peer.extra_channels[peer.extra_channel_count], extra.ptr, extra.len);
        peer.extra_channel_count++;
    }
    memcpy(peer.label, label.ptr, label.len);
    memcpy(peer.host, host.ptr, host.len);
    peer.port = is_dialed ? (uint16_t)port : 0u;
    *out = peer;
    return true;
}

static bool config_store_fed_peers(StrSlice text, ServerConfig *c) {
    HubFedPeer peers[HUB_MAX_FED_PEERS];
    uint32_t count = 0;
    while (text.len > 0) {
        StrSlice item = config_take_field(&text, ';');
        if (item.len == 0) {
            continue;
        }
        if (count >= HUB_MAX_FED_PEERS || !config_parse_fed_peer(item, &peers[count])) {
            return false;
        }
        for (uint32_t i = 0; i < count; i++) {
            if (strcmp(peers[i].label, peers[count].label) == 0) {
                return false;
            }
        }
        count++;
    }
    memset(c->fed_peers, 0, sizeof(c->fed_peers));
    memcpy(c->fed_peers, peers, sizeof(peers[0]) * count);
    c->fed_peer_count = count;
    return true;
}

static bool config_store_fed_label(StrSlice text, ServerConfig *c) {
    if (!proto_peer_label_is_valid(text)) {
        return false;
    }
    memset(c->fed_label, 0, sizeof(c->fed_label));
    memcpy(c->fed_label, text.ptr, text.len);
    return true;
}

static bool config_copy_bounded(StrSlice text, char *out, size_t cap) {
    if (text.len >= cap || !config_text_is_clean(text)) {
        return false;
    }
    memcpy(out, text.ptr, text.len);
    out[text.len] = '\0';
    return true;
}

static bool config_domain_is_valid(StrSlice d) {
    if (d.len == 0 || d.len > HUB_MAX_SSO_DOMAIN_BYTES || d.ptr[0] == '.' || d.ptr[d.len - 1u] == '.') {
        return false;
    }
    for (size_t i = 0; i < d.len; i++) {
        char ch = d.ptr[i];
        bool is_ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '.';
        if (!is_ok) {
            return false;
        }
    }
    return true;
}

static bool config_store_domains(StrSlice text, HubSsoConfig *sso) {
    sso->allowed_domain_count = 0;
    StrSlice rest = text;
    while (rest.len > 0) {
        StrSlice d = config_take_field(&rest, ',');
        if (d.len == 0) {
            continue;
        }
        if (sso->allowed_domain_count >= HUB_MAX_SSO_DOMAINS || !config_domain_is_valid(d)) {
            return false;
        }
        char *slot = sso->allowed_domains[sso->allowed_domain_count++];
        memcpy(slot, d.ptr, d.len);
        slot[d.len] = '\0';
    }
    return true;
}

static bool config_store_scim_hash(StrSlice text, ServerConfig *c) {
    if (text.len == 0) {
        c->has_scim_token = false;
        return true;
    }
    if (text.len != 2u * AUTH_SECRET_HASH_BYTES) {
        return false;
    }
    for (size_t i = 0; i < AUTH_SECRET_HASH_BYTES; i++) {
        int hi = config_hex_value(text.ptr[2u * i]);
        int lo = config_hex_value(text.ptr[2u * i + 1u]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        c->scim_token_hash[i] = (uint8_t)((hi << 4) | lo);
    }
    c->has_scim_token = true;
    return true;
}

static bool config_store_sso_protocol(StrSlice text, HubSsoConfig *sso) {
    bool is_saml = str_equals(text, str_from_cstr("saml"));
    if (!is_saml && !str_equals(text, str_from_cstr("oidc"))) {
        return false;
    }
    sso->protocol = is_saml ? HUB_SSO_SAML : HUB_SSO_OIDC;
    return true;
}

static bool config_store_base_url(StrSlice s, char *out, size_t cap) {
    while (s.len > 0 && s.ptr[s.len - 1u] == '/') {
        s.len--;
    }
    StrSlice secure = str_from_cstr("https://");
    StrSlice plain = str_from_cstr("http://");
    bool has_scheme = (s.len > secure.len && memcmp(s.ptr, secure.ptr, secure.len) == 0) ||
                      (s.len > plain.len && memcmp(s.ptr, plain.ptr, plain.len) == 0);
    for (size_t i = 0; i < s.len; i++) {
        if ((unsigned char)s.ptr[i] <= ' ' || (unsigned char)s.ptr[i] >= 0x7Fu) {
            return false;
        }
    }
    return has_scheme && config_copy_bounded(s, out, cap);
}

static bool config_store_saml_string(SettingId id, StrSlice s, ServerConfig *c) {
    HubSamlConfig *saml = &c->sso.saml;
    switch (id) {
    case SET_SAML_IDP_URL:     return config_copy_bounded(s, saml->idp_url, sizeof(saml->idp_url));
    case SET_SAML_CERTIFICATE: return config_copy_path(s, saml->certificate_path);
    case SET_SAML_PUBLIC_URL:  return config_store_base_url(s, saml->public_url, sizeof(saml->public_url));
    case SET_SAML_BIND:        return config_copy_host(s, c->saml_host);
    default:                   return false;
    }
}

static bool config_store_part21_string(SettingId id, StrSlice s, ServerConfig *c) {
    switch (id) {
    case SET_EXPORT_DIR:        return config_copy_path(s, c->export_dir);
    case SET_SSO_ISSUER:        return config_copy_bounded(s, c->sso.issuer, sizeof(c->sso.issuer));
    case SET_SSO_CLIENT_ID:     return config_copy_bounded(s, c->sso.client_id, sizeof(c->sso.client_id));
    case SET_SSO_AUTHORIZE_URL: return config_copy_bounded(s, c->sso.authorize_url, sizeof(c->sso.authorize_url));
    case SET_SSO_TOKEN_URL:     return config_copy_bounded(s, c->sso.token_url, sizeof(c->sso.token_url));
    case SET_SSO_JWKS:          return config_copy_path(s, c->sso.jwks_path);
    case SET_SSO_DOMAINS:       return config_store_domains(s, &c->sso);
    case SET_SSO_PROTOCOL:      return config_store_sso_protocol(s, &c->sso);
    case SET_SCIM_TOKEN_HASH:   return config_store_scim_hash(s, c);
    default:                    return false;
    }
}

static void config_set_flag(uint8_t *flags, uint8_t bit, bool is_on) {
    *flags = is_on ? (uint8_t)(*flags | bit) : (uint8_t)(*flags & (uint8_t)~bit);
}

static bool config_store_bool(SettingId id, bool b, ServerConfig *c) {
    switch (id) {
    case SET_MEMBER_INVITES:        c->live.allow_member_invites = b; return true;
    case SET_ADMIN_ENABLED:         c->has_admin_listener = b; return true;
    case SET_WEBHOOKS_ENABLED:      c->has_webhook_listener = b; return true;
    case SET_LEGAL_HOLD:            config_set_flag(&c->compliance_flags, PROTO_COMPLIANCE_LEGAL_HOLD, b); return true;
    case SET_EKM:                   config_set_flag(&c->compliance_flags, PROTO_COMPLIANCE_EKM, b); return true;
    case SET_SSO_ENABLED:           c->sso.is_enabled = b; return true;
    case SET_SSO_AUTO_PROVISION:    c->sso.auto_provision = b; return true;
    case SET_SSO_DISABLE_PASSWORDS: c->sso.disable_passwords = b; return true;
    default:                        return false;
    }
}

static bool config_store_string(SettingId id, StrSlice s, ServerConfig *c) {
    switch (id) {
    case SET_BIND: return config_copy_host(s, c->bind_host);
    case SET_ADMIN_BIND: return config_copy_host(s, c->admin_host);
    case SET_WEBHOOKS_BIND: return config_copy_host(s, c->webhook_host);
    case SET_WEBHOOKS_PUBLIC_URL:
        return config_store_base_url(s, c->webhook_public_url, sizeof(c->webhook_public_url));
    case SET_TLS_CERT: return config_copy_path(s, c->live.tls_cert_path);
    case SET_TLS_KEY: return config_copy_path(s, c->live.tls_key_path);
    case SET_DB: return config_copy_path(s, c->db_path);
    case SET_BLOB_DIR: return config_copy_path(s, c->blob_dir);
    case SET_SEG_DIR: return config_copy_path(s, c->seg_dir);
    case SET_REGISTRATION: return config_parse_registration(s, &c->live.registration);
    case SET_LOG_LEVEL: return config_parse_log_level(s, &c->log_level);
    case SET_LOG_FORMAT: return config_parse_log_format(s, &c->log_format);
    case SET_FED_LABEL: return config_store_fed_label(s, c);
    case SET_FED_PEERS: return config_store_fed_peers(s, c);
    case SET_EXPORT_DIR:
    case SET_SSO_ISSUER:
    case SET_SSO_CLIENT_ID:
    case SET_SSO_AUTHORIZE_URL:
    case SET_SSO_TOKEN_URL:
    case SET_SSO_JWKS:
    case SET_SSO_DOMAINS:
    case SET_SSO_PROTOCOL:
    case SET_SCIM_TOKEN_HASH: return config_store_part21_string(id, s, c);
    case SET_SAML_IDP_URL:
    case SET_SAML_CERTIFICATE:
    case SET_SAML_PUBLIC_URL:
    case SET_SAML_BIND: return config_store_saml_string(id, s, c);
    case SET_WORKSPACE_NAME:
        if (!proto_workspace_name_is_valid(s)) {
            return false;
        }
        memcpy(c->workspace_name, s.ptr, s.len);
        c->workspace_name[s.len] = '\0';
        return true;
    default: return false;
    }
}

static bool config_store_integer(SettingId id, uint64_t n, ServerConfig *c) {
    switch (id) {
    case SET_PORT: return config_store_port(n, &c->port);
    case SET_ADMIN_PORT:
        c->has_admin_listener = true;
        return config_store_port(n, &c->admin_port);
    case SET_WEBHOOKS_PORT:
        c->has_webhook_listener = true;
        return config_store_port(n, &c->webhook_port);
    case SET_SAML_PORT: return config_store_port(n, &c->saml_port);
    case SET_MAX_SEG_BYTES:
        c->max_segment_bytes = n;
        return n >= 4096u && n <= 1024ull * 1024ull * 1024ull;
    case SET_USER_BYTE_QUOTA:
        c->user_byte_quota = n;
        return n >= 1u && n <= UINT64_MAX / 2u;
    case SET_RATE_BURST: return config_store_u32(n, 1u, 1000000u, &c->live.user_rate.burst);
    case SET_RATE_PER_SEC: return config_store_u32(n, 1u, 1000000u, &c->live.user_rate.per_second);
    case SET_REGISTER_BURST: return config_store_u32(n, 1u, 1000000u, &c->live.register_rate.burst);
    case SET_REGISTER_PER_SEC: return config_store_u32(n, 1u, 1000000u, &c->live.register_rate.per_second);
    default: return false;
    }
}

bool config_store(const Setting *s, const ConfigValue *v, ServerConfig *c) {
    if (v->type != s->type) {
        return false;
    }
    switch (v->type) {
    case VALUE_STRING: return config_store_string(s->id, str_make(v->text, v->len), c);
    case VALUE_INTEGER: return config_store_integer(s->id, v->integer, c);
    case VALUE_BOOL: return config_store_bool(s->id, v->boolean, c);
    case VALUE_STRING_ARRAY:
        if (s->id == SET_PROFILE_FIELDS) {
            return config_store_profile_fields(v, &c->live);
        }
        return s->id == SET_HANDLE_SUFFIXES && config_store_suffixes(v, &c->live);
    }
    return false;
}

static bool config_split_list(StrSlice text, ConfigValue *v) {
    size_t start = 0;
    for (size_t i = 0; i <= text.len; i++) {
        if (i < text.len && text.ptr[i] != ',') {
            continue;
        }
        size_t len = i - start;
        if (len == 0 || len > HUB_MAX_HANDLE_SUFFIX_BYTES || v->item_count >= CONFIG_MAX_ARRAY_ITEMS) {
            return false;
        }
        memcpy(v->items[v->item_count], text.ptr + start, len);
        v->items[v->item_count][len] = '\0';
        v->item_count++;
        start = i + 1;
    }
    return true;
}

static bool config_value_from_text(ValueType type, const char *raw, ConfigValue *v) {
    StrSlice text = str_from_cstr(raw);
    v->type = type;
    switch (type) {
    case VALUE_STRING:
        if (text.len >= sizeof(v->text)) {
            return false;
        }
        memcpy(v->text, text.ptr, text.len);
        v->text[text.len] = '\0';
        v->len = text.len;
        return true;
    case VALUE_INTEGER: return config_parse_uint(text, &v->integer);
    case VALUE_BOOL: return config_parse_bool(text, &v->boolean);
    case VALUE_STRING_ARRAY: return text.len == 0 || config_split_list(text, v);
    }
    return false;
}

ErrCode config_apply_raw(const Setting *s, const char *raw, ServerConfig *config) {
    ConfigValue *v = calloc(1, sizeof(*v));
    if (v == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    bool is_ok = raw != NULL && config_value_from_text(s->type, raw, v) && config_store(s, v, config);
    free(v);
    v = NULL;
    return is_ok ? ERR_OK : ERR_CONFIG;
}
