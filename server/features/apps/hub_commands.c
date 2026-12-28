#include <stdio.h>
#include <string.h>

#include "core/card.h"
#include "core/log.h"
#include "crypto/bot_auth.h"
#include "crypto/crypto.h"
#include "features/apps/apps_internal.h"
#include "features/apps/db_apps.h"
#include "features/auth/auth_api.h"
#include "features/auth/db_sessions.h"
#include "features/channels/channels_api.h"
#include "features/messaging/db_messages.h"
#include "features/messaging/messaging_api.h"
#include "enterprise/moderation_api.h"

_Static_assert(PROTO_BOT_SIGNATURE_BYTES == BOT_CALLBACK_MAC_BYTES, "callback signature size");

typedef struct {
    int32_t bot_index;
    int32_t channel_index;
    int32_t user_index;
    ProtoBotEventKind kind;
    uint64_t message_id;
    StrSlice name;
    StrSlice value;
} HubBotCall;

static Packet apps_command_packet(const HubCommand *c, bool is_deleted) {
    Packet p = {0};
    p.type = PACKET_COMMAND;
    p.data.command.command_id = c->id;
    p.data.command.bot_id = c->bot_id;
    p.data.command.is_deleted = is_deleted;
    p.data.command.name = str_from_cstr(c->name);
    p.data.command.usage = str_from_cstr(c->usage);
    p.data.command.description = str_from_cstr(c->description);
    return p;
}

static HubCommand *apps_find_command(Hub *hub, StrSlice name) {
    for (uint32_t i = 0; i < hub->apps.command_count; i++) {
        if (str_equals(str_from_cstr(hub->apps.commands[i].name), name)) {
            return &hub->apps.commands[i];
        }
    }
    return NULL;
}

uint32_t hub_apps_count_commands(const Hub *hub, uint64_t bot_id) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < hub->apps.command_count; i++) {
        count += (hub->apps.commands[i].bot_id == bot_id) ? 1u : 0u;
    }
    return count;
}

static ErrCode apps_delete_command(Hub *hub, int32_t bot_index, uint32_t at) {
    ErrCode err = sdb_delete_command(hub->db, hub->apps.commands[at].id);
    if (err != ERR_OK) {
        return err;
    }
    Packet p = apps_command_packet(&hub->apps.commands[at], true);
    hub_broadcast_about(hub, bot_index, &p);
    for (uint32_t i = at; i + 1u < hub->apps.command_count; i++) {
        hub->apps.commands[i] = hub->apps.commands[i + 1u];
    }
    hub->apps.command_count--;
    return ERR_OK;
}

void hub_apps_drop_commands(Hub *hub, int32_t bot_index) {
    uint64_t bot_id = hub->users[bot_index].id;
    uint32_t i = 0;
    while (i < hub->apps.command_count) {
        if (hub->apps.commands[i].bot_id != bot_id) {
            i++;
            continue;
        }
        ErrCode err = apps_delete_command(hub, bot_index, i);
        if (err != ERR_OK) {
            LOG_ERROR("could not delete a bot command: %s", err_str(err));
            return;
        }
    }
}

void hub_apps_drop_interactions(Hub *hub, uint64_t bot_id) {
    for (uint32_t i = 0; i < HUB_MAX_INTERACTIONS; i++) {
        if (hub->apps.interactions[i].bot_id == bot_id) {
            hub->apps.interactions[i] = (HubInteraction){0};
        }
    }
}

void hub_boot_commands(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->apps.command_count && hub_boot_has_room(conn)) {
        const HubCommand *c = &hub->apps.commands[conn->boot_i++];
        int32_t bot = hub_find_user_by_id(hub, c->bot_id);
        if (bot >= 0 && hub_user_can_see(hub, conn->user_index, bot)) {
            Packet p = apps_command_packet(c, false);
            hub_send(conn, &p);
        }
    }
    if (conn->boot_i >= hub->apps.command_count) {
        conn->boot_phase = BOOT_WARNINGS;
        conn->boot_after_id = 0;
    }
}

void hub_apps_introduce_bot(Hub *hub, int32_t viewer_index, int32_t bot_index) {
    if (!hub->users[bot_index].is_bot) {
        return;
    }
    for (uint32_t i = 0; i < hub->apps.command_count; i++) {
        if (hub->apps.commands[i].bot_id == hub->users[bot_index].id) {
            Packet p = apps_command_packet(&hub->apps.commands[i], false);
            hub_send_to_user(hub, viewer_index, &p);
        }
    }
}

