// SCIM 2.0 (RFC 7643/7644) user provisioning on the admin listener (Part 21).
//
//   GET    /scim/v2/ServiceProviderConfig
//   GET    /scim/v2/Users[?filter=userName eq "x"&startIndex=1&count=50]
//   GET    /scim/v2/Users/<id>
//   POST   /scim/v2/Users          {userName, externalId, active}
//   PUT    /scim/v2/Users/<id>     {active}
//   PATCH  /scim/v2/Users/<id>     {Operations:[{op:"replace", path:"active", value:false}]}
//   DELETE /scim/v2/Users/<id>     -> deactivated (history is kept)
//
// Groups are not provisioned (Clack user groups belong to their creators).
//
// Security: only "Authorization: Bearer clack-scim-<32 hex>" whose hash
// matches [scim] token_hash is served; the token itself is never stored or
// logged. The body must fit the connection's fixed request buffer and is
// parsed with the strict JSON reader. Responses never echo request bytes.
// "Deactivated" here is the same reversible ban as the Admin Console's.

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/json.h"
#include "crypto/crypto.h"
#include "hub_internal.h"

#define SCIM_PREFIX        "/scim/v2/"
#define SCIM_TOKEN_PREFIX  "clack-scim-"
#define SCIM_MAX_TOKENS    256u
#define SCIM_PAGE_MAX      50u
#define SCIM_BODY_BYTES    (HUB_ADMIN_RESPONSE_BYTES - 512u)
#define SCIM_DENY_AUDIT_MS 60000  // At most one audit entry a minute for bad tokens.
#define SCIM_CONTENT_TYPE  "application/scim+json"

typedef enum {
    SCIM_GET,
    SCIM_POST,
    SCIM_PUT,
    SCIM_PATCH,
    SCIM_DELETE,
    SCIM_OTHER,
} ScimMethod;

typedef struct {
    ScimMethod method;
    StrSlice path;    // Without the query.
    StrSlice query;   // After '?', may be empty.
    StrSlice headers; // After the request line.
    StrSlice body;
} ScimRequest;

typedef struct {
    char text[SCIM_BODY_BYTES];
    size_t len;
    bool has_failed;
} ScimOut;

// ===========================================================================
// Request framing
// ===========================================================================

static size_t scim_header_end(const HubAdminConn *c) {
    for (size_t i = 0; i + 3u < c->request_len; i++) {
        if (memcmp(&c->request[i], "\r\n\r\n", 4) == 0) {
            return i + 4u;
        }
    }
    return 0;
}

static bool scim_ci_prefix(StrSlice s, const char *prefix) {
    size_t n = strlen(prefix);
    if (s.len < n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char a = s.ptr[i];
        char b = prefix[i];
        if (a >= 'A' && a <= 'Z') {
            a = (char)(a - 'A' + 'a');
        }
        if (b >= 'A' && b <= 'Z') {
            b = (char)(b - 'A' + 'a');
        }
        if (a != b) {
            return false;
        }
    }
    return true;
}

// The value of header `name` ("content-length:"), trimmed; empty if absent.
static StrSlice scim_header(StrSlice headers, const char *name) {
    size_t pos = 0;
    while (pos < headers.len) {
        size_t end = pos;
        while (end < headers.len && headers.ptr[end] != '\n') {
            end++;
        }
        StrSlice line = str_make(headers.ptr + pos, end - pos);
        if (scim_ci_prefix(line, name)) {
            size_t v = strlen(name);
            while (v < line.len && line.ptr[v] == ' ') {
                v++;
            }
            size_t vend = line.len;
            while (vend > v && (line.ptr[vend - 1u] == '\r' || line.ptr[vend - 1u] == ' ')) {
                vend--;
            }
            return str_make(line.ptr + v, vend - v);
        }
        pos = end + 1u;
    }
    return str_make("", 0);
}

static bool scim_parse_size(StrSlice text, size_t max, size_t *out) {
    if (text.len == 0 || text.len > 7u) {
        return false;
    }
    size_t v = 0;
    for (size_t i = 0; i < text.len; i++) {
        if (text.ptr[i] < '0' || text.ptr[i] > '9') {
            return false;
        }
        v = v * 10u + (size_t)(text.ptr[i] - '0');
    }
    if (v > max) {
        return false;
    }
    *out = v;
    return true;
}

