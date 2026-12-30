#ifndef CLACK_SERVER_HUB_CONFIG_CONFIG_INTERNAL_H
#define CLACK_SERVER_HUB_CONFIG_CONFIG_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "core/str.h"
#include "hub/config/config.h"

#define CONFIG_MAX_ARRAY_ITEMS HUB_MAX_HANDLE_SUFFIXES
#define CONFIG_MAX_KEY_BYTES   48u
#define CONFIG_MAX_UINT_DIGITS 19u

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
    SET_LOG_FORMAT,
    SET_FED_LABEL,
    SET_FED_PEERS,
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
    SET_SSO_PROTOCOL,
    SET_SAML_IDP_URL,
    SET_SAML_CERTIFICATE,
    SET_SAML_PUBLIC_URL,
    SET_SAML_BIND,
    SET_SAML_PORT,
    SET_SCIM_TOKEN_HASH,
    SET_WEBHOOKS_ENABLED,
    SET_WEBHOOKS_BIND,
    SET_WEBHOOKS_PORT,
    SET_WEBHOOKS_PUBLIC_URL,
    SET_COUNT,
} SettingId;

typedef struct {
    SettingId id;
    ValueType type;
    const char *section;
    const char *key;
    const char *env;
    const char *flag;
    const char *alias;
    const char *help;
} Setting;

_Static_assert(SET_COUNT <= 64, "TomlParser.seen_sections holds one bit per setting row");

typedef struct {
    ValueType type;
    char text[CONFIG_MAX_LINE_BYTES];
    size_t len;
    uint64_t integer;
    bool boolean;
    char items[CONFIG_MAX_ARRAY_ITEMS][HUB_MAX_HANDLE_SUFFIX_BYTES + 1];
    uint32_t item_count;
} ConfigValue;

_Static_assert(PROFILE_MAX_FIELD_LABEL_BYTES <= HUB_MAX_HANDLE_SUFFIX_BYTES, "label longer than a config item");

_Static_assert(PROFILE_MAX_CUSTOM_FIELDS <= CONFIG_MAX_ARRAY_ITEMS, "too many profile fields for a config array");

extern const Setting CONFIG_SETTINGS[SET_COUNT];

void config_error(char error[CONFIG_MAX_ERROR_BYTES], const char *what, const char *name);
bool config_parse_uint(StrSlice text, uint64_t *out);
bool config_parse_bool(StrSlice text, bool *out);
bool config_store(const Setting *s, const ConfigValue *v, ServerConfig *c);
ErrCode config_apply_raw(const Setting *s, const char *raw, ServerConfig *config);

#endif