static void apps_command_copy(HubCommand *c, const Packet *p) {
    str_copy_truncated(c->usage, sizeof(c->usage), p->data.command_register.usage);
    str_copy_truncated(c->description, sizeof(c->description), p->data.command_register.description);
}

static SdbCommand apps_command_row(const HubCommand *c) {
    return (SdbCommand){.id = c->id, .bot_id = c->bot_id, .name = str_from_cstr(c->name),
                        .usage = str_from_cstr(c->usage), .description = str_from_cstr(c->description)};
}

static ErrCode apps_add_command(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t bot_id = hub->users[conn->user_index].id;
    if (hub->apps.command_count >= HUB_MAX_COMMANDS ||
        hub_apps_count_commands(hub, bot_id) >= HUB_MAX_COMMANDS_PER_BOT) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, 0);
        return ERR_OK;
    }
    HubCommand *slot = &hub->apps.commands[hub->apps.command_count];
    *slot = (HubCommand){.bot_id = bot_id};
    str_copy_truncated(slot->name, sizeof(slot->name), p->data.command_register.name);
    apps_command_copy(slot, p);
    SdbCommand row = apps_command_row(slot);
    ErrCode err = sdb_insert_command(hub->db, &row, &slot->id);
    if (err != ERR_OK) {
        return err;
    }
    hub->apps.command_count++;
    Packet announce = apps_command_packet(slot, false);
    hub_broadcast_about(hub, conn->user_index, &announce);
    return ERR_OK;
}

ErrCode hub_handle_command_register(Hub *hub, HubConn *conn, const Packet *p) {
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    HubCommand *c = apps_find_command(hub, p->data.command_register.name);
    if (c != NULL && c->bot_id != hub->users[conn->user_index].id) {
        hub_send_error(conn, PROTO_ERR_NAME_TAKEN, 0);
        return ERR_OK;
    }
    if (p->data.command_register.is_delete) {
        return (c == NULL) ? ERR_OK
                           : apps_delete_command(hub, conn->user_index, (uint32_t)(c - hub->apps.commands));
    }
    if (c == NULL) {
        return apps_add_command(hub, conn, p);
    }
    bool is_same = str_equals(str_from_cstr(c->usage), p->data.command_register.usage) &&
                   str_equals(str_from_cstr(c->description), p->data.command_register.description);
    if (is_same) {
        return ERR_OK;
    }
    apps_command_copy(c, p);
    SdbCommand row = apps_command_row(c);
    ErrCode err = sdb_update_command(hub->db, &row);
    if (err == ERR_OK) {
        Packet announce = apps_command_packet(c, false);
        hub_broadcast_about(hub, conn->user_index, &announce);
    }
    return err;
}

static HubConn *apps_bot_conn(Hub *hub, int32_t bot_index) {
    HubConn *best = NULL;
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (hub_conn_is_authed(conn) && conn->user_index == bot_index &&
            (best == NULL || conn->serial > best->serial)) {
            best = conn;
        }
    }
    return best;
}

bool hub_apps_bot_is_online(const Hub *hub, int32_t bot_index) {
    return hub->users[bot_index].online_count > 0;
}

static uint64_t apps_open_interaction(Hub *hub, const HubBotCall *call) {
    uint64_t id = 0;
    while (id == 0) {
        crypto_random_bytes((uint8_t *)&id, sizeof(id));
    }
    HubInteraction *slot = &hub->apps.interactions[hub->apps.next_interaction];
    hub->apps.next_interaction = (hub->apps.next_interaction + 1u) % HUB_MAX_INTERACTIONS;
    *slot = (HubInteraction){
        .id = id,
        .user_id = hub->users[call->user_index].id,
        .bot_id = hub->users[call->bot_index].id,
        .channel_id = hub->channels[call->channel_index].id,
        .expires_ms = link_now_ms() + HUB_INTERACTION_TTL_MS,
        .responses_left = HUB_MAX_RESPONSES_PER_INTERACTION,
    };
    return id;
}

