// Part 21 (protocol v19): OpenID Connect single sign-on.
//
// Flow: the client opens the provider's authorize URL in the system browser
// with a loopback redirect (http://127.0.0.1:<port>/callback), PKCE and a
// fresh nonce; it exchanges the code for an ID token at the token URL and
// sends AUTH { method SSO, nonce, id_token }. The hub verifies the token
// against the operator's JWKS file (crypto/oidc_jwt.c) and signs the account
// whose stored subject matches in, exactly as after a password.
//
// Security model:
//   * The hub makes no outbound request (no SSRF): keys come from a file,
//     re-read when it changes on disk.
//   * The nonce binds the token to this sign-in; a nonce the hub has
//     accepted recently is refused again (replay of a stolen token).
//   * With an e-mail domain allowlist, the token must carry a verified
//     e-mail in one of those domains.
//   * Accounts are matched by the provider's subject only, never by name or
//     e-mail. Unknown subjects get an account only with auto_provision on
//     (else an operator links them through SCIM).
//   * A banned account is refused like any other sign-in path.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/oidc_jwt.h"
#include "hub_internal.h"
#include "platform/plat_fs.h"

struct HubSso {
    OidcJwks *jwks;
    int64_t jwks_mtime_s;
    char seen_nonces[HUB_SSO_REPLAY_SLOTS][PROTO_MAX_SSO_NONCE_BYTES + 1];
    uint32_t seen_pos;
};

bool hub_sso_is_enabled(const Hub *hub) {
    return hub->sso != NULL && hub->sso->jwks != NULL;
}

static int64_t hub_sso_mtime(const char *path) {
    PlatStat st = {0};
    return (plat_stat(path, &st) == 0) ? (int64_t)st.st_mtime : -1;
}

