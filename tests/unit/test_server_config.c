#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hub/config/config.h"
#include "platform/plat_fs.h"
#include "test_util.h"

static ErrCode toml(const char *text, ServerConfig *c) {
    char error[CONFIG_MAX_ERROR_BYTES] = {0};
    server_config_defaults(c);
    return server_config_apply_toml(str_from_cstr(text), c, error);
}

static void test_defaults_are_safe(void) {
    ServerConfig c;
    server_config_defaults(&c);
    CHECK(c.live.registration == PROTO_REGISTRATION_INVITE_ONLY);
    CHECK(!c.has_admin_listener);
    CHECK(c.port == CONFIG_DEFAULT_PORT);
    CHECK(c.live.tls_cert_path[0] == '\0');
    CHECK(strcmp(c.workspace_name, "Clack") == 0);
    CHECK(c.log_format == LOG_FORMAT_TEXT);
}

static void test_valid_file(void) {
    const char *text =
        "# Example\n"
        "[server]\n"
        "bind = \"[::]\"   # dual-stack\n"
        "port = 7300\n"
        "\n"
        "[workspace]\n"
        "name = \"Acme \\\"Corp\\\"\"\n"
        "registration = \"open\"\n"
        "member_invites = true\n"
        "handle_suffixes = [\".acme\", '-ops']\n"
        "[admin]\n"
        "port = 9300\n"
        "[tls]\n"
        "cert = '/etc/clack/fullchain.pem'\n"
        "key = \"/etc/clack/privkey.pem\"\n"
        "[storage]\n"
        "db = \"/var/lib/clack/clack-server.db\"\n"
        "max_segment_bytes = 1048576\n"
        "[limits]\n"
        "rate_burst = 50\r\n"
        "register_per_sec = 3\n"
        "[log]\n"
        "level = \"warn\"\n"
        "format = \"json\"\n";
    ServerConfig c;
    CHECK(toml(text, &c) == ERR_OK);
    CHECK(strcmp(c.bind_host, "::") == 0 && c.port == 7300);
    CHECK(strcmp(c.workspace_name, "Acme \"Corp\"") == 0);
    CHECK(c.live.registration == PROTO_REGISTRATION_OPEN && c.live.allow_member_invites);
    CHECK(c.live.handle_suffix_count == 2 && strcmp(c.live.handle_suffixes[1], "-ops") == 0);
    CHECK(c.has_admin_listener && c.admin_port == 9300);
    CHECK(strcmp(c.live.tls_cert_path, "/etc/clack/fullchain.pem") == 0);
    CHECK(c.max_segment_bytes == 1048576u && c.live.user_rate.burst == 50u);
    CHECK(c.live.register_rate.per_second == 3u && c.log_level == LOG_LEVEL_WARN);
    CHECK(c.log_format == LOG_FORMAT_JSON);
}

static void test_rejects_hostile_or_mistyped(void) {
    ServerConfig c;
    const char *bad[] = {
        "[server]\nprot = 7200\n",
        "[sever]\nport = 7200\n",
        "port = 7200\n",
        "[server]\nport = 7200\nport = 7201\n",
        "[server]\n[server]\n",
        "[server]\nport = \"7200\"\n",
        "[server]\nport = 70000\n",
        "[server]\nport = -1\n",
        "[server]\nport = 0x1C20\n",
        "[server]\nport = 7200 extra\n",
        "[server]\nbind = \"a/b\"\n",
        "[server]\nbind = \"unterminated\n",
        "[workspace]\nregistration = \"anyone\"\n",
        "[workspace]\nmember_invites = yes\n",
        "[workspace]\nname = \"bad\\x\"\n",
        "[workspace]\nname = \"\"\n",
        "[workspace]\nhandle_suffixes = [\"a\", \"b\", \"c\", \"d\", \"e\", \"f\", \"g\", \"h\", \"i\"]\n",
        "[workspace]\nhandle_suffixes = [\"../x\"]\n",
        "[storage]\nmax_segment_bytes = 12\n",
        "[limits]\nrate_burst = 0\n",
        "[log]\nlevel = \"loud\"\n",
        "[log]\nformat = \"xml\"\n",
        "[[server]]\n",
        "[server]\nport = 99999999999999999999999\n",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        ErrCode err = toml(bad[i], &c);
        if (err != ERR_CONFIG) {
            fprintf(stderr, "    accepted case %zu\n", i);
        }
        CHECK(err == ERR_CONFIG);
    }
    CHECK(toml("[workspace]\nname = \"\xff\xfe\"\n", &c) == ERR_CONFIG);
    CHECK(toml("[workspace]\nname = \"a\x01" "b\"\n", &c) == ERR_CONFIG);
    char long_line[CONFIG_MAX_LINE_BYTES + 64];
    memset(long_line, '#', sizeof(long_line) - 1);
    long_line[sizeof(long_line) - 1] = '\0';
    CHECK(toml(long_line, &c) == ERR_CONFIG);
    size_t big = CONFIG_MAX_FILE_BYTES + 2u;
    char *huge = malloc(big);
    CHECK(huge != NULL);
    if (huge != NULL) {
        memset(huge, '\n', big - 1);
        huge[big - 1] = '\0';
        CHECK(toml(huge, &c) == ERR_CONFIG);
        free(huge);
    }
}

