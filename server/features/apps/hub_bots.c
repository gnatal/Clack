#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/card.h"
#include "core/log.h"
#include "crypto/bot_auth.h"
#include "crypto/crypto.h"
#include "enterprise/admin_api.h"
#include "enterprise/moderation_api.h"
#include "features/account/account_api.h"
#include "features/apps/apps_internal.h"
#include "features/apps/db_apps.h"
#include "features/auth/auth_api.h"
#include "features/auth/db_sessions.h"
#include "features/channels/channels_api.h"
#include "features/messaging/messaging_api.h"

_Static_assert(BOT_TOKEN_TEXT_CHARS <= PROTO_MAX_ADMIN_TEXT_BYTES, "a bot token fits an admin result");

static void apps_load_bot_row(uint64_t user_id, uint64_t scopes, void *userdata) {
    Hub *hub = userdata;
    int32_t index = hub_find_user_by_id(hub, user_id);
    if (index >= 0) {
        hub->users[index].is_bot = true;
        hub->users[index].bot_scopes = (uint32_t)scopes & (uint32_t)PROTO_SCOPE_MASK;
    }
}

static void apps_load_command_row(const SdbCommand *row, void *userdata) {
    Hub *hub = userdata;
    if (hub->apps.command_count >= HUB_MAX_COMMANDS || !proto_command_name_is_valid(row->name) ||
        !proto_admin_text_is_valid(row->usage, PROTO_MAX_COMMAND_USAGE_BYTES) ||
        !proto_admin_text_is_valid(row->description, PROTO_MAX_ADMIN_TEXT_BYTES)) {
        LOG_WARN("skipping an invalid stored bot command (id %llu)", (unsigned long long)row->id);
        return;
    }
    HubCommand *c = &hub->apps.commands[hub->apps.command_count++];
    *c = (HubCommand){.id = row->id, .bot_id = row->bot_id};
    str_copy_truncated(c->name, sizeof(c->name), row->name);
    str_copy_truncated(c->usage, sizeof(c->usage), row->usage);
    str_copy_truncated(c->description, sizeof(c->description), row->description);
}

static void apps_load_webhook_row(const SdbWebhook *row, void *userdata) {
    Hub *hub = userdata;
    if (hub->apps.webhook_count >= HUB_MAX_WEBHOOKS || row->bot_id == 0 || row->channel_id == 0 ||
        !proto_admin_text_is_valid(row->label, PROTO_MAX_NAME_BYTES)) {
        LOG_WARN("skipping an invalid stored webhook (id %llu)", (unsigned long long)row->id);
        return;
    }
    HubWebhook *w = &hub->apps.webhooks[hub->apps.webhook_count++];
    *w = (HubWebhook){.id = row->id, .bot_id = row->bot_id, .channel_id = row->channel_id,
                      .created_at_ms = row->created_at_ms, .last_used_ms = row->last_used_ms,
                      .delivered = row->delivered, .failed = row->failed};
    str_copy_truncated(w->label, sizeof(w->label), row->label);
    memcpy(w->secret_hash, row->secret_hash, sizeof(w->secret_hash));
}