static ErrCode hub_sso_read_file(const char *path, char **out, size_t *out_len) {
    FILE *f = plat_fopen(path, "rb");
    if (f == NULL) {
        return ERR_IO;
    }
    char *buf = malloc(OIDC_MAX_JWKS_BYTES + 1u);
    size_t len = (buf != NULL) ? fread(buf, 1, OIDC_MAX_JWKS_BYTES + 1u, f) : 0;
    bool is_error = ferror(f) != 0;
    fclose(f);
    if (buf == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    if (is_error || len == 0 || len > OIDC_MAX_JWKS_BYTES) {
        free(buf);
        return is_error ? ERR_IO : ERR_TOO_LARGE;
    }
    *out = buf;
    *out_len = len;
    return ERR_OK;
}

static ErrCode hub_sso_load_jwks(HubSso *sso, const char *path) {
    char *json = NULL;
    size_t len = 0;
    ErrCode err = hub_sso_read_file(path, &json, &len);
    OidcJwks *fresh = NULL;
    if (err == ERR_OK) {
        err = oidc_jwks_parse(json, len, &fresh);
    }
    free(json);
    json = NULL;
    if (err != ERR_OK) {
        return err;  // The previous key set (if any) stays in use.
    }
    oidc_jwks_free(&sso->jwks);
    sso->jwks = fresh;
    sso->jwks_mtime_s = hub_sso_mtime(path);
    LOG_INFO("sso: loaded %zu signing keys", oidc_jwks_count(fresh));
    return ERR_OK;
}

static bool hub_sso_url_is_valid(const char *url) {
    StrSlice s = str_from_cstr(url);
    bool is_https = s.len > 8u && memcmp(url, "https://", 8) == 0;
    bool is_loopback = s.len > 17u && memcmp(url, "http://127.0.0.1", 16) == 0;
    return s.len <= PROTO_MAX_SSO_URL_BYTES && (is_https || is_loopback) && !str_has_control_chars(s, false);
}

static bool hub_sso_config_is_valid(const HubSsoConfig *c) {
    return c->issuer[0] != '\0' && c->client_id[0] != '\0' && c->jwks_path[0] != '\0' &&
           hub_sso_url_is_valid(c->authorize_url) && hub_sso_url_is_valid(c->token_url);
}

ErrCode hub_sso_init(Hub *hub) {
    if (!hub->config.sso.is_enabled) {
        return ERR_OK;
    }
    if (!hub_sso_config_is_valid(&hub->config.sso)) {
        LOG_ERROR("sso: issuer, client_id, jwks_file and https authorize/token URLs are required");
        return ERR_CONFIG;
    }
    hub->sso = calloc(1, sizeof(HubSso));
    if (hub->sso == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = hub_sso_load_jwks(hub->sso, hub->config.sso.jwks_path);
    if (err != ERR_OK) {
        LOG_ERROR("sso: could not load the JWKS file: %s", err_str(err));
        hub_sso_free(hub);
        return ERR_CONFIG;
    }
    return ERR_OK;
}

void hub_sso_free(Hub *hub) {
    if (hub->sso == NULL) {
        return;
    }
    oidc_jwks_free(&hub->sso->jwks);
    crypto_wipe(hub->sso, sizeof(*hub->sso));
    free(hub->sso);
    hub->sso = NULL;
}

// ===========================================================================
// Checks
// ===========================================================================

static bool hub_sso_nonce_seen(HubSso *sso, const char *nonce) {
    for (uint32_t i = 0; i < HUB_SSO_REPLAY_SLOTS; i++) {
        if (sso->seen_nonces[i][0] != '\0' && strcmp(sso->seen_nonces[i], nonce) == 0) {
            return true;
        }
    }
    return false;
}

static void hub_sso_remember_nonce(HubSso *sso, const char *nonce) {
    snprintf(sso->seen_nonces[sso->seen_pos], sizeof(sso->seen_nonces[0]), "%s", nonce);
    sso->seen_pos = (sso->seen_pos + 1u) % HUB_SSO_REPLAY_SLOTS;
}

static bool hub_sso_domain_allowed(const HubSsoConfig *c, const OidcClaims *claims) {
    if (c->allowed_domain_count == 0) {
        return true;
    }
    const char *at = strrchr(claims->email, '@');
    if (!claims->is_email_verified || at == NULL) {
        return false;
    }
    for (uint32_t i = 0; i < c->allowed_domain_count; i++) {
        if (strcmp(at + 1, c->allowed_domains[i]) == 0) {  // Case as configured (IdPs lower-case).
            return true;
        }
    }
    return false;
}

static ErrCode hub_sso_verify(Hub *hub, const Packet *p, OidcClaims *out_claims) {
    HubSso *sso = hub->sso;
    if (hub_sso_mtime(hub->config.sso.jwks_path) != sso->jwks_mtime_s) {
        (void)hub_sso_load_jwks(sso, hub->config.sso.jwks_path);  // Key rotation at the provider.
    }
    char nonce[PROTO_MAX_SSO_NONCE_BYTES + 1];
    StrSlice n = p->data.auth.sso_nonce;
    if (n.len == 0 || n.len > PROTO_MAX_SSO_NONCE_BYTES) {
        return ERR_AUTH_FAILED;
    }
    memcpy(nonce, n.ptr, n.len);
    nonce[n.len] = '\0';
    if (hub_sso_nonce_seen(sso, nonce)) {
        return ERR_AUTH_FAILED;
    }
    OidcExpect expect = {
        .issuer = hub->config.sso.issuer,
        .client_id = hub->config.sso.client_id,
        .nonce = nonce,
        .now_s = hub_wall_clock_ms() / 1000,
    };
    ByteSlice token = p->data.auth.id_token;
    ErrCode err = oidc_jwt_verify(sso->jwks, (const char *)token.ptr, token.len, &expect, out_claims);
    if (err == ERR_OK && !hub_sso_domain_allowed(&hub->config.sso, out_claims)) {
        err = ERR_FORBIDDEN;
    }
    if (err == ERR_OK) {
        hub_sso_remember_nonce(sso, nonce);
    }
    return err;
}

// ===========================================================================
// Accounts
// ===========================================================================

ErrCode hub_provision_external_account(Hub *hub, StrSlice name, StrSlice subject, AuditAction action,
                                       int32_t *out_index) {
    if (!proto_user_name_is_valid(name) || subject.len == 0 || subject.len > SDB_MAX_SSO_SUBJECT_BYTES) {
        return ERR_INVALID_ARG;
    }
    if (hub_find_user_by_name(hub, name) >= 0 || hub_user_group_name_taken(hub, name)) {
        return ERR_NAME_TAKEN;
    }
    if (hub->user_count >= HUB_MAX_USERS) {
        return ERR_LIMIT_REACHED;
    }
    uint8_t unusable[SDB_TOKEN_HASH_BYTES];
    crypto_random_bytes(unusable, sizeof(unusable));
    int64_t now = hub_wall_clock_ms();
    uint64_t id = 0;
    ErrCode err = sdb_begin(hub->db);
    if (err == ERR_OK) {
        err = sdb_insert_user(hub->db, name, unusable, NULL, now, &id);  // No password: SSO only.
    }
    if (err == ERR_OK) {
        err = sdb_set_user_sso_subject(hub->db, id, subject);
    }
    err = (err == ERR_OK) ? sdb_commit(hub->db) : err;
    if (err != ERR_OK) {
        sdb_rollback(hub->db);
        return err;
    }
    err = hub_append_user(hub, id, name, unusable, out_index);
    if (err != ERR_OK) {
        return err;
    }
    HubUser *user = &hub->users[*out_index];
    user->is_sso = true;
    user->profile.revision = 1;
    user->global_id = hub_global_user_id(hub->identity.public_key, id);
    hub_note_new_account(hub, *out_index);
    int32_t general = hub_find_channel_by_name(hub, str_from_cstr(HUB_DEFAULT_CHANNEL));
    if (general >= 0 && sdb_insert_member(hub->db, hub->channels[general].id, id, now) == ERR_OK) {
        hub_set_membership(hub, general, *out_index, true);
    }
    Packet announce = hub_user_packet(user);
    hub_broadcast_about(hub, *out_index, &announce);
    hub_audit(hub, 0, action, AUDIT_TARGET_USER, id, str_make("provisioned", 11));
    return ERR_OK;
}

static ErrCode hub_sso_account(Hub *hub, const Packet *p, const OidcClaims *claims, int32_t *out_index) {
    bool found = false;
    uint64_t user_id = 0;
    ErrCode err = sdb_find_user_by_sso_subject(hub->db, str_from_cstr(claims->subject), &found, &user_id);
    if (err != ERR_OK) {
        return ERR_AUTH_FAILED;
    }
    if (!found) {
        return hub->config.sso.auto_provision
                   ? hub_provision_external_account(hub, p->data.auth.name, str_from_cstr(claims->subject),
                                                    AUDIT_SSO_PROVISIONED, out_index)
                   : ERR_AUTH_FAILED;
    }
    int32_t index = hub_find_user_by_id(hub, user_id);
    if (index < 0 || hub->users[index].is_deactivated || hub->users[index].is_remote) {
        return ERR_AUTH_FAILED;
    }
    if (hub->users[index].is_banned) {
        return ERR_ACCOUNT_DISABLED;
    }
    *out_index = index;
    return ERR_OK;
}

ErrCode hub_sso_start(Hub *hub, HubConn *conn, const Packet *p) {
    if (!hub_sso_is_enabled(hub)) {
        return ERR_AUTH_FAILED;
    }
    OidcClaims claims = {0};
    ErrCode err = hub_sso_verify(hub, p, &claims);
    int32_t index = -1;
    if (err == ERR_OK) {
        err = hub_sso_account(hub, p, &claims, &index);
    }
    if (err == ERR_OK) {
        hub_audit(hub, hub->users[index].id, AUDIT_SSO_SIGN_IN, AUDIT_TARGET_USER, hub->users[index].id,
                  str_make("", 0));
        hub_accept_with_password(hub, conn, index);  // Multi-factor is the provider's job.
    }
    crypto_wipe(&claims, sizeof(claims));
    return err;  // A refusal is sent by hub_handle_auth.
}