static void test_error_never_echoes_values(void) {
    ServerConfig c;
    server_config_defaults(&c);
    char error[CONFIG_MAX_ERROR_BYTES] = {0};
    const char *text = "[tls]\nkey = \"/secret/SHOULD_NOT_APPEAR\x01\"\n";
    CHECK(server_config_apply_toml(str_from_cstr(text), &c, error) == ERR_CONFIG);
    CHECK(strstr(error, "SHOULD_NOT_APPEAR") == NULL);
    CHECK(strstr(error, "line 2") != NULL);
}

static void test_setenv(const char *k, const char *v) {
#if defined(_WIN32)
    (void)_putenv_s(k, v);
#else
    setenv(k, v, 1);
#endif
}

static void test_unsetenv(const char *k) {
#if defined(_WIN32)
    (void)_putenv_s(k, "");
#else
    unsetenv(k);
#endif
}

static void test_precedence(void) {
    const char *tmp = getenv("TMPDIR");
    if (tmp == NULL || tmp[0] == '\0') {
        tmp = getenv("TEMP");
    }
    if (tmp == NULL || tmp[0] == '\0') {
        tmp = "/tmp";
    }
    char dir[256];
    snprintf(dir, sizeof(dir), "%s/clack-config-test-%u", tmp, (unsigned)rand());
    CHECK(plat_mkdir_private(dir) == 0);
    char path[300];
    snprintf(path, sizeof(path), "%s/clack-server.toml", dir);
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    if (f == NULL) {
        return;
    }
    fputs("[server]\nport = 7001\n[workspace]\nname = \"From TOML\"\nregistration = \"closed\"\n"
          "[limits]\nrate_burst = 11\n",
          f);
    fclose(f);
    test_setenv("CLACK_PORT", "7002");
    test_setenv("CLACK_WORKSPACE_NAME", "From Env");
    char *argv[] = {"--port", "7003", "--local"};
    ServerConfigSource source = {.argc = 3, .argv = argv, .toml_path = path};
    ServerConfig c;
    char error[CONFIG_MAX_ERROR_BYTES] = {0};
    CHECK(server_config_load(&source, &c, error) == ERR_OK);
    CHECK(c.port == 7003);
    CHECK(strcmp(c.workspace_name, "From Env") == 0);
    CHECK(c.live.registration == PROTO_REGISTRATION_CLOSED);
    CHECK(c.live.user_rate.burst == 11u && c.is_loopback_only);

    test_setenv("CLACK_PORT", "seven");
    CHECK(server_config_load(&source, &c, error) == ERR_CONFIG);
    test_setenv("CLACK_PORT", "");
    test_setenv("CLACK_REGISTRATION", "");
    ServerConfigSource no_flags = {.argc = 0, .argv = NULL, .toml_path = path};
    CHECK(server_config_load(&no_flags, &c, error) == ERR_OK);
    CHECK(c.port == 7001 && c.live.registration == PROTO_REGISTRATION_CLOSED);
    test_unsetenv("CLACK_REGISTRATION");
    test_unsetenv("CLACK_PORT");
    test_unsetenv("CLACK_WORKSPACE_NAME");

    char *bad_flag[] = {"--prot", "1"};
    ServerConfigSource bad = {.argc = 2, .argv = bad_flag, .toml_path = NULL};
    CHECK(server_config_load(&bad, &c, error) == ERR_CONFIG);
    char *half_tls[] = {"--tls-cert", "/x.pem"};
    ServerConfigSource half = {.argc = 2, .argv = half_tls, .toml_path = NULL};
    CHECK(server_config_load(&half, &c, error) == ERR_CONFIG);
    ServerConfigSource missing = {.argc = 0, .argv = NULL, .toml_path = "/nonexistent/clack.toml"};
    CHECK(server_config_load(&missing, &c, error) == ERR_CONFIG);
    unlink(path);
    rmdir(dir);
}

