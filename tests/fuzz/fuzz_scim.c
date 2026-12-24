#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/auth.h"
#include "crypto/crypto.h"
#include "enterprise/admin_api.h"
#include "test_tmpdir.h"
#include "hub/hub.h"
#include "hub/hub_ctx.h"
#include "ops/hub_http.h"

#define FUZZ_SCIM_RAW_FLAG   0x80u
#define FUZZ_SCIM_SELECT     0x3Fu
#define FUZZ_SCIM_PATH_BYTES 96u
#define FUZZ_SCIM_SEED_NAME  "fuzzseed"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

typedef struct {
    Hub *hub;
    char dir[TEST_TMP_PATH_BYTES];
    char bearer[96];
    uint64_t seed_id;
    bool is_ready;
    bool has_failed;
} FuzzScim;

static FuzzScim g_scim;
static HubHttpConn g_conn;
static char g_request[HUB_ADMIN_REQUEST_BYTES];

static void fuzz_scim_shutdown(void) {
    hub_destroy(&g_scim.hub);
    test_tmp_remove_dir(g_scim.dir);
}

static void fuzz_scim_make_token(uint8_t hash[AUTH_SECRET_HASH_BYTES]) {
    uint8_t secret[AUTH_TOKEN_SECRET_BYTES];
    crypto_random_bytes(secret, sizeof(secret));
    int n = snprintf(g_scim.bearer, sizeof(g_scim.bearer), "Bearer clack-scim-");
    for (size_t i = 0; i < sizeof(secret) && n > 0; i++) {
        n += snprintf(&g_scim.bearer[n], sizeof(g_scim.bearer) - (size_t)n, "%02x", secret[i]);
    }
    auth_secret_hash(secret, hash);
    crypto_wipe(secret, sizeof(secret));
}

static bool fuzz_scim_start(void) {
    log_set_level(LOG_LEVEL_ERROR);
    if (!test_tmp_make_dir("scim", g_scim.dir)) {
        return false;
    }
    HubConfig config = {0};
    config.is_loopback_only = true;
    config.db_path = ":memory:";
    config.blob_dir = g_scim.dir;
    config.password_cost = AUTH_COST_MIN;
    config.live.user_rate.burst = 1000;
    config.live.user_rate.per_second = 1000;
    config.live.register_rate.burst = 1000;
    config.live.register_rate.per_second = 1000;
    config.has_scim_token = true;
    fuzz_scim_make_token(config.scim_token_hash);
    if (hub_create(&config, &g_scim.hub) != ERR_OK) {
        return false;
    }
    atexit(fuzz_scim_shutdown);
    int32_t index = -1;
    StrSlice seed = str_from_cstr(FUZZ_SCIM_SEED_NAME);
    if (hub_provision_external_account(g_scim.hub, seed, seed, AUDIT_SCIM_CHANGE, &index) != ERR_OK) {
        return false;
    }
    g_scim.seed_id = g_scim.hub->users[index].id;
    return true;
}

static const char *fuzz_scim_method(uint8_t select) {
    static const char *const methods[8] = {"GET", "POST", "PUT", "PATCH", "DELETE", "GET", "POST", "PATCH"};
    return methods[select & 7u];
}

static void fuzz_scim_path(uint8_t select, char out[FUZZ_SCIM_PATH_BYTES]) {
    const Hub *hub = g_scim.hub;
    uint64_t last_id = hub->users[hub->user_count - 1u].id;
    switch ((select >> 3) & 7u) {
    case 0: snprintf(out, FUZZ_SCIM_PATH_BYTES, "/scim/v2/Users"); break;
    case 1: snprintf(out, FUZZ_SCIM_PATH_BYTES, "/scim/v2/Users/%" PRIu64, g_scim.seed_id); break;
    case 2: snprintf(out, FUZZ_SCIM_PATH_BYTES, "/scim/v2/Users/%" PRIu64, last_id); break;
    case 3: snprintf(out, FUZZ_SCIM_PATH_BYTES, "/scim/v2/ServiceProviderConfig"); break;
    case 4: snprintf(out, FUZZ_SCIM_PATH_BYTES, "/scim/v2/Users/0"); break;
    case 5: snprintf(out, FUZZ_SCIM_PATH_BYTES, "/scim/v2/Users/99999999999999999999"); break;
    case 6: snprintf(out, FUZZ_SCIM_PATH_BYTES, "/scim/v2/Groups"); break;
    default: snprintf(out, FUZZ_SCIM_PATH_BYTES, "/scim/v2/Users/%" PRIu64 "/x", last_id); break;
    }
}

