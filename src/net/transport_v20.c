#include <stdlib.h>
#include <string.h>

#include "net/transport_internal.h"

static void v20_copy(char *out, size_t cap, StrSlice text) {
    size_t len = (text.len < cap) ? text.len : cap - 1u;
    if (len > 0) {
        memcpy(out, text.ptr, len);
    }
    out[len] = '\0';
}

static ErrCode v20_dup(StrSlice text, char **out, size_t *out_len) {
    char *copy = malloc(text.len + 1u);
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    if (text.len > 0) {
        memcpy(copy, text.ptr, text.len);
    }
    copy[text.len] = '\0';
    *out = copy;
    *out_len = text.len;
    return ERR_OK;
}

static bool v20_args_are_valid(StrSlice args) {
    return args.len == 0 || (args.ptr != NULL && args.len <= PROTO_MAX_COMMAND_ARGS_BYTES &&
                             utf8_is_valid(args.ptr, args.len) && !str_has_control_chars(args, true));
}

ErrCode net_command_make_command_register(StrSlice name, StrSlice usage, StrSlice description, bool is_delete,
                                          NetCommand *out_cmd) {
    if (out_cmd == NULL || !proto_command_name_is_valid(name) ||
        !proto_admin_text_is_valid(usage, PROTO_MAX_COMMAND_USAGE_BYTES) ||
        !proto_admin_text_is_valid(description, PROTO_MAX_ADMIN_TEXT_BYTES)) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {.type = NET_CMD_COMMAND_REGISTER};
    cmd.data.command_register.is_delete = is_delete;
    v20_copy(cmd.data.command_register.name, sizeof(cmd.data.command_register.name), name);
    v20_copy(cmd.data.command_register.usage, sizeof(cmd.data.command_register.usage), usage);
    v20_copy(cmd.data.command_register.description, sizeof(cmd.data.command_register.description), description);
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_command_invoke(uint64_t channel_id, StrSlice name, StrSlice args, NetCommand *out_cmd) {
    if (out_cmd == NULL || channel_id == 0 || !proto_command_name_is_valid(name) || !v20_args_are_valid(args)) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {.type = NET_CMD_COMMAND_INVOKE};
    cmd.data.command_invoke.channel_id = channel_id;
    v20_copy(cmd.data.command_invoke.name, sizeof(cmd.data.command_invoke.name), name);
    ErrCode err = v20_dup(args, &cmd.data.command_invoke.args, &cmd.data.command_invoke.args_len);
    if (err == ERR_OK) {
        *out_cmd = cmd;
    }
    return err;
}

ErrCode net_command_make_card_action(uint64_t channel_id, uint64_t message_id, uint8_t action_index,
                                     uint8_t option_index, NetCommand *out_cmd) {
    if (out_cmd == NULL || channel_id == 0 || message_id == 0) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {.type = NET_CMD_CARD_ACTION};
    cmd.data.card_action.channel_id = channel_id;
    cmd.data.card_action.message_id = message_id;
    cmd.data.card_action.action_index = action_index;
    cmd.data.card_action.option_index = option_index;
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_bot_respond(uint64_t interaction_id, bool is_public, StrSlice text, NetCommand *out_cmd) {
    if (out_cmd == NULL || interaction_id == 0 || !proto_text_is_valid(text)) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {.type = NET_CMD_BOT_RESPOND};
    cmd.data.bot_respond.interaction_id = interaction_id;
    cmd.data.bot_respond.is_public = is_public;
    ErrCode err = v20_dup(text, &cmd.data.bot_respond.text, &cmd.data.bot_respond.text_len);
    if (err == ERR_OK) {
        *out_cmd = cmd;
    }
    return err;
}

void net_v20_command_to_packet(const NetCommand *cmd, Packet *p) {
    switch (cmd->type) {
    case NET_CMD_COMMAND_REGISTER:
        p->type = PACKET_COMMAND_REGISTER;
        p->data.command_register.is_delete = cmd->data.command_register.is_delete;
        p->data.command_register.name = str_from_cstr(cmd->data.command_register.name);
        p->data.command_register.usage = str_from_cstr(cmd->data.command_register.usage);
        p->data.command_register.description = str_from_cstr(cmd->data.command_register.description);
        break;
    case NET_CMD_COMMAND_INVOKE:
        p->type = PACKET_COMMAND_INVOKE;
        p->data.command_invoke.channel_id = cmd->data.command_invoke.channel_id;
        p->data.command_invoke.name = str_from_cstr(cmd->data.command_invoke.name);
        p->data.command_invoke.args = str_make(cmd->data.command_invoke.args, cmd->data.command_invoke.args_len);
        break;
    case NET_CMD_CARD_ACTION:
        p->type = PACKET_CARD_ACTION;
        p->data.card_action.channel_id = cmd->data.card_action.channel_id;
        p->data.card_action.message_id = cmd->data.card_action.message_id;
        p->data.card_action.action_index = cmd->data.card_action.action_index;
        p->data.card_action.option_index = cmd->data.card_action.option_index;
        break;
    case NET_CMD_BOT_RESPOND:
        p->type = PACKET_BOT_RESPOND;
        p->data.bot_respond.interaction_id = cmd->data.bot_respond.interaction_id;
        p->data.bot_respond.is_public = cmd->data.bot_respond.is_public;
        p->data.bot_respond.text = str_make(cmd->data.bot_respond.text, cmd->data.bot_respond.text_len);
        break;
    default:
        break;
    }
}

void net_v20_command_release(NetCommand *cmd) {
    if (cmd->type == NET_CMD_COMMAND_INVOKE) {
        free(cmd->data.command_invoke.args);
        cmd->data.command_invoke.args = NULL;
    } else if (cmd->type == NET_CMD_BOT_RESPOND) {
        free(cmd->data.bot_respond.text);
        cmd->data.bot_respond.text = NULL;
    }
}

static ErrCode net_v20_on_bot_event(const Packet *p, NetEvent *evt) {
    evt->type = NET_EVT_BOT_EVENT;
    evt->data.bot_event.kind = p->data.bot_event.kind;
    evt->data.bot_event.interaction_id = p->data.bot_event.interaction_id;
    evt->data.bot_event.user_id = p->data.bot_event.user_id;
    evt->data.bot_event.channel_id = p->data.bot_event.channel_id;
    evt->data.bot_event.message_id = p->data.bot_event.message_id;
    evt->data.bot_event.issued_at_ms = p->data.bot_event.issued_at_ms;
    v20_copy(evt->data.bot_event.name, sizeof(evt->data.bot_event.name), p->data.bot_event.name);
    v20_copy(evt->data.bot_event.user_name, sizeof(evt->data.bot_event.user_name), p->data.bot_event.user_name);
    memcpy(evt->data.bot_event.signature, p->data.bot_event.signature, PROTO_BOT_SIGNATURE_BYTES);
    return v20_dup(p->data.bot_event.value, &evt->data.bot_event.value, &evt->data.bot_event.value_len);
}

static void net_v20_on_admin(const Packet *p, NetEvent *evt) {
    if (p->type == PACKET_ADMIN_BOT) {
        evt->type = NET_EVT_ADMIN_BOT;
        evt->data.admin_bot.user_id = p->data.admin_bot.user_id;
        evt->data.admin_bot.scopes = p->data.admin_bot.scopes;
        evt->data.admin_bot.is_online = p->data.admin_bot.is_online;
        evt->data.admin_bot.is_revoked = p->data.admin_bot.is_revoked;
        evt->data.admin_bot.channel_count = p->data.admin_bot.channel_count;
        evt->data.admin_bot.command_count = p->data.admin_bot.command_count;
        evt->data.admin_bot.created_at_ms = p->data.admin_bot.created_at_ms;
        v20_copy(evt->data.admin_bot.name, sizeof(evt->data.admin_bot.name), p->data.admin_bot.name);
    } else if (p->type == PACKET_ADMIN_WEBHOOK) {
        evt->type = NET_EVT_ADMIN_WEBHOOK;
        evt->data.admin_webhook.webhook_id = p->data.admin_webhook.webhook_id;
        evt->data.admin_webhook.bot_id = p->data.admin_webhook.bot_id;
        evt->data.admin_webhook.channel_id = p->data.admin_webhook.channel_id;
        evt->data.admin_webhook.created_at_ms = p->data.admin_webhook.created_at_ms;
        evt->data.admin_webhook.last_used_ms = p->data.admin_webhook.last_used_ms;
        evt->data.admin_webhook.delivered = p->data.admin_webhook.delivered;
        evt->data.admin_webhook.failed = p->data.admin_webhook.failed;
        v20_copy(evt->data.admin_webhook.label, sizeof(evt->data.admin_webhook.label), p->data.admin_webhook.label);
    } else {
        evt->type = NET_EVT_ADMIN_DELIVERY;
        evt->data.admin_delivery.at_ms = p->data.admin_delivery.at_ms;
        evt->data.admin_delivery.kind = p->data.admin_delivery.kind;
        evt->data.admin_delivery.bot_id = p->data.admin_delivery.bot_id;
        evt->data.admin_delivery.channel_id = p->data.admin_delivery.channel_id;
        v20_copy(evt->data.admin_delivery.detail, sizeof(evt->data.admin_delivery.detail),
                 p->data.admin_delivery.detail);
    }
}

ErrCode net_v20_on_packet(const Packet *p, NetEvent *evt) {
    switch (p->type) {
    case PACKET_COMMAND:
        evt->type = NET_EVT_COMMAND;
        evt->data.command.command_id = p->data.command.command_id;
        evt->data.command.bot_id = p->data.command.bot_id;
        evt->data.command.is_deleted = p->data.command.is_deleted;
        v20_copy(evt->data.command.name, sizeof(evt->data.command.name), p->data.command.name);
        v20_copy(evt->data.command.usage, sizeof(evt->data.command.usage), p->data.command.usage);
        v20_copy(evt->data.command.description, sizeof(evt->data.command.description),
                 p->data.command.description);
        return ERR_OK;
    case PACKET_EPHEMERAL:
        evt->type = NET_EVT_EPHEMERAL;
        evt->data.ephemeral.channel_id = p->data.ephemeral.channel_id;
        evt->data.ephemeral.bot_id = p->data.ephemeral.bot_id;
        evt->data.ephemeral.sent_at_ms = p->data.ephemeral.sent_at_ms;
        return v20_dup(p->data.ephemeral.text, &evt->data.ephemeral.text, &evt->data.ephemeral.text_len);
    case PACKET_BOT_EVENT:
        return net_v20_on_bot_event(p, evt);
    case PACKET_ADMIN_BOT:
    case PACKET_ADMIN_WEBHOOK:
    case PACKET_ADMIN_DELIVERY:
        net_v20_on_admin(p, evt);
        return ERR_OK;
    default:
        return ERR_MALFORMED_PACKET;
    }
}

void net_v20_event_release(NetEvent *evt) {
    if (evt->type == NET_EVT_EPHEMERAL) {
        free(evt->data.ephemeral.text);
        evt->data.ephemeral.text = NULL;
    } else if (evt->type == NET_EVT_BOT_EVENT) {
        free(evt->data.bot_event.value);
        evt->data.bot_event.value = NULL;
    }
}