bool hub_scim_is_request(const HubAdminConn *c) {
    StrSlice line = str_make(c->request, c->request_len);
    const char *methods[] = {"GET ", "POST ", "PUT ", "PATCH ", "DELETE "};
    for (size_t i = 0; i < sizeof(methods) / sizeof(methods[0]); i++) {
        size_t m = strlen(methods[i]);
        if (line.len > m + strlen(SCIM_PREFIX) && memcmp(line.ptr, methods[i], m) == 0 &&
            memcmp(line.ptr + m, SCIM_PREFIX, strlen(SCIM_PREFIX)) == 0) {
            return true;
        }
    }
    return false;
}

bool hub_scim_request_complete(const HubAdminConn *c) {
    size_t head = scim_header_end(c);
    if (head == 0) {
        return false;
    }
    size_t body_len = 0;
    StrSlice length = scim_header(str_make(c->request, head), "content-length:");
    if (length.len == 0) {
        return true;
    }
    // A bad or too-large length is answered (413/400) by the router at once.
    if (!scim_parse_size(length, sizeof(c->request) - head, &body_len)) {
        return true;
    }
    return c->request_len >= head + body_len;
}

static ScimMethod scim_method(StrSlice line, size_t *out_skip) {
    static const struct {
        const char *word;
        ScimMethod method;
    } map[] = {{"GET ", SCIM_GET}, {"POST ", SCIM_POST}, {"PUT ", SCIM_PUT},
               {"PATCH ", SCIM_PATCH}, {"DELETE ", SCIM_DELETE}};
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        size_t n = strlen(map[i].word);
        if (line.len > n && memcmp(line.ptr, map[i].word, n) == 0) {
            *out_skip = n;
            return map[i].method;
        }
    }
    *out_skip = 0;
    return SCIM_OTHER;
}

// false: malformed (400).
static bool scim_parse_request(const HubAdminConn *c, ScimRequest *out) {
    size_t head = scim_header_end(c);
    if (head == 0) {
        return false;
    }
    size_t line_end = 0;
    while (line_end < head && c->request[line_end] != '\r') {
        line_end++;
    }
    StrSlice line = str_make(c->request, line_end);
    size_t skip = 0;
    out->method = scim_method(line, &skip);
    size_t target_end = skip;
    while (target_end < line.len && line.ptr[target_end] != ' ') {
        target_end++;
    }
    StrSlice target = str_make(line.ptr + skip, target_end - skip);
    size_t q = 0;
    while (q < target.len && target.ptr[q] != '?') {
        q++;
    }
    out->path = str_make(target.ptr, q);
    out->query = (q < target.len) ? str_make(target.ptr + q + 1u, target.len - q - 1u) : str_make("", 0);
    out->headers = str_make(c->request + line_end, head - line_end);
    size_t body_len = 0;
    StrSlice length = scim_header(out->headers, "content-length:");
    if (length.len > 0 && (!scim_parse_size(length, c->request_len - head, &body_len))) {
        return false;
    }
    out->body = str_make(c->request + head, body_len);
    return true;
}

// ===========================================================================
// Output
// ===========================================================================

static void scim_raw(ScimOut *o, const char *text, size_t len) {
    if (o->has_failed || o->len + len >= sizeof(o->text)) {
        o->has_failed = true;
        return;
    }
    memcpy(o->text + o->len, text, len);
    o->len += len;
}

static void scim_cstr(ScimOut *o, const char *text) {
    scim_raw(o, text, strlen(text));
}

static void scim_u64(ScimOut *o, uint64_t v) {
    char tmp[24];
    int n = snprintf(tmp, sizeof(tmp), "%" PRIu64, v);
    if (n > 0) {
        scim_raw(o, tmp, (size_t)n);
    }
}