ErrCode hub_load_apps(Hub *hub) {
    HubAppsState *apps = &hub->apps;
    apps->commands = calloc(HUB_MAX_COMMANDS, sizeof(*apps->commands));
    apps->webhooks = calloc(HUB_MAX_WEBHOOKS, sizeof(*apps->webhooks));
    apps->interactions = calloc(HUB_MAX_INTERACTIONS, sizeof(*apps->interactions));
    apps->deliveries = calloc(HUB_MAX_DELIVERY_ERRORS, sizeof(*apps->deliveries));
    if (apps->commands == NULL || apps->webhooks == NULL || apps->interactions == NULL ||
        apps->deliveries == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = sdb_load_bots(hub->db, apps_load_bot_row, hub);
    if (err == ERR_OK) {
        err = sdb_load_commands(hub->db, apps_load_command_row, hub);
    }
    return (err == ERR_OK) ? sdb_load_webhooks(hub->db, apps_load_webhook_row, hub) : err;
}

void hub_apps_free(Hub *hub) {
    HubAppsState *apps = &hub->apps;
    free(apps->commands);
    apps->commands = NULL;
    free(apps->webhooks);
    apps->webhooks = NULL;
    free(apps->interactions);
    apps->interactions = NULL;
    free(apps->deliveries);
    apps->deliveries = NULL;
}

static uint32_t apps_required_scope(PacketType type) {
    switch (type) {
    case PACKET_SEND_TEXT:
    case PACKET_TYPING:           return PROTO_SCOPE_MESSAGES_WRITE;
    case PACKET_SYNC:
    case PACKET_BACKFILL_ALL:
    case PACKET_READ_CURSOR:
    case PACKET_BLOB_GET:         return PROTO_SCOPE_MESSAGES_READ;
    case PACKET_REACT:            return PROTO_SCOPE_REACTIONS_WRITE;
    case PACKET_SEND_ATTACHMENT:
    case PACKET_BLOB_PUT:
    case PACKET_BLOB_CHUNK:       return PROTO_SCOPE_FILES_UPLOAD;
    case PACKET_COMMAND_REGISTER:
    case PACKET_BOT_RESPOND:      return PROTO_SCOPE_COMMANDS_HANDLE;
    default:                      return 0;
    }
}

static bool apps_is_bot_only(PacketType type) {
    return type == PACKET_COMMAND_REGISTER || type == PACKET_BOT_RESPOND;
}

bool hub_bot_may_send(const Hub *hub, const HubConn *conn, PacketType type) {
    if (conn->user_index < 0) {
        return true;
    }
    const HubUser *user = &hub->users[conn->user_index];
    if (!user->is_bot) {
        return !apps_is_bot_only(type);
    }
    return (user->bot_scopes & apps_required_scope(type)) != 0;
}

void hub_apps_note_failure(Hub *hub, ProtoDeliveryKind kind, uint64_t bot_id, uint64_t channel_id,
                           const char *detail) {
    HubDelivery *d = &hub->apps.deliveries[hub->apps.delivery_total % HUB_MAX_DELIVERY_ERRORS];
    hub->apps.delivery_total++;
    *d = (HubDelivery){.at_ms = hub_wall_clock_ms(), .kind = kind, .bot_id = bot_id, .channel_id = channel_id};
    str_copy_truncated(d->detail, sizeof(d->detail), str_from_cstr(detail));
}

ErrCode hub_apps_prepare_text(const HubUser *author, StrSlice text, char *buf, size_t cap, StrSlice *out_text) {
    *out_text = text;
    if (!author->is_bot) {
        return ERR_OK;
    }
    size_t len = 0;
    ErrCode err = card_normalize_body(text, buf, cap, &len);
    if (err == ERR_NOT_FOUND) {
        return ERR_OK;
    }
    if (err == ERR_OK) {
        *out_text = str_make(buf, len);
    }
    return err;
}

ErrCode hub_apps_post(Hub *hub, int32_t bot_index, int32_t channel_index, StrSlice text) {
    HubUser *bot = &hub->users[bot_index];
    if (bot->is_banned || (bot->bot_scopes & (uint32_t)PROTO_SCOPE_MESSAGES_WRITE) == 0 ||
        !hub_is_member(hub, bot_index, channel_index)) {
        return ERR_FORBIDDEN;
    }
    if (hub->channels[channel_index].is_archived) {
        return ERR_ARCHIVED;
    }
    if (!hub_user_may_post(hub, bot_index, channel_index, false)) {
        return ERR_POSTING_RESTRICTED;
    }
    if (!rate_bucket_take(&bot->bucket, &hub->config.live.user_rate, link_now_ms())) {
        return ERR_RATE_LIMITED;
    }
    char buf[PROTO_MAX_TEXT_BYTES + 1u];
    Packet msg = {0};
    msg.type = PACKET_MESSAGE;
    ErrCode err = hub_apps_prepare_text(bot, text, buf, sizeof(buf), &msg.data.message.text);
    if (err != ERR_OK) {
        return err;
    }
    msg.data.message.channel_id = hub->channels[channel_index].id;
    msg.data.message.author_id = bot->id;
    msg.data.message.sent_at_ms = hub_wall_clock_ms();
    HubMessageSender sender = {.user_index = bot_index};
    return hub_persist_and_fan_out_message(hub, &sender, channel_index, &msg, PROTO_FLAG_NONE, 0u);
}

void hub_apps_on_user_disabled(Hub *hub, int32_t user_index) {
    if (!hub->users[user_index].is_bot) {
        return;
    }
    hub_apps_drop_commands(hub, user_index);
    hub_apps_drop_webhooks(hub, hub->users[user_index].id);
    hub_apps_drop_interactions(hub, hub->users[user_index].id);
}

int32_t hub_apps_named_channel(const Hub *hub, uint64_t channel_id) {
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    bool is_named = ch >= 0 && !hub->channels[ch].is_dm && !hub->channels[ch].is_group_dm &&
                    !hub->channels[ch].is_deleted && !hub->channels[ch].is_archived;
    return is_named ? ch : -1;
}

static void apps_admin_fail(const AdminRequest *req, ErrCode err) {
    hub_admin_reply(req, (uint8_t)proto_error_from_err(err), req->packet->data.admin.target_id, 0,
                    str_make("", 0));
}

static ErrCode apps_issue_token(const AdminRequest *req, int32_t index) {
    Hub *hub = req->hub;
    uint8_t token[AUTH_TOKEN_BYTES];
    char text[BOT_TOKEN_TEXT_CHARS + 1];
    ErrCode err = hub_issue_bot_session(hub, index, token);
    if (err == ERR_OK) {
        err = bot_token_format(token, text);
    }
    crypto_wipe(token, sizeof(token));
    if (err == ERR_OK) {
        hub_admin_reply(req, HUB_ADMIN_OK, hub->users[index].id, hub->users[index].bot_scopes,
                        str_make(text, BOT_TOKEN_TEXT_CHARS));
    }
    crypto_wipe(text, sizeof(text));
    return err;
}

static bool apps_scopes_are_valid(uint32_t scopes) {
    return scopes != 0 && (scopes & ~(uint32_t)PROTO_SCOPE_MASK) == 0;
}

static ErrCode apps_check_new_bot(const Hub *hub, StrSlice name, uint32_t scopes) {
    if (!proto_user_name_is_valid(name) || !apps_scopes_are_valid(scopes)) {
        return ERR_FORBIDDEN;
    }
    if (hub_find_user_by_name(hub, name) >= 0 || hub_user_group_name_taken(hub, name)) {
        return ERR_NAME_TAKEN;
    }
    return (hub->user_count >= HUB_MAX_USERS) ? ERR_LIMIT_REACHED : ERR_OK;
}

static ErrCode apps_admin_create(const AdminRequest *req) {
    Hub *hub = req->hub;
    StrSlice name = req->packet->data.admin.text;
    uint32_t scopes = req->packet->data.admin.value;
    ErrCode err = apps_check_new_bot(hub, name, scopes);
    if (err != ERR_OK) {
        apps_admin_fail(req, err);
        return ERR_OK;
    }
    uint8_t unusable[SDB_TOKEN_HASH_BYTES];
    crypto_random_bytes(unusable, sizeof(unusable));
    int64_t now = hub_wall_clock_ms();
    uint64_t id = 0;
    int32_t index = -1;
    err = sdb_insert_bot(hub->db, name, unusable, scopes, now, &id);
    if (err == ERR_OK) {
        err = hub_append_user(hub, id, name, unusable, &index);
    }
    if (err != ERR_OK) {
        return err;
    }
    HubUser *user = &hub->users[index];
    user->is_bot = true;
    user->bot_scopes = scopes;
    user->profile.revision = 1;
    user->created_at_ms = now;
    user->global_id = hub_global_user_id(hub->identity.public_key, id);
    hub_broadcast_user(hub, index);
    char detail[64];
    snprintf(detail, sizeof(detail), "bot created, scopes=%u", (unsigned)scopes);
    hub_admin_audit(req, AUDIT_APP_CHANGE, AUDIT_TARGET_USER, id, str_from_cstr(detail));
    return apps_issue_token(req, index);
}

static int32_t apps_target_bot(const AdminRequest *req) {
    int32_t index = hub_find_user_by_id(req->hub, req->packet->data.admin.target_id);
    if (index < 0 || !req->hub->users[index].is_bot || req->hub->users[index].is_banned) {
        apps_admin_fail(req, ERR_NOT_FOUND);
        return -1;
    }
    return index;
}

static uint32_t apps_count_channels(const Hub *hub, int32_t index) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < hub->channel_count; i++) {
        count += hub_is_member(hub, index, (int32_t)i) ? 1u : 0u;
    }
    return count;
}

