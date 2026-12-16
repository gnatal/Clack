// clack_server configuration: one table of settings, three ways to set
// them (TOML file, CLACK_* environment, command-line flags). See config.h.

#include "config.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/plat_fs.h"
#include "platform/plat_net.h"

#define CONFIG_MAX_ARRAY_ITEMS HUB_MAX_HANDLE_SUFFIXES
#define CONFIG_MAX_KEY_BYTES   48u
#define CONFIG_MAX_UINT_DIGITS 19u

// ===========================================================================
// Settings table
// ===========================================================================

typedef enum {
    VALUE_STRING,
    VALUE_INTEGER,
    VALUE_BOOL,
    VALUE_STRING_ARRAY,
} ValueType;

typedef enum {
    SET_BIND,
    SET_PORT,
    SET_WORKSPACE_NAME,
    SET_REGISTRATION,
    SET_MEMBER_INVITES,
    SET_HANDLE_SUFFIXES,
    SET_PROFILE_FIELDS,
    SET_ADMIN_ENABLED,
    SET_ADMIN_BIND,
    SET_ADMIN_PORT,
    SET_TLS_CERT,
    SET_TLS_KEY,
    SET_DB,
    SET_BLOB_DIR,
    SET_SEG_DIR,
    SET_MAX_SEG_BYTES,
    SET_USER_BYTE_QUOTA,
    SET_RATE_BURST,
    SET_RATE_PER_SEC,
    SET_REGISTER_BURST,
    SET_REGISTER_PER_SEC,
    SET_LOG_LEVEL,
    SET_FED_LABEL,
    SET_FED_PEERS,
    // Part 21.
    SET_LEGAL_HOLD,
    SET_EKM,
    SET_EXPORT_DIR,
    SET_SSO_ENABLED,
    SET_SSO_ISSUER,
    SET_SSO_CLIENT_ID,
    SET_SSO_AUTHORIZE_URL,
    SET_SSO_TOKEN_URL,
    SET_SSO_JWKS,
    SET_SSO_DOMAINS,
    SET_SSO_AUTO_PROVISION,
    SET_SSO_DISABLE_PASSWORDS,
    SET_SCIM_TOKEN_HASH,
    SET_COUNT,
} SettingId;

typedef struct {
    SettingId id;
    ValueType type;
    const char *section;  // TOML [section]
    const char *key;      // TOML key
    const char *env;      // Environment variable
    const char *flag;     // Command-line flag
    const char *alias;    // Second flag name, or NULL
    const char *help;
} Setting;

_Static_assert(SET_COUNT <= 64, "TomlParser.seen_sections holds one bit per setting row");

static const Setting SETTINGS[SET_COUNT] = {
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
     "OpenID Connect single sign-on (needs issuer, client_id, URLs, jwks)"},
    {SET_SSO_ISSUER, VALUE_STRING, "sso", "issuer", "CLACK_SSO_ISSUER", "--sso-issuer", NULL,
     "The identity provider's issuer (must equal the ID token's iss)"},
    {SET_SSO_CLIENT_ID, VALUE_STRING, "sso", "client_id", "CLACK_SSO_CLIENT_ID", "--sso-client-id", NULL,
     "This workspace's OIDC client id (a public client: no secret)"},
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
    {SET_SCIM_TOKEN_HASH, VALUE_STRING, "scim", "token_hash", "CLACK_SCIM_TOKEN_HASH", "--scim-token-hash", NULL,
     "Hash of the SCIM bearer token (from --scim-token); enables /scim/v2 on the admin listener"},
};

// A parsed value, whatever its source. Strings are copied (bounded).
typedef struct {
    ValueType type;
    char text[CONFIG_MAX_LINE_BYTES];
    size_t len;
    uint64_t integer;
    bool boolean;
    char items[CONFIG_MAX_ARRAY_ITEMS][HUB_MAX_HANDLE_SUFFIX_BYTES + 1];
    uint32_t item_count;
} ConfigValue;

static void config_error(char error[CONFIG_MAX_ERROR_BYTES], const char *what, const char *name) {
    if (error != NULL) {
        snprintf(error, CONFIG_MAX_ERROR_BYTES, "%s: %s", name, what);
    }
}

