# `server/hub/config/` Notes

Server configuration: the settings registry, the TOML parser, and merging file, environment and flags into one validated `ServerConfig`.

## `config.h`
- `#define CONFIG_MAX_FILE_BYTES   (64u * 1024u)` — clack_server configuration (Part 13).
- `#define CONFIG_MAX_FILE_BYTES   (64u * 1024u)` — Sources, strongest first: command-line flags > CLACK_* environment variables > the TOML file named by --config > built-in defaults.
- `#define CONFIG_MAX_FILE_BYTES   (64u * 1024u)` — The TOML reader accepts a strict subset: [section] headers, `key = value` with basic "strings", integers, true/false and one-line arrays of strings, and # comments. Unknown sections or keys, duplicates, wrong types, out-of-range numbers and invalid UTF-8 are all errors, never ignored: a typo in a security setting must not silently fall back to a default.
- `#define CONFIG_MAX_FILE_BYTES   (64u * 1024u)` — No secret ever lives in this file. TLS keys are referenced by path.
- `typedef struct {` — Every value is owned (fixed buffers), so a ServerConfig can be copied and rebuilt on reload without dangling pointers into a freed file buffer.
- `char bind_host[CONFIG_MAX_HOST_BYTES + 1];` — "" = every interface (dual-stack).
- `char admin_host[CONFIG_MAX_HOST_BYTES + 1];` — "" = 127.0.0.1.
- `uint64_t max_segment_bytes;` — 0 = hub default.
- `uint64_t user_byte_quota;` — 0 = hub default.
- `char fed_label[PROTO_MAX_PEER_LABEL_BYTES + 1];` — Part 16: federation (not reloaded by SIGHUP; a restart applies it).
- `uint8_t compliance_flags;` — Part 21 (restart to apply). The SCIM bearer token is never stored: only its hash (clack_server --scim-token prints both once).
- `typedef struct {` — Where the configuration came from; kept so SIGHUP can rebuild it with the same precedence. argv must outlive the source (it is main's argv).
- `char **argv;` — Only the settings flags (subcommands removed).
- `const char *toml_path;` — NULL = no file.
- `void server_config_defaults(ServerConfig *out);` — Fills defaults: invite-only registration, port 7200, admin listener off.
- `ErrCode server_config_load(const ServerConfigSource *source, ServerConfig *out,` — Builds the configuration from all sources. On ERR_CONFIG a one-line reason (never a value that could be a secret) is written to `error`.
- `ErrCode server_config_apply_toml(StrSlice text, ServerConfig *config, char error[CONFIG_MAX_E...` — Parses only the TOML text (tests, fuzzing): applies it over *config.
- `ErrCode server_config_apply_flag(const char *flag, const char *value, ServerConfig *config, b...` — One setting by its command-line flag (e.g. "--port") or environment variable name (e.g. "CLACK_PORT"). *out_is_known false when no setting has that name.
- `bool server_config_flag_is_switch(const char *flag);` — Flags that take no value (e.g. "--local").
- `void server_config_to_hub(const ServerConfig *config, HubConfig *out);` — HubConfig view of a ServerConfig; points into *config, which must outlive the hub.
- `ErrCode server_config_reload(void *ctx, HubLiveSettings *out);` — HubReloadFn: ctx is a ServerConfigSource. Errors are logged and keep the current settings.
- `bool server_config_parse_duration_ms(StrSlice text, uint64_t *out_ms);` — "24h", "7d", "30m", "never" (0) -> milliseconds, at most PROTO_MAX_INVITE_TTL_MS.
- `bool server_config_parse_max_uses(StrSlice text, uint32_t *out_uses);` — "1".."100000" or "unlimited" (0).
- `void server_config_print_help(void *out_file);` — Prints the supported settings (flag, environment, TOML key) to `out`.

## `config_internal.h`
- `typedef enum {` — Settings table
- `SET_LEGAL_HOLD,` — Part 21.
- `const char *section;` — TOML [section]
- `const char *key;` — TOML key
- `const char *env;` — Environment variable
- `const char *flag;` — Command-line flag
- `const char *alias;` — Second flag name, or NULL
- `typedef struct {` — A parsed value, whatever its source. Strings are copied (bounded).

## `config_load.c`
- **File overview:** clack_server configuration: one table of settings, three ways to set them (TOML file, CLACK_* environment, command-line flags). See config.h.
- `static ErrCode config_read_file(const char *path, char **out_text, size_t *out_len) {` — Reads at most CONFIG_MAX_FILE_BYTES: the size is checked before allocating.
- `err = ERR_CONFIG;` — Grew while reading, or unreadable.
- `static ErrCode config_load_toml(const char *path, ServerConfig *config, char error[CONFIG_MAX...` — Loading: defaults < TOML < environment < flags
- `if (value == NULL || value[0] == '\0') {` — Empty counts as unset, so compose files and unit files can pass optional settings through (e.g. CLACK_TLS_CERT=${CLACK_TLS_CERT:-}).
- `bool server_config_parse_duration_ms(StrSlice text, uint64_t *out_ms) {` — Small parsers for the invite subcommands
- `return false;` — Also rules out overflow of count * unit_ms.

## `config_settings.c`
- `SET_WEBHOOKS_PORT` — Setting the port turns the listener on, like `[admin] port`.
- `SET_SAML_PORT` — Does not turn anything on: the listener opens only with `[sso] protocol = "saml"`.
- `static bool config_store_base_url(StrSlice s, char *out, size_t cap) {` — Only a base URL: paths and secrets are pasted behind it.
- **File overview:** The settings registry (`CONFIG_SETTINGS`: one row per setting with its TOML section/key, CLACK_* variable, flag and help) and every value parser, validator and store. All three sources end in `config_apply_raw` / `config_store`, so a value is validated the same way wherever it came from.
- `void server_config_defaults(ServerConfig *out) {` — Defaults
- `c.live.registration = PROTO_REGISTRATION_INVITE_ONLY;` — Secure by default: a fresh server is not open to the whole internet.
- `static bool config_text_is_clean(StrSlice text) {` — Value checks
- `static bool config_copy_host(StrSlice text, char out[CONFIG_MAX_HOST_BYTES + 1]) {` — Host names and IP literals only: letters, digits, '.', '-', ':' and '%' (IPv6 zone). Brackets around an IPv6 literal are accepted and removed.
- `value = value * 10u + (uint64_t)(c - '0');` — 19 digits cannot overflow.
- `static StrSlice config_take_field(StrSlice *rest, char sep) {` — Federation peers (Part 16)
- `static StrSlice config_take_field(StrSlice *rest, char sep) {` — Splits off the text before `sep` (or all of it) and trims spaces.
- `static bool config_host_is_valid(StrSlice host) {` — Part 20: accepts IPv4, IPv6, or valid DNS hostnames (RFC 1123 labels).
- `if (text[0] == '.' || text[0] == '-' || text[host.len - 1u] == '.' || text[host.len - 1u] ==...` — Validate DNS hostname characters: [A-Za-z0-9.-], no leading/trailing dot/hyphen.
- `static bool config_parse_fed_peer(StrSlice text, HubFedPeer *out) {` — "label,host,port,identity-hex,chan1[|chan2...][,tls]": empty host = they dial us.
- `StrSlice ch_rem = channels;` — Parse one or more '|'-separated channel names (primary + extra_channels).
- `return false;` — Labels name remote people: they must be unique.
- `static bool config_copy_bounded(StrSlice text, char *out, size_t cap) {` — Storing a value
- `static bool config_copy_bounded(StrSlice text, char *out, size_t cap) {` — Part 21 ===================================================================
- `return false;` — Lowercase ASCII only: e-mail domains compare exactly.
- `static bool config_split_list(StrSlice text, ConfigValue *v) {` — Environment and command line: raw text, typed by the setting
- `ConfigValue *v = calloc(1, sizeof(*v));` — ~1.3 KiB; keep it off the stack.

## `config_toml.c`
- **File overview:** A small, strict TOML subset parser (sections, `key = value`, strings, integers, booleans, string arrays). Unknown sections and keys, duplicate sections and keys, wrong-typed or out-of-range values and malformed or overlong lines are errors, never ignored.
- `typedef struct {` — TOML subset
- `uint64_t seen_sections;` — Bit per distinct section name, by its first setting's row.
- `static bool toml_at_line_end(StrSlice s) {` — After a value: only spaces and an optional comment may follow.
- `static bool toml_take_string(StrSlice *s, char *out, size_t cap, size_t *out_len) {` — "basic" strings with \" and \\ escapes, or 'literal' strings. No other escape is accepted (unknown escapes are errors in TOML too).
- `return false;` — Unterminated.
- `StrSlice word = toml_take_key(s);` — Bare token: integer or boolean.
- `uint64_t bit = (uint64_t)1u << (uint32_t)index;` — Sections share a bit by their first setting's row (SET_COUNT <= 64).