static void test_reload_returns_live_settings(void) {
    char *argv[] = {"--registration", "open", "--rate-burst", "77"};
    ServerConfigSource source = {.argc = 4, .argv = argv, .toml_path = NULL};
    HubLiveSettings live = {0};
    CHECK(server_config_reload(&source, &live) == ERR_OK);
    CHECK(live.registration == PROTO_REGISTRATION_OPEN && live.user_rate.burst == 77u);
    char *bad[] = {"--registration", "wide-open"};
    ServerConfigSource bad_source = {.argc = 2, .argv = bad, .toml_path = NULL};
    HubLiveSettings untouched = live;
    CHECK(server_config_reload(&bad_source, &untouched) == ERR_CONFIG);
    CHECK(untouched.registration == PROTO_REGISTRATION_OPEN);
}

static void test_invite_option_parsers(void) {
    uint64_t ms = 1;
    CHECK(server_config_parse_duration_ms(str_from_cstr("24h"), &ms) && ms == 86400000ull);
    CHECK(server_config_parse_duration_ms(str_from_cstr("7d"), &ms) && ms == 7ull * 86400000ull);
    CHECK(server_config_parse_duration_ms(str_from_cstr("never"), &ms) && ms == 0);
    CHECK(server_config_parse_duration_ms(str_from_cstr("30m"), &ms) && ms == 1800000ull);
    CHECK(!server_config_parse_duration_ms(str_from_cstr("0h"), &ms));
    CHECK(!server_config_parse_duration_ms(str_from_cstr("400d"), &ms));
    CHECK(!server_config_parse_duration_ms(str_from_cstr("99999999999999999d"), &ms));
    CHECK(!server_config_parse_duration_ms(str_from_cstr("7w"), &ms));
    CHECK(!server_config_parse_duration_ms(str_from_cstr("h"), &ms));
    uint32_t uses = 5;
    CHECK(server_config_parse_max_uses(str_from_cstr("1"), &uses) && uses == 1);
    CHECK(server_config_parse_max_uses(str_from_cstr("10"), &uses) && uses == 10);
    CHECK(server_config_parse_max_uses(str_from_cstr("unlimited"), &uses) && uses == 0);
    CHECK(!server_config_parse_max_uses(str_from_cstr("0"), &uses));
    CHECK(!server_config_parse_max_uses(str_from_cstr("100001"), &uses));
    CHECK(!server_config_parse_max_uses(str_from_cstr("-1"), &uses));
}

static void test_hub_config_view(void) {
    ServerConfig c;
    server_config_defaults(&c);
    HubConfig h = {0};
    server_config_to_hub(&c, &h);
    CHECK(h.bind_host == NULL && h.admin_host == NULL);
    CHECK(h.db_path == c.db_path && h.live.registration == PROTO_REGISTRATION_INVITE_ONLY);
}