static bool fuzz_scim_build(uint8_t select, StrSlice query, StrSlice body) {
    if (query.len > g_conn.request_cap || body.len > g_conn.request_cap) {
        return false;
    }
    char path[FUZZ_SCIM_PATH_BYTES];
    fuzz_scim_path(select, path);
    int n = snprintf(g_conn.request, g_conn.request_cap,
                     "%s %s%s%.*s HTTP/1.1\r\nHost: hub\r\nAuthorization: %s\r\n"
                     "Content-Type: application/scim+json\r\nContent-Length: %zu\r\n\r\n",
                     fuzz_scim_method(select), path, (query.len > 0) ? "?" : "", (int)query.len, query.ptr,
                     g_scim.bearer, body.len);
    if (n <= 0 || (size_t)n + body.len > g_conn.request_cap) {
        return false;
    }
    if (body.len > 0) {
        memcpy(&g_conn.request[n], body.ptr, body.len);
    }
    g_conn.request_len = (size_t)n + body.len;
    return true;
}

static bool fuzz_scim_split(const uint8_t *data, size_t size) {
    StrSlice rest = str_make((const char *)data + 1, size - 1u);
    size_t cut = 0;
    while (cut < rest.len && rest.ptr[cut] != '\n') {
        cut++;
    }
    StrSlice query = str_make(rest.ptr, cut);
    StrSlice body = (cut < rest.len) ? str_make(rest.ptr + cut + 1u, rest.len - cut - 1u) : str_make("", 0);
    return fuzz_scim_build(data[0] & FUZZ_SCIM_SELECT, query, body);
}

static bool fuzz_scim_load(const uint8_t *data, size_t size) {
    g_conn = (HubHttpConn){.fd = -1, .request = g_request, .request_cap = sizeof(g_request)};
    if ((data[0] & FUZZ_SCIM_RAW_FLAG) == 0) {
        return fuzz_scim_split(data, size);
    }
    if (size - 1u > g_conn.request_cap) {
        return false;
    }
    memcpy(g_conn.request, data + 1, size - 1u);
    g_conn.request_len = size - 1u;
    return true;
}

static int fuzz_scim_status(void) {
    static const char prefix[] = "HTTP/1.1 ";
    size_t n = sizeof(prefix) - 1u;
    if (!g_conn.is_responding || g_conn.response_len < n + 3u || g_conn.response_len > sizeof(g_conn.response) ||
        memcmp(g_conn.response, prefix, n) != 0) {
        return -1;
    }
    int status = 0;
    for (size_t i = n; i < n + 3u; i++) {
        char ch = g_conn.response[i];
        if (ch < '0' || ch > '9') {
            return -1;
        }
        status = status * 10 + (ch - '0');
    }
    return status;
}

static void fuzz_scim_check(bool is_raw) {
    int status = fuzz_scim_status();
    if (status < 200 || status > 599) {
        __builtin_trap();
    }
    if (is_raw && status != 400 && status != 401) {
        __builtin_trap();
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!g_scim.is_ready && !g_scim.has_failed) {
        g_scim.is_ready = fuzz_scim_start();
        g_scim.has_failed = !g_scim.is_ready;
    }
    if (!g_scim.is_ready) {
        __builtin_trap();
    }
    if (size == 0 || !fuzz_scim_load(data, size)) {
        return 0;
    }
    bool is_raw = (data[0] & FUZZ_SCIM_RAW_FLAG) != 0;
    (void)hub_http_request_complete(&g_conn);
    if (!hub_scim_is_request(&g_conn)) {
        return 0;
    }
    hub_scim_route(g_scim.hub, &g_conn);
    fuzz_scim_check(is_raw);
    return 0;
}