static ErrCode apps_admin_list(const AdminRequest *req) {
    const Hub *hub = req->hub;
    uint64_t last_id = req->packet->data.admin.target_id;
    uint32_t sent = 0;
    bool has_more = false;
    for (uint32_t i = 0; i < hub->user_count; i++) {
        const HubUser *user = &hub->users[i];
        if (!user->is_bot || user->id <= last_id) {
            continue;
        }
        if (sent >= HUB_ADMIN_PAGE || !hub_boot_has_room(req->conn)) {
            has_more = true;
            break;
        }
        Packet p = {0};
        p.type = PACKET_ADMIN_BOT;
        p.data.admin_bot.user_id = user->id;
        p.data.admin_bot.scopes = user->bot_scopes;
        p.data.admin_bot.is_online = hub_apps_bot_is_online(hub, (int32_t)i);
        p.data.admin_bot.is_revoked = user->is_banned;
        p.data.admin_bot.channel_count = apps_count_channels(hub, (int32_t)i);
        p.data.admin_bot.command_count = hub_apps_count_commands(hub, user->id);
        p.data.admin_bot.created_at_ms = user->created_at_ms;
        p.data.admin_bot.name = str_make(user->name, user->name_len);
        hub_send(req->conn, &p);
        last_id = user->id;
        sent++;
    }
    hub_admin_list_done(req, sent, has_more, last_id);
    return ERR_OK;
}