static void test_shipped_example(void) {
    ServerConfigSource source = {.argc = 0, .argv = NULL, .toml_path = CLACK_DEPLOY_DIR "/clack-server.toml.example"};
    ServerConfig c;
    char error[CONFIG_MAX_ERROR_BYTES] = {0};
    CHECK(server_config_load(&source, &c, error) == ERR_OK);
    CHECK(c.live.registration == PROTO_REGISTRATION_INVITE_ONLY);
    CHECK(!c.live.allow_member_invites && c.live.tls_cert_path[0] == '\0');
    CHECK(c.has_admin_listener && strcmp(c.admin_host, "127.0.0.1") == 0);
    CHECK(strcmp(c.bind_host, "::") == 0 && c.port == CONFIG_DEFAULT_PORT);
}

static void test_webhook_settings(void) {
    ServerConfig c;
    CHECK(toml("[server]\n", &c) == ERR_OK && !c.has_webhook_listener);
    CHECK(toml("[webhooks]\nenabled = true\npublic_url = \"https://chat.example.com/\"\n", &c) == ERR_OK);
    CHECK(c.has_webhook_listener && c.webhook_port == CONFIG_DEFAULT_WEBHOOK_PORT);
    CHECK(strcmp(c.webhook_public_url, "https://chat.example.com") == 0);
    CHECK(toml("[webhooks]\nport = 9400\n", &c) == ERR_OK && c.has_webhook_listener && c.webhook_port == 9400);
    CHECK(toml("[webhooks]\npublic_url = \"ftp://x\"\n", &c) != ERR_OK);
    CHECK(toml("[webhooks]\npublic_url = \"https://a b\"\n", &c) != ERR_OK);
    CHECK(toml("[webhooks]\nsecret = \"x\"\n", &c) != ERR_OK);
}

static void test_federation_peers(void) {
    const char *key_a = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
    char text[1024];
    snprintf(text, sizeof(text),
             "[federation]\nlabel = \"acme\"\n"
             "peers = \"globex, 127.0.0.1, 7300, %s, shared-eng; initech,,,%s,partners\"\n",
             key_a, key_a);
    ServerConfig c;
    CHECK(toml(text, &c) == ERR_OK);
    CHECK(strcmp(c.fed_label, "acme") == 0 && c.fed_peer_count == 2);
    CHECK(strcmp(c.fed_peers[0].label, "globex") == 0 && strcmp(c.fed_peers[0].host, "127.0.0.1") == 0);
    CHECK(c.fed_peers[0].port == 7300 && c.fed_peers[0].identity[1] == 0x11 && c.fed_peers[0].identity[31] == 0xff);
    CHECK(strcmp(c.fed_peers[0].channel, "shared-eng") == 0);
    CHECK(c.fed_peers[1].host[0] == '\0' && c.fed_peers[1].port == 0);
    HubConfig h;
    server_config_to_hub(&c, &h);
    CHECK(h.fed_peer_count == 2 && strcmp(h.fed_label, "acme") == 0 && h.fed_peers[1].identity[0] == 0x00);

    const char *bad[] = {
        "peers = \"globex,bad host!,7300,KEY,ch\"",
        "peers = \"globex,127.0.0.1,0,KEY,ch\"",
        "peers = \"globex,127.0.0.1,70000,KEY,ch\"",
        "peers = \"Globex,127.0.0.1,7300,KEY,ch\"",
        "peers = \"globex,127.0.0.1,7300,abcd,ch\"",
        "peers = \"globex,127.0.0.1,7300,KEY,ch,extra\"",
        "peers = \"globex,,,KEY,ch; globex,,,KEY,ch2\"",
        "peers = \"a,,,KEY,c; b,,,KEY,c; d,,,KEY,c; e,,,KEY,c; f,,,KEY,c\"",
        "label = \"no_underscores\"",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        char line[512];
        char expanded[512];
        size_t out = 0;
        for (const char *p = bad[i]; *p != '\0' && out + 65u < sizeof(expanded); p++) {
            if (strncmp(p, "KEY", 3) == 0) {
                memcpy(&expanded[out], key_a, 64);
                out += 64u;
                p += 2;
            } else {
                expanded[out++] = *p;
            }
        }
        expanded[out] = '\0';
        int written = snprintf(line, sizeof(line), "[federation]\n%s\n", expanded);
        CHECK(written > 0 && (size_t)written < sizeof(line));
        CHECK(toml(line, &c) == ERR_CONFIG);
    }
}