static ErrCode apps_sign_event(Hub *hub, const HubConn *bot_conn, uint64_t bot_id, Packet *event) {
    SdbSession session = {0};
    bool found = false;
    ErrCode err = sdb_find_session(hub->db, bot_conn->session_id, &found, &session);
    if (err != ERR_OK || !found) {
        return (err != ERR_OK) ? err : ERR_APP_OFFLINE;
    }
    uint8_t bytes[PROTO_BOT_EVENT_SIGNED_MAX_BYTES];
    size_t len = 0;
    err = proto_bot_event_signed_bytes(event, bot_id, bytes, sizeof(bytes), &len);
    if (err == ERR_OK) {
        uint8_t key[BOT_CALLBACK_KEY_BYTES];
        bot_callback_key_from_hash(session.secret_hash, key);
        bot_callback_sign(key, bytes_make(bytes, len), event->data.bot_event.signature);
        crypto_wipe(key, sizeof(key));
    }
    crypto_wipe(&session, sizeof(session));
    return err;
}

static ErrCode apps_call_bot(Hub *hub, const HubBotCall *call) {
    const HubUser *bot = &hub->users[call->bot_index];
    const HubUser *user = &hub->users[call->user_index];
    HubConn *conn = apps_bot_conn(hub, call->bot_index);
    if (conn == NULL) {
        return ERR_APP_OFFLINE;
    }
    if (link_tx_free(conn->link) < HUB_LIVE_RESERVE_BYTES) {
        return ERR_BUSY;
    }
    Packet event = {0};
    event.type = PACKET_BOT_EVENT;
    event.data.bot_event.kind = call->kind;
    event.data.bot_event.interaction_id = apps_open_interaction(hub, call);
    event.data.bot_event.user_id = user->id;
    event.data.bot_event.channel_id = hub->channels[call->channel_index].id;
    event.data.bot_event.message_id = call->message_id;
    event.data.bot_event.issued_at_ms = hub_wall_clock_ms();
    event.data.bot_event.name = call->name;
    event.data.bot_event.user_name = str_make(user->name, user->name_len);
    event.data.bot_event.value = call->value;
    ErrCode err = apps_sign_event(hub, conn, bot->id, &event);
    if (err == ERR_OK) {
        hub_send(conn, &event);
    }
    return err;
}

static void apps_report_call(Hub *hub, HubConn *conn, const HubBotCall *call, ErrCode err) {
    if (err == ERR_OK) {
        return;
    }
    uint64_t channel_id = hub->channels[call->channel_index].id;
    ProtoDeliveryKind kind = (call->kind == PROTO_BOT_EVENT_COMMAND) ? PROTO_DELIVERY_COMMAND
                                                                     : PROTO_DELIVERY_ACTION;
    char detail[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
    snprintf(detail, sizeof(detail), "%.*s: %s", (int)call->name.len, call->name.ptr, err_str(err));
    hub_apps_note_failure(hub, kind, hub->users[call->bot_index].id, channel_id, detail);
    hub_send_error(conn, proto_error_from_err(err), channel_id);
}

static int32_t apps_caller_channel(Hub *hub, HubConn *conn, uint64_t channel_id) {
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return -1;
    }
    if (hub_refuse_if_archived(hub, conn, ch) || !hub_take_token(hub, conn, channel_id)) {
        return -1;
    }
    return ch;
}

static bool apps_bot_listens(const Hub *hub, int32_t bot, int32_t ch) {
    return bot >= 0 && hub->users[bot].is_bot && !hub->users[bot].is_banned && hub_is_member(hub, bot, ch) &&
           (hub->users[bot].bot_scopes & (uint32_t)PROTO_SCOPE_COMMANDS_HANDLE) != 0;
}

ErrCode hub_handle_command_invoke(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.command_invoke.channel_id;
    int32_t ch = apps_caller_channel(hub, conn, channel_id);
    if (ch < 0) {
        return ERR_OK;
    }
    const HubCommand *c = apps_find_command(hub, p->data.command_invoke.name);
    int32_t bot = (c != NULL) ? hub_find_user_by_id(hub, c->bot_id) : -1;
    if (!apps_bot_listens(hub, bot, ch)) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_COMMAND, channel_id);
        return ERR_OK;
    }
    HubBotCall call = {
        .bot_index = bot,
        .channel_index = ch,
        .user_index = conn->user_index,
        .kind = PROTO_BOT_EVENT_COMMAND,
        .name = p->data.command_invoke.name,
        .value = p->data.command_invoke.args,
    };
    apps_report_call(hub, conn, &call, apps_call_bot(hub, &call));
    return ERR_OK;
}

typedef struct {
    uint64_t message_id;
    uint64_t author_id;
    bool is_found;
    Card card;
} CardLookup;