static ErrCode apps_admin_scopes(const AdminRequest *req) {
    Hub *hub = req->hub;
    int32_t index = apps_target_bot(req);
    uint32_t scopes = req->packet->data.admin.value;
    if (index < 0) {
        return ERR_OK;
    }
    if (!apps_scopes_are_valid(scopes)) {
        apps_admin_fail(req, ERR_FORBIDDEN);
        return ERR_OK;
    }
    ErrCode err = sdb_set_bot_scopes(hub->db, hub->users[index].id, scopes);
    if (err != ERR_OK) {
        return err;
    }
    hub->users[index].bot_scopes = scopes;
    if ((scopes & (uint32_t)PROTO_SCOPE_COMMANDS_HANDLE) == 0) {
        hub_apps_drop_commands(hub, index);
    }
    hub_close_user_conns(hub, index, NULL);
    char detail[48];
    snprintf(detail, sizeof(detail), "scopes=%u", (unsigned)scopes);
    hub_admin_audit(req, AUDIT_APP_CHANGE, AUDIT_TARGET_USER, hub->users[index].id, str_from_cstr(detail));
    hub_admin_done(req);
    return ERR_OK;
}

static ErrCode apps_admin_rotate(const AdminRequest *req) {
    Hub *hub = req->hub;
    int32_t index = apps_target_bot(req);
    if (index < 0) {
        return ERR_OK;
    }
    ErrCode err = sdb_delete_user_sessions(hub->db, hub->users[index].id);
    if (err != ERR_OK) {
        return err;
    }
    hub_close_user_conns(hub, index, NULL);
    hub_apps_drop_interactions(hub, hub->users[index].id);
    hub_admin_audit(req, AUDIT_APP_CHANGE, AUDIT_TARGET_USER, hub->users[index].id, str_from_cstr("token rotated"));
    return apps_issue_token(req, index);
}