// Names and display names are validated UTF-8 already; escape for JSON.
static void scim_str(ScimOut *o, StrSlice s) {
    scim_raw(o, "\"", 1);
    for (size_t i = 0; i < s.len; i++) {
        unsigned char ch = (unsigned char)s.ptr[i];
        if (ch == '"' || ch == '\\') {
            char esc[2] = {'\\', (char)ch};
            scim_raw(o, esc, 2);
        } else if (ch >= 0x20u) {
            scim_raw(o, &s.ptr[i], 1);
        }
    }
    scim_raw(o, "\"", 1);
}

static void scim_send(HubAdminConn *c, int status, const char *reason, const ScimOut *o) {
    if (o->has_failed) {
        static const char body[] = "{\"status\":\"500\",\"detail\":\"response too large\"}";
        hub_admin_respond(c, 500, "Internal Server Error", SCIM_CONTENT_TYPE, body, sizeof(body) - 1u);
        return;
    }
    hub_admin_respond(c, status, reason, SCIM_CONTENT_TYPE, o->text, o->len);
}

static void scim_error(HubAdminConn *c, int status, const char *reason, const char *scim_type, const char *detail) {
    ScimOut o = {0};
    scim_cstr(&o, "{\"schemas\":[\"urn:ietf:params:scim:api:messages:2.0:Error\"],\"status\":\"");
    char code[8];
    snprintf(code, sizeof(code), "%d", status);
    scim_cstr(&o, code);
    scim_cstr(&o, "\"");
    if (scim_type != NULL) {
        scim_cstr(&o, ",\"scimType\":\"");
        scim_cstr(&o, scim_type);
        scim_cstr(&o, "\"");
    }
    scim_cstr(&o, ",\"detail\":");
    scim_str(&o, str_from_cstr(detail));
    scim_cstr(&o, "}");
    scim_send(c, status, reason, &o);
}

static void scim_user_json(ScimOut *o, const HubUser *u) {
    scim_cstr(o, "{\"schemas\":[\"urn:ietf:params:scim:schemas:core:2.0:User\"],\"id\":\"");
    scim_u64(o, u->id);
    scim_cstr(o, "\",\"userName\":");
    scim_str(o, str_make(u->name, u->name_len));
    if (u->profile.display_name_len > 0) {
        scim_cstr(o, ",\"displayName\":");
        scim_str(o, str_make(u->profile.display_name, u->profile.display_name_len));
    }
    scim_cstr(o, u->is_banned ? ",\"active\":false" : ",\"active\":true");
    scim_cstr(o, ",\"meta\":{\"resourceType\":\"User\",\"location\":\"/scim/v2/Users/");
    scim_u64(o, u->id);
    scim_cstr(o, "\"}}");
}

// ===========================================================================
// Authorization
// ===========================================================================

static int scim_hex(char ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    return -1;
}

static bool scim_token_ok(const Hub *hub, StrSlice auth) {
    static const char bearer[] = "Bearer " SCIM_TOKEN_PREFIX;
    size_t prefix = sizeof(bearer) - 1u;
    if (auth.len != prefix + 2u * AUTH_TOKEN_SECRET_BYTES || memcmp(auth.ptr, bearer, prefix) != 0) {
        return false;
    }
    uint8_t secret[AUTH_TOKEN_SECRET_BYTES];
    bool is_hex = true;
    for (size_t i = 0; i < AUTH_TOKEN_SECRET_BYTES; i++) {
        int hi = scim_hex(auth.ptr[prefix + 2u * i]);
        int lo = scim_hex(auth.ptr[prefix + 2u * i + 1u]);
        is_hex = is_hex && hi >= 0 && lo >= 0;
        secret[i] = (uint8_t)(((hi < 0) ? 0 : hi) << 4 | ((lo < 0) ? 0 : lo));
    }
    uint8_t hash[AUTH_SECRET_HASH_BYTES];
    auth_secret_hash(secret, hash);
    bool is_ok = is_hex && crypto_bytes_equal(hash, hub->config.scim_token_hash, sizeof(hash));
    crypto_wipe(secret, sizeof(secret));
    crypto_wipe(hash, sizeof(hash));
    return is_ok;
}

static void scim_note_denied(Hub *hub) {
    int64_t now = hub_wall_clock_ms();
    if (hub->scim_denied_audit_ms != 0 && now - hub->scim_denied_audit_ms < SCIM_DENY_AUDIT_MS) {
        return;  // Rate-limited: a scanner cannot flood the audit log.
    }
    hub->scim_denied_audit_ms = now;
    hub_audit(hub, 0, AUDIT_AUTHZ_DENIED, AUDIT_TARGET_NONE, 0, str_from_cstr("scim: bad bearer token"));
}

