#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "crypto/bot_auth.h"
#include "crypto/crypto.h"
#include "enterprise/moderation_api.h"
#include "features/apps/apps_internal.h"
#include "features/apps/db_apps.h"
#include "features/apps/slack_payload.h"
#include "features/channels/channels_api.h"

#define HOOK_LINE_PREFIX "POST /hooks/"

_Static_assert(HUB_MAX_PUBLIC_URL_BYTES + sizeof("/hooks/") - 1u + BOT_HOOK_SECRET_CHARS <=
                   PROTO_MAX_ADMIN_TEXT_BYTES,
               "a webhook URL fits an admin result");
_Static_assert(HUB_HOOKS_REQUEST_BYTES <= SLACK_MAX_PAYLOAD_BYTES, "every accepted request can be parsed");

ErrCode hub_hooks_open(Hub *hub) {
    if (!hub->config.has_webhook_listener) {
        return ERR_OK;
    }
    HubHttpSpec spec = {
        .host = hub->config.webhook_host,
        .port = hub->config.webhook_port,
        .max_conns = HUB_HOOKS_MAX_CONNS,
        .request_cap = HUB_HOOKS_REQUEST_BYTES,
        .timeout_ms = HUB_HOOKS_TIMEOUT_MS,
        .is_complete = hub_http_request_complete,
        .route = hub_hooks_route,
    };
    ErrCode err = hub_http_open(&hub->apps.hooks, &spec);
    if (err == ERR_OK) {
        LOG_INFO("incoming webhooks on port %u", (unsigned)hub->apps.hooks.port);
    }
    return err;
}

uint16_t hub_webhook_port(const Hub *hub) {
    return (hub != NULL && hub->apps.hooks.fd >= 0) ? hub->apps.hooks.port : 0u;
}

static HubWebhook *hooks_find(Hub *hub, StrSlice secret) {
    uint8_t hash[AUTH_SECRET_HASH_BYTES];
    if (!bot_hook_secret_hash(secret, hash)) {
        return NULL;
    }
    for (uint32_t i = 0; i < hub->apps.webhook_count; i++) {
        if (crypto_bytes_equal(hash, hub->apps.webhooks[i].secret_hash, sizeof(hash))) {
            return &hub->apps.webhooks[i];
        }
    }
    return NULL;
}

static StrSlice hooks_secret(const HubHttpConn *c) {
    const size_t prefix = sizeof(HOOK_LINE_PREFIX) - 1u;
    if (c->request_len <= prefix || memcmp(c->request, HOOK_LINE_PREFIX, prefix) != 0) {
        return str_make("", 0);
    }
    size_t end = prefix;
    while (end < c->request_len && c->request[end] != ' ' && c->request[end] != '\r') {
        end++;
    }
    return str_make(c->request + prefix, end - prefix);
}

static ErrCode hooks_deliver(Hub *hub, const HubWebhook *hook, StrSlice json) {
    int32_t bot = hub_find_user_by_id(hub, hook->bot_id);
    int32_t ch = hub_find_channel_by_id(hub, hook->channel_id);
    if (bot < 0 || ch < 0 || hub->channels[ch].is_deleted) {
        return ERR_NOT_FOUND;
    }
    char body[PROTO_MAX_TEXT_BYTES + 1u];
    size_t len = 0;
    ErrCode err = slack_payload_to_body(json, body, sizeof(body), &len);
    return (err == ERR_OK) ? hub_apps_post(hub, bot, ch, str_make(body, len)) : err;
}

static void hooks_respond(HubHttpConn *c, ErrCode err) {
    switch (err) {
    case ERR_OK:
        hub_http_respond_text(c, 200, "OK", "ok");
        return;
    case ERR_MALFORMED_PACKET:
    case ERR_INVALID_UTF8:
        hub_http_respond_text(c, 400, "Bad Request", "invalid_payload");
        return;
    case ERR_TOO_LARGE:
        hub_http_respond_text(c, 413, "Content Too Large", "payload_too_large");
        return;
    case ERR_RATE_LIMITED:
        hub_http_respond_text(c, 429, "Too Many Requests", "rate_limited");
        return;
    case ERR_ARCHIVED:
        hub_http_respond_text(c, 410, "Gone", "channel_is_archived");
        return;
    case ERR_NOT_FOUND:
        hub_http_respond_text(c, 404, "Not Found", "channel_not_found");
        return;
    case ERR_FORBIDDEN:
    case ERR_POSTING_RESTRICTED:
    case ERR_LIMIT_REACHED:
        hub_http_respond_text(c, 403, "Forbidden", "action_prohibited");
        return;
    default:
        hub_http_respond_text(c, 500, "Internal Server Error", "server_error");
        return;
    }
}