static ErrCode apps_admin_revoke(const AdminRequest *req) {
    int32_t index = apps_target_bot(req);
    if (index < 0) {
        return ERR_OK;
    }
    ErrCode err = hub_ban_user(req->hub, index, req->actor_id);
    if (err != ERR_OK) {
        return err;
    }
    hub_admin_audit(req, AUDIT_APP_CHANGE, AUDIT_TARGET_USER, req->hub->users[index].id,
                    str_from_cstr("bot revoked"));
    hub_admin_done(req);
    return ERR_OK;
}

static ErrCode apps_admin_channel(const AdminRequest *req) {
    Hub *hub = req->hub;
    int32_t index = apps_target_bot(req);
    int32_t ch = hub_apps_named_channel(hub, req->packet->data.admin.target2_id);
    bool is_add = req->packet->data.admin.value != 0;
    if (index < 0) {
        return ERR_OK;
    }
    if (ch < 0) {
        apps_admin_fail(req, ERR_FORBIDDEN);
        return ERR_OK;
    }
    if (is_add && hub_barrier_blocks_channel(hub, ch, index)) {
        apps_admin_fail(req, ERR_INFO_BARRIER);
        return ERR_OK;
    }
    ErrCode err = ERR_OK;
    if (is_add != hub_is_member(hub, index, ch)) {
        err = is_add ? hub_join_member(hub, ch, index) : hub_remove_member(hub, ch, index, req->actor_id);
    }
    if (err != ERR_OK) {
        return err;
    }
    hub_admin_audit(req, AUDIT_APP_CHANGE, AUDIT_TARGET_CHANNEL, hub->channels[ch].id,
                    str_from_cstr(is_add ? "bot added" : "bot removed"));
    hub_admin_done(req);
    return ERR_OK;
}

static ErrCode apps_admin_deliveries(const AdminRequest *req) {
    const HubAppsState *apps = &req->hub->apps;
    uint64_t kept = (apps->delivery_total < HUB_MAX_DELIVERY_ERRORS) ? apps->delivery_total
                                                                     : HUB_MAX_DELIVERY_ERRORS;
    uint32_t sent = 0;
    for (uint64_t i = 0; i < kept && hub_boot_has_room(req->conn); i++) {
        const HubDelivery *d = &apps->deliveries[(apps->delivery_total - 1u - i) % HUB_MAX_DELIVERY_ERRORS];
        Packet p = {0};
        p.type = PACKET_ADMIN_DELIVERY;
        p.data.admin_delivery.at_ms = d->at_ms;
        p.data.admin_delivery.kind = d->kind;
        p.data.admin_delivery.bot_id = d->bot_id;
        p.data.admin_delivery.channel_id = d->channel_id;
        p.data.admin_delivery.detail = str_from_cstr(d->detail);
        hub_send(req->conn, &p);
        sent++;
    }
    hub_admin_list_done(req, sent, false, 0);
    return ERR_OK;
}

ErrCode hub_admin_run_app_op(const AdminRequest *req) {
    switch (req->packet->data.admin.op) {
    case PROTO_ADMIN_BOT_CREATE:     return apps_admin_create(req);
    case PROTO_ADMIN_BOT_LIST:       return apps_admin_list(req);
    case PROTO_ADMIN_BOT_SCOPES:     return apps_admin_scopes(req);
    case PROTO_ADMIN_BOT_ROTATE:     return apps_admin_rotate(req);
    case PROTO_ADMIN_BOT_REVOKE:     return apps_admin_revoke(req);
    case PROTO_ADMIN_BOT_CHANNEL:    return apps_admin_channel(req);
    case PROTO_ADMIN_WEBHOOK_CREATE: return hub_admin_webhook_create(req);
    case PROTO_ADMIN_WEBHOOK_LIST:   return hub_admin_webhook_list(req);
    case PROTO_ADMIN_WEBHOOK_REVOKE: return hub_admin_webhook_revoke(req);
    case PROTO_ADMIN_DELIVERY_LIST:  return apps_admin_deliveries(req);
    default:                         return ERR_MALFORMED_PACKET;
    }
}