// ===========================================================================
// Users
// ===========================================================================

static bool scim_user_listed(const HubUser *u) {
    return !u->is_remote && !u->is_deactivated && u->guest_kind == PROTO_GUEST_NONE;
}

// "/scim/v2/Users/<id>" -> the user index, or -1.
static int32_t scim_user_from_path(const Hub *hub, StrSlice path) {
    static const char prefix[] = SCIM_PREFIX "Users/";
    size_t n = sizeof(prefix) - 1u;
    if (path.len <= n || path.len > n + 20u || memcmp(path.ptr, prefix, n) != 0) {
        return -1;
    }
    uint64_t id = 0;
    for (size_t i = n; i < path.len; i++) {
        if (path.ptr[i] < '0' || path.ptr[i] > '9' || id > (UINT64_MAX - 9u) / 10u) {
            return -1;
        }
        id = id * 10u + (uint64_t)(path.ptr[i] - '0');
    }
    int32_t index = hub_find_user_by_id(hub, id);
    return (index >= 0 && scim_user_listed(&hub->users[index])) ? index : -1;
}

// Percent-decodes one query value into out (NUL-terminated). false if bad.
static bool scim_url_decode(StrSlice in, char *out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; i < in.len; i++) {
        char ch = in.ptr[i];
        if (ch == '%') {
            if (i + 2u >= in.len) {
                return false;
            }
            int hi = scim_hex((char)(in.ptr[i + 1u] | 0x20));
            int lo = scim_hex((char)(in.ptr[i + 2u] | 0x20));
            if (hi < 0 || lo < 0) {
                return false;
            }
            ch = (char)((hi << 4) | lo);
            i += 2u;
        } else if (ch == '+') {
            ch = ' ';
        }
        if (o + 1u >= cap || ch == '\0') {
            return false;
        }
        out[o++] = ch;
    }
    out[o] = '\0';
    return true;
}

// The value of `key` in "a=1&b=2", decoded; empty when absent.
static bool scim_query_value(StrSlice query, const char *key, char *out, size_t cap) {
    out[0] = '\0';
    size_t klen = strlen(key);
    size_t pos = 0;
    while (pos < query.len) {
        size_t end = pos;
        while (end < query.len && query.ptr[end] != '&') {
            end++;
        }
        StrSlice pair = str_make(query.ptr + pos, end - pos);
        if (pair.len > klen && memcmp(pair.ptr, key, klen) == 0 && pair.ptr[klen] == '=') {
            return scim_url_decode(str_make(pair.ptr + klen + 1u, pair.len - klen - 1u), out, cap);
        }
        pos = end + 1u;
    }
    return true;
}

// filter=userName eq "alice": the only filter identity providers need.
static bool scim_filter_name(const char *filter, StrSlice *out_name) {
    *out_name = str_make("", 0);
    if (filter[0] == '\0') {
        return true;
    }
    static const char prefix[] = "username eq \"";
    StrSlice f = str_from_cstr(filter);
    if (!scim_ci_prefix(f, prefix) || f.len < sizeof(prefix) || f.ptr[f.len - 1u] != '"') {
        return false;
    }
    *out_name = str_make(f.ptr + sizeof(prefix) - 1u, f.len - sizeof(prefix));
    return true;
}

static uint32_t scim_query_u32(StrSlice query, const char *key, uint32_t fallback, uint32_t max) {
    char text[16];
    size_t v = 0;
    if (!scim_query_value(query, key, text, sizeof(text)) || !scim_parse_size(str_from_cstr(text), max, &v)) {
        return fallback;
    }
    return (uint32_t)v;
}

static bool scim_handle_from(const char *user_name, char *out, size_t cap);