static void test_part21_sections(void) {
    ServerConfig c;
    const char *text =
        "[compliance]\nlegal_hold = true\n"
        "[sso]\nenabled = true\nissuer = \"https://idp.example.com\"\nclient_id = \"clack\"\n"
        "allowed_domains = \"example.com,corp.example.org\"\nauto_provision = true\n"
        "[scim]\ntoken_hash = \"8bfeade44eb80d88f31b95c8729bc1d540b855117bd4ba56cebe1821d50f8102\"\n";
    CHECK(toml(text, &c) == ERR_OK);
    CHECK((c.compliance_flags & PROTO_COMPLIANCE_LEGAL_HOLD) != 0);
    CHECK((c.compliance_flags & PROTO_COMPLIANCE_EKM) == 0);
    CHECK(c.sso.is_enabled && c.sso.auto_provision);
    CHECK(c.sso.allowed_domain_count == 2);
    CHECK(c.has_scim_token && c.scim_token_hash[0] == 0x8b);
    CHECK(toml("[scim]\ntoken_hash = \"00\"\n[scim]\n", &c) == ERR_CONFIG);
    CHECK(toml("[sso]\nenabled = true\n[sso]\n", &c) == ERR_CONFIG);
    CHECK(toml("[sso]\nallowed_domains = \"Exa mple.com\"\n", &c) == ERR_CONFIG);
    CHECK(toml("[scim]\ntoken_hash = \"not-hex\"\n", &c) == ERR_CONFIG);
}

static void test_saml_section(void) {
    ServerConfig c;
    CHECK(toml("[sso]\nenabled = true\n", &c) == ERR_OK);
    CHECK(c.sso.protocol == HUB_SSO_OIDC && c.saml_port == CONFIG_DEFAULT_SAML_PORT);
    const char *text = "[sso]\nprotocol = \"saml\"\n[saml]\nidp_url = \"https://idp.example.com/sso?t=1\"\n"
                       "certificate_file = \"/etc/clack/idp.pem\"\npublic_url = \"https://chat.example.com//\"\n"
                       "bind = \"127.0.0.1\"\nport = 9555\n";
    CHECK(toml(text, &c) == ERR_OK);
    CHECK(c.sso.protocol == HUB_SSO_SAML);
    CHECK(strcmp(c.sso.saml.idp_url, "https://idp.example.com/sso?t=1") == 0);
    CHECK(strcmp(c.sso.saml.certificate_path, "/etc/clack/idp.pem") == 0);
    CHECK(strcmp(c.sso.saml.public_url, "https://chat.example.com") == 0);
    HubConfig hub = {0};
    server_config_to_hub(&c, &hub);
    CHECK(hub.saml_port == 9555u && strcmp(hub.saml_host, "127.0.0.1") == 0);
    CHECK(hub.sso.protocol == HUB_SSO_SAML);
    CHECK(toml("[sso]\nprotocol = \"ldap\"\n", &c) == ERR_CONFIG);
    CHECK(toml("[saml]\npublic_url = \"chat.example.com\"\n", &c) == ERR_CONFIG);
    CHECK(toml("[saml]\nport = 70000\n", &c) == ERR_CONFIG);
}

int main(void) {
    RUN_TEST(test_defaults_are_safe);
    RUN_TEST(test_valid_file);
    RUN_TEST(test_rejects_hostile_or_mistyped);
    RUN_TEST(test_error_never_echoes_values);
    RUN_TEST(test_precedence);
    RUN_TEST(test_reload_returns_live_settings);
    RUN_TEST(test_invite_option_parsers);
    RUN_TEST(test_hub_config_view);
    RUN_TEST(test_shipped_example);
    RUN_TEST(test_federation_peers);
    RUN_TEST(test_webhook_settings);
    RUN_TEST(test_part21_sections);
    RUN_TEST(test_saml_section);
    return test_finish("server_config");
}