// ===========================================================================
// Defaults
// ===========================================================================

void server_config_defaults(ServerConfig *out) {
    ServerConfig c = {0};
    c.port = CONFIG_DEFAULT_PORT;
    c.admin_port = CONFIG_DEFAULT_ADMIN_PORT;
    snprintf(c.db_path, sizeof(c.db_path), "%s", CONFIG_DEFAULT_DB_PATH);
    snprintf(c.blob_dir, sizeof(c.blob_dir), "%s", CONFIG_DEFAULT_BLOB_DIR);
    snprintf(c.seg_dir, sizeof(c.seg_dir), "%s", CONFIG_DEFAULT_SEG_DIR);
    snprintf(c.workspace_name, sizeof(c.workspace_name), "%s", HUB_DEFAULT_WORKSPACE_NAME);
    c.log_level = LOG_LEVEL_INFO;
    c.live.user_rate.burst = 20u;
    c.live.user_rate.per_second = 5u;
    c.live.register_rate.burst = 10u;
    c.live.register_rate.per_second = 2u;
    // Secure by default: a fresh server is not open to the whole internet.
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

// ===========================================================================
// Value checks
// ===========================================================================

static bool config_text_is_clean(StrSlice text) {
    return text.len > 0 && utf8_is_valid(text.ptr, text.len) && !str_has_control_chars(text, false);
}

// Host names and IP literals only: letters, digits, '.', '-', ':' and '%'
// (IPv6 zone). Brackets around an IPv6 literal are accepted and removed.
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

static bool config_parse_uint(StrSlice text, uint64_t *out) {
    if (text.len == 0 || text.len > CONFIG_MAX_UINT_DIGITS) {
        return false;
    }
    uint64_t value = 0;
    for (size_t i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (c < '0' || c > '9') {
            return false;
        }
        value = value * 10u + (uint64_t)(c - '0');  // 19 digits cannot overflow.
    }
    *out = value;
    return true;
}

static bool config_parse_bool(StrSlice text, bool *out) {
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

_Static_assert(PROFILE_MAX_FIELD_LABEL_BYTES <= HUB_MAX_HANDLE_SUFFIX_BYTES, "label longer than a config item");
_Static_assert(PROFILE_MAX_CUSTOM_FIELDS <= CONFIG_MAX_ARRAY_ITEMS, "too many profile fields for a config array");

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

// ===========================================================================
// Federation peers (Part 16)
// ===========================================================================

// Splits off the text before `sep` (or all of it) and trims spaces.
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

// Part 20: accepts IPv4, IPv6, or valid DNS hostnames (RFC 1123 labels).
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
    // Validate DNS hostname characters: [A-Za-z0-9.-], no leading/trailing dot/hyphen.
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

// "label,host,port,identity-hex,chan1[|chan2...][,tls]": empty host = they dial us.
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
    // Parse one or more '|'-separated channel names (primary + extra_channels).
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
                return false;  // Labels name remote people: they must be unique.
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

// ===========================================================================
// Storing a value
// ===========================================================================

// Part 21 ===================================================================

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
            return false;  // Lowercase ASCII only: e-mail domains compare exactly.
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

static bool config_store_part21_string(SettingId id, StrSlice s, ServerConfig *c) {
    switch (id) {
    case SET_EXPORT_DIR:        return config_copy_path(s, c->export_dir);
    case SET_SSO_ISSUER:        return config_copy_bounded(s, c->sso.issuer, sizeof(c->sso.issuer));
    case SET_SSO_CLIENT_ID:     return config_copy_bounded(s, c->sso.client_id, sizeof(c->sso.client_id));
    case SET_SSO_AUTHORIZE_URL: return config_copy_bounded(s, c->sso.authorize_url, sizeof(c->sso.authorize_url));
    case SET_SSO_TOKEN_URL:     return config_copy_bounded(s, c->sso.token_url, sizeof(c->sso.token_url));
    case SET_SSO_JWKS:          return config_copy_path(s, c->sso.jwks_path);
    case SET_SSO_DOMAINS:       return config_store_domains(s, &c->sso);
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
    case SET_TLS_CERT: return config_copy_path(s, c->live.tls_cert_path);
    case SET_TLS_KEY: return config_copy_path(s, c->live.tls_key_path);
    case SET_DB: return config_copy_path(s, c->db_path);
    case SET_BLOB_DIR: return config_copy_path(s, c->blob_dir);
    case SET_SEG_DIR: return config_copy_path(s, c->seg_dir);
    case SET_REGISTRATION: return config_parse_registration(s, &c->live.registration);
    case SET_LOG_LEVEL: return config_parse_log_level(s, &c->log_level);
    case SET_FED_LABEL: return config_store_fed_label(s, c);
    case SET_FED_PEERS: return config_store_fed_peers(s, c);
    case SET_EXPORT_DIR:
    case SET_SSO_ISSUER:
    case SET_SSO_CLIENT_ID:
    case SET_SSO_AUTHORIZE_URL:
    case SET_SSO_TOKEN_URL:
    case SET_SSO_JWKS:
    case SET_SSO_DOMAINS:
    case SET_SCIM_TOKEN_HASH: return config_store_part21_string(id, s, c);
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

static bool config_store(const Setting *s, const ConfigValue *v, ServerConfig *c) {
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

// ===========================================================================
// Environment and command line: raw text, typed by the setting
// ===========================================================================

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

static ErrCode config_apply_raw(const Setting *s, const char *raw, ServerConfig *config) {
    ConfigValue *v = calloc(1, sizeof(*v));  // ~1.3 KiB; keep it off the stack.
    if (v == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    bool is_ok = raw != NULL && config_value_from_text(s->type, raw, v) && config_store(s, v, config);
    free(v);
    v = NULL;
    return is_ok ? ERR_OK : ERR_CONFIG;
}

bool server_config_flag_is_switch(const char *flag) {
    return flag != NULL && strcmp(flag, "--local") == 0;
}

ErrCode server_config_apply_flag(const char *flag, const char *value, ServerConfig *config, bool *out_is_known) {
    *out_is_known = false;
    for (size_t i = 0; i < SET_COUNT; i++) {
        const Setting *s = &SETTINGS[i];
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
        if (strcmp(name, SETTINGS[i].env) == 0) {
            *out_is_known = true;
            return config_apply_raw(&SETTINGS[i], value, config);
        }
    }
    return ERR_CONFIG;
}

// ===========================================================================
// TOML subset
// ===========================================================================

typedef struct {
    StrSlice rest;  // Unparsed remainder of the current line.
    uint32_t line_no;
    char section[CONFIG_MAX_KEY_BYTES + 1];
    uint64_t seen_sections;  // Bit per distinct section name, by its first setting's row.
    bool seen_settings[SET_COUNT];
    char *error;
} TomlParser;

static void toml_skip_ws(StrSlice *s) {
    while (s->len > 0 && (s->ptr[0] == ' ' || s->ptr[0] == '\t')) {
        s->ptr++;
        s->len--;
    }
}

// After a value: only spaces and an optional comment may follow.
static bool toml_at_line_end(StrSlice s) {
    toml_skip_ws(&s);
    return s.len == 0 || s.ptr[0] == '#';
}

static bool toml_is_key_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

static StrSlice toml_take_key(StrSlice *s) {
    size_t n = 0;
    while (n < s->len && toml_is_key_char(s->ptr[n])) {
        n++;
    }
    StrSlice key = str_make(s->ptr, n);
    s->ptr += n;
    s->len -= n;
    return key;
}

static void toml_fail(TomlParser *p, const char *what) {
    if (p->error != NULL) {
        snprintf(p->error, CONFIG_MAX_ERROR_BYTES, "line %u: %s", p->line_no, what);
    }
}

// "basic" strings with \" and \\ escapes, or 'literal' strings. No other
// escape is accepted (unknown escapes are errors in TOML too).
static bool toml_take_string(StrSlice *s, char *out, size_t cap, size_t *out_len) {
    char quote = s->ptr[0];
    size_t n = 0;
    size_t i = 1;
    while (i < s->len && s->ptr[i] != quote) {
        char c = s->ptr[i];
        if (quote == '"' && c == '\\') {
            if (i + 1 >= s->len || (s->ptr[i + 1] != '"' && s->ptr[i + 1] != '\\')) {
                return false;
            }
            i++;
            c = s->ptr[i];
        }
        if (n + 1 >= cap) {
            return false;
        }
        out[n] = c;
        n++;
        i++;
    }
    if (i >= s->len) {
        return false;  // Unterminated.
    }
    out[n] = '\0';
    *out_len = n;
    s->ptr += i + 1;
    s->len -= i + 1;
    return utf8_is_valid(out, n) && !str_has_control_chars(str_make(out, n), false);
}

static bool toml_take_array(StrSlice *s, ConfigValue *v) {
    s->ptr++;
    s->len--;
    v->type = VALUE_STRING_ARRAY;
    for (;;) {
        toml_skip_ws(s);
        if (s->len > 0 && s->ptr[0] == ']') {
            s->ptr++;
            s->len--;
            return true;
        }
        bool is_quote = s->len > 0 && (s->ptr[0] == '"' || s->ptr[0] == '\'');
        if (!is_quote || v->item_count >= CONFIG_MAX_ARRAY_ITEMS) {
            return false;
        }
        size_t len = 0;
        if (!toml_take_string(s, v->items[v->item_count], sizeof(v->items[0]), &len) || len == 0) {
            return false;
        }
        v->item_count++;
        toml_skip_ws(s);
        if (s->len > 0 && s->ptr[0] == ',') {
            s->ptr++;
            s->len--;
        } else if (s->len == 0 || s->ptr[0] != ']') {
            return false;
        }
    }
}

static bool toml_take_value(StrSlice *s, ConfigValue *v) {
    if (s->len == 0) {
        return false;
    }
    char c = s->ptr[0];
    if (c == '"' || c == '\'') {
        v->type = VALUE_STRING;
        return toml_take_string(s, v->text, sizeof(v->text), &v->len);
    }
    if (c == '[') {
        return toml_take_array(s, v);
    }
    StrSlice word = toml_take_key(s);  // Bare token: integer or boolean.
    if (config_parse_uint(word, &v->integer)) {
        v->type = VALUE_INTEGER;
        return true;
    }
    v->type = VALUE_BOOL;
    return (str_equals(word, str_from_cstr("true")) || str_equals(word, str_from_cstr("false"))) &&
           config_parse_bool(word, &v->boolean);
}

static int32_t toml_section_index(StrSlice name) {
    for (size_t i = 0; i < SET_COUNT; i++) {
        if (str_equals(name, str_from_cstr(SETTINGS[i].section))) {
            return (int32_t)i;
        }
    }
    return -1;
}

static bool toml_parse_header(TomlParser *p, StrSlice s) {
    s.ptr++;
    s.len--;
    toml_skip_ws(&s);
    StrSlice name = toml_take_key(&s);
    toml_skip_ws(&s);
    int32_t index = toml_section_index(name);
    if (s.len == 0 || s.ptr[0] != ']' || index < 0) {
        toml_fail(p, "unknown or malformed [section]");
        return false;
    }
    s.ptr++;
    s.len--;
    // Sections share a bit by their first setting's row (SET_COUNT <= 64).
    uint64_t bit = (uint64_t)1u << (uint32_t)index;
    if ((p->seen_sections & bit) != 0 || !toml_at_line_end(s)) {
        toml_fail(p, "duplicate or malformed [section]");
        return false;
    }
    p->seen_sections |= bit;
    memcpy(p->section, name.ptr, name.len);
    p->section[name.len] = '\0';
    return true;
}

static const Setting *toml_find_setting(const char *section, StrSlice key) {
    for (size_t i = 0; i < SET_COUNT; i++) {
        if (strcmp(section, SETTINGS[i].section) == 0 && str_equals(key, str_from_cstr(SETTINGS[i].key))) {
            return &SETTINGS[i];
        }
    }
    return NULL;
}

static bool toml_parse_assignment(TomlParser *p, StrSlice s, ServerConfig *config, ConfigValue *v) {
    StrSlice key = toml_take_key(&s);
    const Setting *setting = toml_find_setting(p->section, key);
    if (key.len == 0 || setting == NULL) {
        toml_fail(p, "unknown key");
        return false;
    }
    toml_skip_ws(&s);
    if (s.len == 0 || s.ptr[0] != '=') {
        toml_fail(p, "expected '='");
        return false;
    }
    s.ptr++;
    s.len--;
    toml_skip_ws(&s);
    memset(v, 0, sizeof(*v));
    if (!toml_take_value(&s, v) || !toml_at_line_end(s)) {
        toml_fail(p, "malformed value");
        return false;
    }
    if (p->seen_settings[setting->id]) {
        toml_fail(p, "duplicate key");
        return false;
    }
    p->seen_settings[setting->id] = true;
    if (!config_store(setting, v, config)) {
        toml_fail(p, "invalid value (wrong type or out of range)");
        return false;
    }
    return true;
}

static bool toml_parse_line(TomlParser *p, StrSlice line, ServerConfig *config, ConfigValue *v) {
    if (line.len > 0 && line.ptr[line.len - 1] == '\r') {
        line.len--;
    }
    if (line.len > CONFIG_MAX_LINE_BYTES) {
        toml_fail(p, "line too long");
        return false;
    }
    toml_skip_ws(&line);
    if (line.len == 0 || line.ptr[0] == '#') {
        return true;
    }
    if (line.ptr[0] == '[') {
        return toml_parse_header(p, line);
    }
    return toml_parse_assignment(p, line, config, v);
}

ErrCode server_config_apply_toml(StrSlice text, ServerConfig *config, char error[CONFIG_MAX_ERROR_BYTES]) {
    if (config == NULL || text.len > CONFIG_MAX_FILE_BYTES || (text.ptr == NULL && text.len > 0)) {
        config_error(error, "file too large", "config");
        return ERR_CONFIG;
    }
    if (!utf8_is_valid(text.ptr, text.len)) {
        config_error(error, "not valid UTF-8", "config");
        return ERR_CONFIG;
    }
    TomlParser p = {.error = error};
    ConfigValue *v = calloc(1, sizeof(*v));
    if (v == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = ERR_OK;
    size_t start = 0;
    for (size_t i = 0; i <= text.len && err == ERR_OK; i++) {
        if (i < text.len && text.ptr[i] != '\n') {
            continue;
        }
        p.line_no++;
        if (!toml_parse_line(&p, str_make(text.ptr + start, i - start), config, v)) {
            err = ERR_CONFIG;
        }
        start = i + 1;
    }
    free(v);
    v = NULL;
    return err;
}

// Reads at most CONFIG_MAX_FILE_BYTES: the size is checked before allocating.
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
        err = ERR_CONFIG;  // Grew while reading, or unreadable.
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

// ===========================================================================
// Loading: defaults < TOML < environment < flags
// ===========================================================================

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
        const char *value = getenv(SETTINGS[i].env);
        // Empty counts as unset, so compose files and unit files can pass
        // optional settings through (e.g. CLACK_TLS_CERT=${CLACK_TLS_CERT:-}).
        if (value == NULL || value[0] == '\0') {
            continue;
        }
        bool is_known = false;
        if (server_config_apply_env(SETTINGS[i].env, value, config, &is_known) != ERR_OK) {
            config_error(error, "invalid value", SETTINGS[i].env);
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
        LOG_INFO("configuration reloaded (registration %s)",
                 server_config_registration_name(c->live.registration));
    } else {
        LOG_WARN("configuration reload rejected, keeping the current settings: %s", error);
    }
    free(c);
    c = NULL;
    return err;
}

// ===========================================================================
// Small parsers for the invite subcommands
// ===========================================================================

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
        return false;  // Also rules out overflow of count * unit_ms.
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
        const Setting *s = &SETTINGS[i];
        fprintf(out, "  %-20s %-24s [%s] %s\n      %s\n", s->flag, s->env, s->section, s->key, s->help);
    }
    fprintf(out, "  %-20s %-24s %s\n      %s\n", "--local", "-", "-", "Listen on loopback only");
}