// The handle a filtered userName maps to, the same way creation derives it,
// so an identity provider finds "dana@corp.com" as the account "dana".
// False when it cannot name any account (the list is then empty).
static bool scim_filter_handle(StrSlice name, char *out, size_t cap) {
    char user_name[128];
    if (name.len >= sizeof(user_name)) {
        return false;
    }
    memcpy(user_name, name.ptr, name.len);
    user_name[name.len] = '\0';
    return scim_handle_from(user_name, out, cap);
}

static void scim_list_users(Hub *hub, HubAdminConn *c, const ScimRequest *req) {
    char filter[160];
    StrSlice name = {0};
    if (!scim_query_value(req->query, "filter", filter, sizeof(filter)) || !scim_filter_name(filter, &name)) {
        scim_error(c, 400, "Bad Request", "invalidFilter", "only userName eq \"name\" is supported");
        return;
    }
    char handle[PROTO_MAX_NAME_BYTES + 1] = {0};
    bool is_filtered = name.len > 0;
    bool can_match = !is_filtered || scim_filter_handle(name, handle, sizeof(handle));
    name = str_from_cstr(handle);
    uint32_t start = scim_query_u32(req->query, "startIndex", 1u, 1000000u);
    uint32_t count = scim_query_u32(req->query, "count", SCIM_PAGE_MAX, SCIM_PAGE_MAX);
    start = (start == 0) ? 1u : start;
    ScimOut items = {0};
    uint32_t total = 0;
    uint32_t shown = 0;
    for (uint32_t i = 0; i < hub->user_count; i++) {
        const HubUser *u = &hub->users[i];
        bool matches = can_match && scim_user_listed(u) &&
                       (!is_filtered || str_equals(str_make(u->name, u->name_len), name));
        if (!matches) {
            continue;
        }
        total++;
        if (total >= start && shown < count) {
            scim_cstr(&items, (shown == 0) ? "" : ",");
            scim_user_json(&items, u);
            shown++;
        }
    }
    ScimOut o = {0};
    scim_cstr(&o, "{\"schemas\":[\"urn:ietf:params:scim:api:messages:2.0:ListResponse\"],\"totalResults\":");
    scim_u64(&o, total);
    scim_cstr(&o, ",\"startIndex\":");
    scim_u64(&o, start);
    scim_cstr(&o, ",\"itemsPerPage\":");
    scim_u64(&o, shown);
    scim_cstr(&o, ",\"Resources\":[");
    scim_raw(&o, items.text, items.len);
    o.has_failed = o.has_failed || items.has_failed;
    scim_cstr(&o, "]}");
    scim_send(c, 200, "OK", &o);
}

static void scim_send_user(HubAdminConn *c, int status, const char *reason, const HubUser *u) {
    ScimOut o = {0};
    scim_user_json(&o, u);
    scim_send(c, status, reason, &o);
}

static ErrCode scim_set_active(Hub *hub, int32_t index, bool is_active) {
    HubUser *u = &hub->users[index];
    if (u->is_banned == !is_active) {
        return ERR_OK;
    }
    ErrCode err = is_active ? hub_unban_user(hub, index) : hub_ban_user(hub, index, 0);
    if (err == ERR_OK) {
        hub_audit(hub, 0, AUDIT_SCIM_CHANGE, AUDIT_TARGET_USER, u->id,
                  str_from_cstr(is_active ? "active=true" : "active=false"));
    }
    return err;
}

// Owners are never deactivated by provisioning: a misconfigured identity
// provider must not lock everyone out of the workspace.
static bool scim_may_change(const Hub *hub, int32_t index) {
    return hub_user_role(hub, index) != PROTO_ROLE_OWNER;
}

// ===========================================================================
// Bodies
// ===========================================================================

typedef struct {
    const char *text;
    JsonToken tokens[SCIM_MAX_TOKENS];
    size_t count;
} ScimJson;

static bool scim_json_parse(StrSlice body, ScimJson *j) {
    j->text = body.ptr;
    return body.len > 0 && json_parse(body.ptr, body.len, j->tokens, SCIM_MAX_TOKENS, &j->count) == ERR_OK &&
           j->tokens[0].type == JSON_OBJECT;
}

static bool scim_json_bool(const ScimJson *j, int32_t obj, const char *key, bool *out) {
    int32_t v = json_object_find(j->text, j->tokens, j->count, obj, key);
    return v >= 0 && json_bool(j->text, &j->tokens[v], out) == ERR_OK;
}