static bool hooks_read_body(const HubHttpConn *c, StrSlice *out_body, ErrCode *out_err) {
    size_t head = hub_http_header_end(c);
    size_t len = 0;
    StrSlice length = hub_http_header(str_make(c->request, head), "content-length:");
    if (length.len == 0) {
        *out_err = ERR_MALFORMED_PACKET;
        return false;
    }
    if (!hub_http_parse_size(length, c->request_cap - head, &len) || len > c->request_len - head) {
        *out_err = ERR_TOO_LARGE;
        return false;
    }
    *out_body = str_make(c->request + head, len);
    return true;
}

void hub_hooks_route(Hub *hub, HubHttpConn *c) {
    HubWebhook *hook = hooks_find(hub, hooks_secret(c));
    if (hook == NULL) {
        hub_http_respond_text(c, 404, "Not Found", "no_service");
        return;
    }
    StrSlice json = {0};
    ErrCode err = ERR_OK;
    if (hooks_read_body(c, &json, &err)) {
        err = hooks_deliver(hub, hook, json);
    }
    hook->last_used_ms = hub_wall_clock_ms();
    hook->delivered += (err == ERR_OK && hook->delivered < UINT32_MAX) ? 1u : 0u;
    hook->failed += (err != ERR_OK && hook->failed < UINT32_MAX) ? 1u : 0u;
    if (err != ERR_OK) {
        char detail[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
        snprintf(detail, sizeof(detail), "%s: %s", hook->label, err_str(err));
        hub_apps_note_failure(hub, PROTO_DELIVERY_WEBHOOK, hook->bot_id, hook->channel_id, detail);
    }
    SdbWebhook row = {.id = hook->id, .last_used_ms = hook->last_used_ms, .delivered = hook->delivered,
                      .failed = hook->failed};
    ErrCode save_err = sdb_note_webhook_use(hub->db, &row);
    if (save_err != ERR_OK) {
        LOG_WARN("could not store webhook counters: %s", err_str(save_err));
    }
    hooks_respond(c, err);
}

static ErrCode hooks_remove_at(Hub *hub, uint32_t at) {
    ErrCode err = sdb_delete_webhook(hub->db, hub->apps.webhooks[at].id);
    if (err != ERR_OK) {
        return err;
    }
    hub->apps.webhook_count--;
    hub->apps.webhooks[at] = hub->apps.webhooks[hub->apps.webhook_count];
    crypto_wipe(&hub->apps.webhooks[hub->apps.webhook_count], sizeof(HubWebhook));
    return ERR_OK;
}

void hub_apps_drop_webhooks(Hub *hub, uint64_t bot_id) {
    uint32_t i = 0;
    while (i < hub->apps.webhook_count) {
        if (hub->apps.webhooks[i].bot_id != bot_id) {
            i++;
            continue;
        }
        ErrCode err = hooks_remove_at(hub, i);
        if (err != ERR_OK) {
            LOG_ERROR("could not delete a webhook: %s", err_str(err));
            return;
        }
    }
}

static void hooks_admin_fail(const AdminRequest *req, ErrCode err) {
    hub_admin_reply(req, (uint8_t)proto_error_from_err(err), req->packet->data.admin.target_id, 0,
                    str_make("", 0));
}

static ErrCode hooks_check_create(const AdminRequest *req, int32_t bot, int32_t ch) {
    Hub *hub = req->hub;
    if (hub->apps.hooks.fd < 0) {
        return ERR_UNAVAILABLE;
    }
    if (bot < 0 || !hub->users[bot].is_bot || hub->users[bot].is_banned) {
        return ERR_NOT_FOUND;
    }
    if (ch < 0 || req->packet->data.admin.text.len > PROTO_MAX_NAME_BYTES ||
        (hub->users[bot].bot_scopes & (uint32_t)PROTO_SCOPE_MESSAGES_WRITE) == 0) {
        return ERR_FORBIDDEN;
    }
    if (hub_barrier_blocks_channel(hub, ch, bot)) {
        return ERR_INFO_BARRIER;
    }
    return (hub->apps.webhook_count >= HUB_MAX_WEBHOOKS) ? ERR_LIMIT_REACHED : ERR_OK;
}

static void hooks_reply_url(const AdminRequest *req, const HubWebhook *hook, const char *secret) {
    const Hub *hub = req->hub;
    char url[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
    int n = 0;
    if (hub->config.webhook_public_url != NULL && hub->config.webhook_public_url[0] != '\0') {
        n = snprintf(url, sizeof(url), "%s/hooks/%s", hub->config.webhook_public_url, secret);
    } else {
        n = snprintf(url, sizeof(url), "http://127.0.0.1:%u/hooks/%s", (unsigned)hub->apps.hooks.port, secret);
    }
    if (n > 0 && (size_t)n < sizeof(url)) {
        hub_admin_reply(req, HUB_ADMIN_OK, hook->bot_id, hook->id, str_make(url, (size_t)n));
    } else {
        hooks_admin_fail(req, ERR_TOO_LARGE);
    }
    crypto_wipe(url, sizeof(url));
}

ErrCode hub_admin_webhook_create(const AdminRequest *req) {
    Hub *hub = req->hub;
    int32_t bot = hub_find_user_by_id(hub, req->packet->data.admin.target_id);
    int32_t ch = hub_apps_named_channel(hub, req->packet->data.admin.target2_id);
    ErrCode err = hooks_check_create(req, bot, ch);
    if (err != ERR_OK) {
        hooks_admin_fail(req, err);
        return ERR_OK;
    }
    HubWebhook hook = {.bot_id = hub->users[bot].id, .channel_id = hub->channels[ch].id,
                       .created_at_ms = hub_wall_clock_ms()};
    StrSlice label = req->packet->data.admin.text;
    str_copy_truncated(hook.label, sizeof(hook.label), (label.len > 0) ? label : str_from_cstr("webhook"));
    char secret[BOT_HOOK_SECRET_CHARS + 1];
    bot_hook_secret_generate(secret);
    if (!bot_hook_secret_hash(str_make(secret, BOT_HOOK_SECRET_CHARS), hook.secret_hash)) {
        return ERR_CRYPTO;
    }
    if (!hub_is_member(hub, bot, ch)) {
        err = hub_join_member(hub, ch, bot);
    }
    SdbWebhook row = {.bot_id = hook.bot_id, .channel_id = hook.channel_id, .label = str_from_cstr(hook.label),
                      .secret_hash = hook.secret_hash, .created_at_ms = hook.created_at_ms};
    if (err == ERR_OK) {
        err = sdb_insert_webhook(hub->db, &row, &hook.id);
    }
    if (err == ERR_OK) {
        hub->apps.webhooks[hub->apps.webhook_count++] = hook;
        hub_admin_audit(req, AUDIT_APP_CHANGE, AUDIT_TARGET_CHANNEL, hook.channel_id,
                        str_from_cstr("webhook created"));
        hooks_reply_url(req, &hook, secret);
    }
    crypto_wipe(secret, sizeof(secret));
    return err;
}

ErrCode hub_admin_webhook_list(const AdminRequest *req) {
    const Hub *hub = req->hub;
    uint32_t sent = 0;
    for (uint32_t i = 0; i < hub->apps.webhook_count && hub_boot_has_room(req->conn); i++) {
        const HubWebhook *w = &hub->apps.webhooks[i];
        Packet p = {0};
        p.type = PACKET_ADMIN_WEBHOOK;
        p.data.admin_webhook.webhook_id = w->id;
        p.data.admin_webhook.bot_id = w->bot_id;
        p.data.admin_webhook.channel_id = w->channel_id;
        p.data.admin_webhook.created_at_ms = w->created_at_ms;
        p.data.admin_webhook.last_used_ms = w->last_used_ms;
        p.data.admin_webhook.delivered = w->delivered;
        p.data.admin_webhook.failed = w->failed;
        p.data.admin_webhook.label = str_from_cstr(w->label);
        hub_send(req->conn, &p);
        sent++;
    }
    hub_admin_list_done(req, sent, false, 0);
    return ERR_OK;
}

ErrCode hub_admin_webhook_revoke(const AdminRequest *req) {
    Hub *hub = req->hub;
    for (uint32_t i = 0; i < hub->apps.webhook_count; i++) {
        if (hub->apps.webhooks[i].id != req->packet->data.admin.target_id) {
            continue;
        }
        uint64_t channel_id = hub->apps.webhooks[i].channel_id;
        ErrCode err = hooks_remove_at(hub, i);
        if (err != ERR_OK) {
            return err;
        }
        hub_admin_audit(req, AUDIT_APP_CHANGE, AUDIT_TARGET_CHANNEL, channel_id, str_from_cstr("webhook revoked"));
        hub_admin_done(req);
        return ERR_OK;
    }
    hooks_admin_fail(req, ERR_NOT_FOUND);
    return ERR_OK;
}