static bool apps_on_card_record(const SegRecordView *record, void *userdata) {
    CardLookup *lookup = userdata;
    Packet p = {0};
    StrSlice fallback = {0};
    StrSlice json = {0};
    if (record->message_id != lookup->message_id || record->opcode != (uint8_t)PACKET_MESSAGE ||
        proto_packet_decode(record->payload, PROTO_DIR_TO_CLIENT, &p) != ERR_OK || p.type != PACKET_MESSAGE ||
        !card_split_body(p.data.message.text, &fallback, &json)) {
        return false;
    }
    lookup->author_id = record->author_id;
    lookup->is_found = card_parse(json, &lookup->card) == ERR_OK;
    return false;
}

static ErrCode apps_find_card(Hub *hub, uint64_t channel_id, uint64_t message_id, CardLookup *out) {
    bool is_redacted = false;
    ErrCode err = sdb_record_is_redacted(hub->db, message_id, &is_redacted);
    if (err != ERR_OK || is_redacted) {
        return err;
    }
    out->message_id = message_id;
    return seglog_visit_after(hub->seglog, channel_id, message_id - 1u, 1u, apps_on_card_record, out);
}

ErrCode hub_handle_card_action(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.card_action.channel_id;
    int32_t ch = apps_caller_channel(hub, conn, channel_id);
    if (ch < 0) {
        return ERR_OK;
    }
    CardLookup lookup = {0};
    ErrCode err = apps_find_card(hub, channel_id, p->data.card_action.message_id, &lookup);
    if (err != ERR_OK) {
        return err;
    }
    HubBotCall call = {
        .channel_index = ch,
        .user_index = conn->user_index,
        .kind = PROTO_BOT_EVENT_ACTION,
        .message_id = p->data.card_action.message_id,
    };
    call.bot_index = lookup.is_found ? hub_find_user_by_id(hub, lookup.author_id) : -1;
    if (!apps_bot_listens(hub, call.bot_index, ch) ||
        !card_resolve_action(&lookup.card, p->data.card_action.action_index, p->data.card_action.option_index,
                             &call.name, &call.value)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    apps_report_call(hub, conn, &call, apps_call_bot(hub, &call));
    return ERR_OK;
}

static HubInteraction *apps_find_interaction(Hub *hub, uint64_t id, uint64_t bot_id) {
    for (uint32_t i = 0; i < HUB_MAX_INTERACTIONS; i++) {
        HubInteraction *it = &hub->apps.interactions[i];
        if (it->id == id && it->bot_id == bot_id && it->responses_left > 0 && link_now_ms() < it->expires_ms) {
            return it;
        }
    }
    return NULL;
}

static ErrCode apps_send_ephemeral(Hub *hub, const HubInteraction *it, int32_t ch, StrSlice text) {
    int32_t user = hub_find_user_by_id(hub, it->user_id);
    if (user < 0 || !hub_is_member(hub, user, ch)) {
        return ERR_NOT_FOUND;
    }
    Packet p = {0};
    p.type = PACKET_EPHEMERAL;
    p.data.ephemeral.channel_id = it->channel_id;
    p.data.ephemeral.bot_id = it->bot_id;
    p.data.ephemeral.sent_at_ms = hub_wall_clock_ms();
    p.data.ephemeral.text = text;
    hub_send_to_user(hub, user, &p);
    return ERR_OK;
}

ErrCode hub_handle_bot_respond(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t bot_id = hub->users[conn->user_index].id;
    HubInteraction *it = apps_find_interaction(hub, p->data.bot_respond.interaction_id, bot_id);
    if (it == NULL) {
        hub_apps_note_failure(hub, PROTO_DELIVERY_RESPONSE, bot_id, 0, "unknown, used up or expired interaction");
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);
        return ERR_OK;
    }
    uint64_t channel_id = it->channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    ErrCode err = ERR_OK;
    if (p->data.bot_respond.is_public) {
        err = hub_apps_post(hub, conn->user_index, ch, p->data.bot_respond.text);
    } else if (hub_take_token(hub, conn, channel_id)) {
        err = apps_send_ephemeral(hub, it, ch, p->data.bot_respond.text);
    } else {
        return ERR_OK;
    }
    if (err == ERR_OK) {
        it->responses_left--;
        return ERR_OK;
    }
    hub_apps_note_failure(hub, PROTO_DELIVERY_RESPONSE, bot_id, channel_id, err_str(err));
    hub_send_error(conn, proto_error_from_err(err), channel_id);
    return ERR_OK;
}