// A Clack handle from userName ("Alice.Smith@corp.com" -> "alice.smith").
static bool scim_handle_from(const char *user_name, char *out, size_t cap) {
    size_t n = 0;
    for (size_t i = 0; user_name[i] != '\0' && user_name[i] != '@'; i++) {
        char ch = user_name[i];
        if (ch >= 'A' && ch <= 'Z') {
            ch = (char)(ch - 'A' + 'a');
        }
        if (n + 1u >= cap) {
            return false;
        }
        out[n++] = ch;
    }
    out[n] = '\0';
    return proto_user_name_is_valid(str_make(out, n));
}

static void scim_create_user(Hub *hub, HubAdminConn *c, const ScimRequest *req) {
    ScimJson *j = calloc(1, sizeof(*j));
    char user_name[128] = {0};
    char external[SDB_MAX_SSO_SUBJECT_BYTES + 1] = {0};
    char handle[PROTO_MAX_NAME_BYTES + 1] = {0};
    int32_t uname = -1;
    int32_t ext = -1;
    if (j != NULL && scim_json_parse(req->body, j)) {
        uname = json_object_find(j->text, j->tokens, j->count, 0, "userName");
        ext = json_object_find(j->text, j->tokens, j->count, 0, "externalId");
    }
    bool is_valid = uname >= 0 &&
                    json_string_decode(j->text, &j->tokens[uname], user_name, sizeof(user_name), NULL) == ERR_OK &&
                    scim_handle_from(user_name, handle, sizeof(handle)) &&
                    (ext < 0 || json_string_decode(j->text, &j->tokens[ext], external, sizeof(external), NULL) == ERR_OK);
    bool is_active = true;
    if (is_valid) {
        (void)scim_json_bool(j, 0, "active", &is_active);  // Absent: active.
    }
    free(j);
    j = NULL;
    if (!is_valid) {
        scim_error(c, 400, "Bad Request", "invalidValue", "userName must map to a valid Clack handle");
        return;
    }
    // The subject binds later OIDC sign-ins: externalId, else the userName.
    StrSlice subject = str_from_cstr((external[0] != '\0') ? external : user_name);
    int32_t index = -1;
    ErrCode err = hub_provision_external_account(hub, str_from_cstr(handle), subject, AUDIT_SCIM_CHANGE, &index);
    if (err == ERR_NAME_TAKEN || err == ERR_ALREADY_EXISTS) {
        scim_error(c, 409, "Conflict", "uniqueness", "that user already exists");
        return;
    }
    if (err != ERR_OK) {
        scim_error(c, 500, "Internal Server Error", NULL, "could not create the user");
        return;
    }
    if (!is_active) {
        (void)scim_set_active(hub, index, false);
    }
    scim_send_user(c, 201, "Created", &hub->users[index]);
}

// PATCH Operations: replace active (by path, or inside a value object).
static bool scim_patch_active(const ScimJson *j, bool *out_active) {
    int32_t ops = json_object_find(j->text, j->tokens, j->count, 0, "Operations");
    if (ops < 0 || j->tokens[ops].type != JSON_ARRAY) {
        return false;
    }
    bool has_value = false;
    for (uint32_t i = 0; i < j->tokens[ops].size; i++) {
        int32_t op = json_array_at(j->tokens, j->count, ops, i);
        if (op < 0 || j->tokens[op].type != JSON_OBJECT) {
            return false;
        }
        int32_t path = json_object_find(j->text, j->tokens, j->count, op, "path");
        int32_t value = json_object_find(j->text, j->tokens, j->count, op, "value");
        if (value < 0) {
            continue;
        }
        bool is_active_path = path >= 0 && json_string_equals(j->text, &j->tokens[path], "active");
        if (is_active_path && json_bool(j->text, &j->tokens[value], out_active) == ERR_OK) {
            has_value = true;
        } else if (path < 0 && j->tokens[value].type == JSON_OBJECT &&
                   scim_json_bool(j, value, "active", out_active)) {
            has_value = true;
        }
    }
    return has_value;
}

static void scim_update_user(Hub *hub, HubAdminConn *c, const ScimRequest *req, int32_t index) {
    ScimJson *j = calloc(1, sizeof(*j));
    bool is_active = true;
    bool has_active = false;
    if (j != NULL && scim_json_parse(req->body, j)) {
        has_active = (req->method == SCIM_PATCH) ? scim_patch_active(j, &is_active)
                                                 : scim_json_bool(j, 0, "active", &is_active);
    }
    free(j);
    j = NULL;
    if (has_active && !scim_may_change(hub, index)) {
        scim_error(c, 403, "Forbidden", NULL, "owners are not changed by provisioning");
        return;
    }
    if (has_active && scim_set_active(hub, index, is_active) != ERR_OK) {
        scim_error(c, 500, "Internal Server Error", NULL, "could not update the user");
        return;
    }
    scim_send_user(c, 200, "OK", &hub->users[index]);  // Other attributes are kept as they are.
}

static void scim_delete_user(Hub *hub, HubAdminConn *c, int32_t index) {
    if (!scim_may_change(hub, index)) {
        scim_error(c, 403, "Forbidden", NULL, "owners are not changed by provisioning");
        return;
    }
    if (scim_set_active(hub, index, false) != ERR_OK) {
        scim_error(c, 500, "Internal Server Error", NULL, "could not deactivate the user");
        return;
    }
    hub_admin_respond(c, 204, "No Content", SCIM_CONTENT_TYPE, "", 0);
}

static void scim_service_config(HubAdminConn *c) {
    static const char body[] =
        "{\"schemas\":[\"urn:ietf:params:scim:schemas:core:2.0:ServiceProviderConfig\"],"
        "\"patch\":{\"supported\":true},\"bulk\":{\"supported\":false,\"maxOperations\":0,\"maxPayloadSize\":0},"
        "\"filter\":{\"supported\":true,\"maxResults\":50},\"changePassword\":{\"supported\":false},"
        "\"sort\":{\"supported\":false},\"etag\":{\"supported\":false},"
        "\"authenticationSchemes\":[{\"type\":\"oauthbearertoken\",\"name\":\"Bearer token\","
        "\"description\":\"clack_server --scim-token\"}]}";
    hub_admin_respond(c, 200, "OK", SCIM_CONTENT_TYPE, body, sizeof(body) - 1u);
}

static void scim_dispatch(Hub *hub, HubAdminConn *c, const ScimRequest *req) {
    bool is_users = str_equals(req->path, str_from_cstr(SCIM_PREFIX "Users"));
    if (str_equals(req->path, str_from_cstr(SCIM_PREFIX "ServiceProviderConfig")) && req->method == SCIM_GET) {
        scim_service_config(c);
        return;
    }
    if (is_users && req->method == SCIM_GET) {
        scim_list_users(hub, c, req);
        return;
    }
    if (is_users && req->method == SCIM_POST) {
        scim_create_user(hub, c, req);
        return;
    }
    int32_t index = scim_user_from_path(hub, req->path);
    if (index < 0) {
        scim_error(c, 404, "Not Found", NULL, "no such resource");
        return;
    }
    switch (req->method) {
    case SCIM_GET:    scim_send_user(c, 200, "OK", &hub->users[index]); break;
    case SCIM_PUT:
    case SCIM_PATCH:  scim_update_user(hub, c, req, index); break;
    case SCIM_DELETE: scim_delete_user(hub, c, index); break;
    case SCIM_POST:
    case SCIM_OTHER:  scim_error(c, 405, "Method Not Allowed", NULL, "method not allowed"); break;
    }
}

void hub_scim_route(Hub *hub, HubAdminConn *c) {
    if (!hub->config.has_scim_token) {
        hub_admin_respond_text(c, 404, "Not Found", "not found\n");
        return;
    }
    ScimRequest req = {0};
    if (!scim_parse_request(c, &req)) {
        scim_error(c, 400, "Bad Request", NULL, "malformed request");
        return;
    }
    if (!scim_token_ok(hub, scim_header(req.headers, "authorization:"))) {
        scim_note_denied(hub);
        scim_error(c, 401, "Unauthorized", NULL, "a valid bearer token is required");
        return;
    }
    scim_dispatch(hub, c, &req);
}
