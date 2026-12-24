#include <string.h>

#include "net/protocol_internal.h"

static const char BOT_EVENT_DOMAIN[] = "clack-bot-event-v1";

bool proto_command_name_is_valid(StrSlice name) {
    if (name.ptr == NULL || name.len == 0 || name.len > PROTO_MAX_NAME_BYTES || name.ptr[0] == '-') {
        return false;
    }
    for (size_t i = 0; i < name.len; i++) {
        char c = name.ptr[i];
        bool is_ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!is_ok) {
            return false;
        }
    }
    return true;
}

static bool proto_v20_text_is_valid(StrSlice text, size_t max_len) {
    return text.len == 0 || (text.ptr != NULL && text.len <= max_len && utf8_is_valid(text.ptr, text.len) &&
                             !str_has_control_chars(text, true));
}

static bool proto_bot_event_kind_is_known(uint32_t kind) {
    return kind >= (uint32_t)PROTO_BOT_EVENT_COMMAND && kind <= (uint32_t)PROTO_BOT_EVENT_ACTION;
}

static bool proto_delivery_kind_is_known(uint32_t kind) {
    return kind >= (uint32_t)PROTO_DELIVERY_WEBHOOK && kind <= (uint32_t)PROTO_DELIVERY_RESPONSE;
}

static bool reader_text16(Reader *r, size_t max_len, StrSlice *out) {
    uint16_t len = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u16(r, &len) || len > max_len || !reader_take(r, len, &bytes)) {
        return false;
    }
    *out = str_make((const char *)bytes, len);
    return proto_v20_text_is_valid(*out, max_len);
}

static void writer_text16(Writer *w, StrSlice text) {
    writer_u16(w, (uint16_t)text.len);
    if (text.len > 0) {
        writer_bytes(w, text.ptr, text.len);
    }
}

static bool reader_line20(Reader *r, size_t max_len, StrSlice *out) {
    return reader_short_text(r, max_len, out) && proto_admin_text_is_valid(*out, max_len);
}

bool proto_v20_owns(PacketType type) {
    switch (type) {
    case PACKET_COMMAND_REGISTER:
    case PACKET_COMMAND_INVOKE:
    case PACKET_CARD_ACTION:
    case PACKET_BOT_RESPOND:
    case PACKET_COMMAND:
    case PACKET_EPHEMERAL:
    case PACKET_BOT_EVENT:
    case PACKET_ADMIN_BOT:
    case PACKET_ADMIN_WEBHOOK:
    case PACKET_ADMIN_DELIVERY:
        return true;
    default:
        return false;
    }
}

static bool proto_v20_event_is_valid(const Packet *p) {
    return proto_bot_event_kind_is_known((uint32_t)p->data.bot_event.kind) &&
           p->data.bot_event.interaction_id != 0 && p->data.bot_event.user_id != 0 &&
           p->data.bot_event.channel_id != 0 && p->data.bot_event.issued_at_ms > 0 &&
           p->data.bot_event.name.len > 0 &&
           proto_admin_text_is_valid(p->data.bot_event.name, PROTO_MAX_NAME_BYTES) &&
           proto_user_name_is_valid(p->data.bot_event.user_name) &&
           proto_v20_text_is_valid(p->data.bot_event.value, PROTO_MAX_COMMAND_ARGS_BYTES);
}

static bool proto_v20_admin_is_encodable(const Packet *p) {
    if (p->type == PACKET_ADMIN_BOT) {
        return p->data.admin_bot.user_id != 0 && (p->data.admin_bot.scopes & ~(uint32_t)PROTO_SCOPE_MASK) == 0 &&
               p->data.admin_bot.created_at_ms >= 0 && proto_user_name_is_valid(p->data.admin_bot.name);
    }
    if (p->type == PACKET_ADMIN_WEBHOOK) {
        return p->data.admin_webhook.webhook_id != 0 && p->data.admin_webhook.bot_id != 0 &&
               p->data.admin_webhook.channel_id != 0 && p->data.admin_webhook.created_at_ms >= 0 &&
               p->data.admin_webhook.last_used_ms >= 0 &&
               proto_admin_text_is_valid(p->data.admin_webhook.label, PROTO_MAX_NAME_BYTES);
    }
    return p->data.admin_delivery.at_ms >= 0 &&
           proto_delivery_kind_is_known((uint32_t)p->data.admin_delivery.kind) &&
           proto_admin_text_is_valid(p->data.admin_delivery.detail, PROTO_MAX_ADMIN_TEXT_BYTES);
}

bool proto_v20_is_encodable(const Packet *p) {
    switch (p->type) {
    case PACKET_COMMAND_REGISTER:
        return proto_command_name_is_valid(p->data.command_register.name) &&
               proto_admin_text_is_valid(p->data.command_register.usage, PROTO_MAX_COMMAND_USAGE_BYTES) &&
               proto_admin_text_is_valid(p->data.command_register.description, PROTO_MAX_ADMIN_TEXT_BYTES);
    case PACKET_COMMAND_INVOKE:
        return p->data.command_invoke.channel_id != 0 &&
               proto_command_name_is_valid(p->data.command_invoke.name) &&
               proto_v20_text_is_valid(p->data.command_invoke.args, PROTO_MAX_COMMAND_ARGS_BYTES);
    case PACKET_CARD_ACTION:
        return p->data.card_action.channel_id != 0 && p->data.card_action.message_id != 0;
    case PACKET_BOT_RESPOND:
        return p->data.bot_respond.interaction_id != 0 && proto_text_is_valid(p->data.bot_respond.text);
    case PACKET_COMMAND:
        return p->data.command.command_id != 0 && p->data.command.bot_id != 0 &&
               proto_command_name_is_valid(p->data.command.name) &&
               proto_admin_text_is_valid(p->data.command.usage, PROTO_MAX_COMMAND_USAGE_BYTES) &&
               proto_admin_text_is_valid(p->data.command.description, PROTO_MAX_ADMIN_TEXT_BYTES);
    case PACKET_EPHEMERAL:
        return p->data.ephemeral.channel_id != 0 && p->data.ephemeral.bot_id != 0 &&
               p->data.ephemeral.sent_at_ms >= 0 && proto_text_is_valid(p->data.ephemeral.text);
    case PACKET_BOT_EVENT:
        return proto_v20_event_is_valid(p);
    case PACKET_ADMIN_BOT:
    case PACKET_ADMIN_WEBHOOK:
    case PACKET_ADMIN_DELIVERY:
        return proto_v20_admin_is_encodable(p);
    default:
        return false;
    }
}

static void proto_v20_write_event(Writer *w, const Packet *p) {
    writer_u8(w, (uint8_t)p->data.bot_event.kind);
    writer_u64(w, p->data.bot_event.interaction_id);
    writer_u64(w, p->data.bot_event.user_id);
    writer_u64(w, p->data.bot_event.channel_id);
    writer_u64(w, p->data.bot_event.message_id);
    writer_u64(w, (uint64_t)p->data.bot_event.issued_at_ms);
    writer_short_text(w, p->data.bot_event.name);
    writer_short_text(w, p->data.bot_event.user_name);
    writer_text16(w, p->data.bot_event.value);
}

static void proto_v20_write_admin(Writer *w, const Packet *p) {
    if (p->type == PACKET_ADMIN_BOT) {
        writer_u64(w, p->data.admin_bot.user_id);
        writer_u32(w, p->data.admin_bot.scopes);
        writer_u8(w, p->data.admin_bot.is_online ? 1u : 0u);
        writer_u8(w, p->data.admin_bot.is_revoked ? 1u : 0u);
        writer_u32(w, p->data.admin_bot.channel_count);
        writer_u32(w, p->data.admin_bot.command_count);
        writer_u64(w, (uint64_t)p->data.admin_bot.created_at_ms);
        writer_name(w, p->data.admin_bot.name);
    } else if (p->type == PACKET_ADMIN_WEBHOOK) {
        writer_u64(w, p->data.admin_webhook.webhook_id);
        writer_u64(w, p->data.admin_webhook.bot_id);
        writer_u64(w, p->data.admin_webhook.channel_id);
        writer_u64(w, (uint64_t)p->data.admin_webhook.created_at_ms);
        writer_u64(w, (uint64_t)p->data.admin_webhook.last_used_ms);
        writer_u32(w, p->data.admin_webhook.delivered);
        writer_u32(w, p->data.admin_webhook.failed);
        writer_short_text(w, p->data.admin_webhook.label);
    } else {
        writer_u64(w, (uint64_t)p->data.admin_delivery.at_ms);
        writer_u8(w, (uint8_t)p->data.admin_delivery.kind);
        writer_u64(w, p->data.admin_delivery.bot_id);
        writer_u64(w, p->data.admin_delivery.channel_id);
        writer_short_text(w, p->data.admin_delivery.detail);
    }
}

void proto_v20_write_body(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_COMMAND_REGISTER:
        writer_u8(w, p->data.command_register.is_delete ? 1u : 0u);
        writer_name(w, p->data.command_register.name);
        writer_short_text(w, p->data.command_register.usage);
        writer_short_text(w, p->data.command_register.description);
        break;
    case PACKET_COMMAND_INVOKE:
        writer_u64(w, p->data.command_invoke.channel_id);
        writer_name(w, p->data.command_invoke.name);
        writer_text16(w, p->data.command_invoke.args);
        break;
    case PACKET_CARD_ACTION:
        writer_u64(w, p->data.card_action.channel_id);
        writer_u64(w, p->data.card_action.message_id);
        writer_u8(w, p->data.card_action.action_index);
        writer_u8(w, p->data.card_action.option_index);
        break;
    case PACKET_BOT_RESPOND:
        writer_u64(w, p->data.bot_respond.interaction_id);
        writer_u8(w, p->data.bot_respond.is_public ? 1u : 0u);
        writer_text16(w, p->data.bot_respond.text);
        break;
    case PACKET_COMMAND:
        writer_u64(w, p->data.command.command_id);
        writer_u64(w, p->data.command.bot_id);
        writer_u8(w, p->data.command.is_deleted ? 1u : 0u);
        writer_name(w, p->data.command.name);
        writer_short_text(w, p->data.command.usage);
        writer_short_text(w, p->data.command.description);
        break;
    case PACKET_EPHEMERAL:
        writer_u64(w, p->data.ephemeral.channel_id);
        writer_u64(w, p->data.ephemeral.bot_id);
        writer_u64(w, (uint64_t)p->data.ephemeral.sent_at_ms);
        writer_text16(w, p->data.ephemeral.text);
        break;
    case PACKET_BOT_EVENT:
        proto_v20_write_event(w, p);
        writer_bytes(w, p->data.bot_event.signature, PROTO_BOT_SIGNATURE_BYTES);
        break;
    case PACKET_ADMIN_BOT:
    case PACKET_ADMIN_WEBHOOK:
    case PACKET_ADMIN_DELIVERY:
        proto_v20_write_admin(w, p);
        break;
    default:
        break;
    }
}

ErrCode proto_bot_event_signed_bytes(const Packet *p, uint64_t bot_id, uint8_t *out, size_t cap, size_t *out_len) {
    if (p == NULL || out == NULL || out_len == NULL || p->type != PACKET_BOT_EVENT || bot_id == 0 ||
        !proto_v20_event_is_valid(p)) {
        return ERR_INVALID_ARG;
    }
    Writer w = {.out = out, .cap = cap};
    writer_bytes(&w, BOT_EVENT_DOMAIN, sizeof(BOT_EVENT_DOMAIN) - 1u);
    writer_u64(&w, bot_id);
    proto_v20_write_event(&w, p);
    if (w.has_overflowed) {
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = w.pos;
    return ERR_OK;
}

bool proto_v20_decode_to_server(Reader *r, Packet *p) {
    switch (p->type) {
    case PACKET_COMMAND_REGISTER:
        return reader_bool(r, &p->data.command_register.is_delete) &&
               reader_name(r, &p->data.command_register.name) &&
               proto_command_name_is_valid(p->data.command_register.name) &&
               reader_line20(r, PROTO_MAX_COMMAND_USAGE_BYTES, &p->data.command_register.usage) &&
               reader_line20(r, PROTO_MAX_ADMIN_TEXT_BYTES, &p->data.command_register.description);
    case PACKET_COMMAND_INVOKE:
        return reader_id(r, &p->data.command_invoke.channel_id) && reader_name(r, &p->data.command_invoke.name) &&
               proto_command_name_is_valid(p->data.command_invoke.name) &&
               reader_text16(r, PROTO_MAX_COMMAND_ARGS_BYTES, &p->data.command_invoke.args);
    case PACKET_CARD_ACTION:
        return reader_id(r, &p->data.card_action.channel_id) && reader_id(r, &p->data.card_action.message_id) &&
               reader_u8(r, &p->data.card_action.action_index) && reader_u8(r, &p->data.card_action.option_index);
    case PACKET_BOT_RESPOND:
        return reader_id(r, &p->data.bot_respond.interaction_id) &&
               reader_bool(r, &p->data.bot_respond.is_public) &&
               reader_text16(r, PROTO_MAX_TEXT_BYTES, &p->data.bot_respond.text) &&
               p->data.bot_respond.text.len > 0;
    default:
        return false;
    }
}

static bool reader_bot_event(Reader *r, Packet *p) {
    uint8_t kind = 0;
    if (!reader_u8(r, &kind) || !proto_bot_event_kind_is_known(kind)) {
        return false;
    }
    p->data.bot_event.kind = (ProtoBotEventKind)kind;
    return reader_id(r, &p->data.bot_event.interaction_id) && reader_id(r, &p->data.bot_event.user_id) &&
           reader_id(r, &p->data.bot_event.channel_id) && reader_u64(r, &p->data.bot_event.message_id) &&
           reader_time_ms(r, &p->data.bot_event.issued_at_ms) &&
           reader_line20(r, PROTO_MAX_NAME_BYTES, &p->data.bot_event.name) &&
           reader_line20(r, PROTO_MAX_NAME_BYTES, &p->data.bot_event.user_name) &&
           reader_text16(r, PROTO_MAX_COMMAND_ARGS_BYTES, &p->data.bot_event.value) &&
           reader_fixed_bytes(r, p->data.bot_event.signature, PROTO_BOT_SIGNATURE_BYTES) &&
           proto_v20_event_is_valid(p);
}

static bool reader_admin_bot(Reader *r, Packet *p) {
    return reader_id(r, &p->data.admin_bot.user_id) && reader_u32(r, &p->data.admin_bot.scopes) &&
           reader_bool(r, &p->data.admin_bot.is_online) && reader_bool(r, &p->data.admin_bot.is_revoked) &&
           reader_u32(r, &p->data.admin_bot.channel_count) && reader_u32(r, &p->data.admin_bot.command_count) &&
           reader_time_ms(r, &p->data.admin_bot.created_at_ms) && reader_name(r, &p->data.admin_bot.name) &&
           proto_v20_admin_is_encodable(p);
}

static bool reader_admin_webhook(Reader *r, Packet *p) {
    return reader_id(r, &p->data.admin_webhook.webhook_id) && reader_id(r, &p->data.admin_webhook.bot_id) &&
           reader_id(r, &p->data.admin_webhook.channel_id) &&
           reader_time_ms(r, &p->data.admin_webhook.created_at_ms) &&
           reader_time_ms(r, &p->data.admin_webhook.last_used_ms) &&
           reader_u32(r, &p->data.admin_webhook.delivered) && reader_u32(r, &p->data.admin_webhook.failed) &&
           reader_line20(r, PROTO_MAX_NAME_BYTES, &p->data.admin_webhook.label);
}

static bool reader_admin_delivery(Reader *r, Packet *p) {
    uint8_t kind = 0;
    if (!reader_time_ms(r, &p->data.admin_delivery.at_ms) || !reader_u8(r, &kind) ||
        !proto_delivery_kind_is_known(kind)) {
        return false;
    }
    p->data.admin_delivery.kind = (ProtoDeliveryKind)kind;
    return reader_u64(r, &p->data.admin_delivery.bot_id) && reader_u64(r, &p->data.admin_delivery.channel_id) &&
           reader_line20(r, PROTO_MAX_ADMIN_TEXT_BYTES, &p->data.admin_delivery.detail);
}

bool proto_v20_decode_to_client(Reader *r, Packet *p) {
    switch (p->type) {
    case PACKET_COMMAND:
        return reader_id(r, &p->data.command.command_id) && reader_id(r, &p->data.command.bot_id) &&
               reader_bool(r, &p->data.command.is_deleted) && reader_name(r, &p->data.command.name) &&
               proto_command_name_is_valid(p->data.command.name) &&
               reader_line20(r, PROTO_MAX_COMMAND_USAGE_BYTES, &p->data.command.usage) &&
               reader_line20(r, PROTO_MAX_ADMIN_TEXT_BYTES, &p->data.command.description);
    case PACKET_EPHEMERAL:
        return reader_id(r, &p->data.ephemeral.channel_id) && reader_id(r, &p->data.ephemeral.bot_id) &&
               reader_time_ms(r, &p->data.ephemeral.sent_at_ms) &&
               reader_text16(r, PROTO_MAX_TEXT_BYTES, &p->data.ephemeral.text) && p->data.ephemeral.text.len > 0;
    case PACKET_BOT_EVENT:      return reader_bot_event(r, p);
    case PACKET_ADMIN_BOT:      return reader_admin_bot(r, p);
    case PACKET_ADMIN_WEBHOOK:  return reader_admin_webhook(r, p);
    case PACKET_ADMIN_DELIVERY: return reader_admin_delivery(r, p);
    default:
        return false;
    }
}

void proto_v20_frame_header(const Packet *p, ProtoFrameHeader *hdr) {
    switch (p->type) {
    case PACKET_COMMAND_INVOKE:
        hdr->channel_id = p->data.command_invoke.channel_id;
        break;
    case PACKET_CARD_ACTION:
        hdr->channel_id = p->data.card_action.channel_id;
        hdr->message_id = p->data.card_action.message_id;
        break;
    case PACKET_EPHEMERAL:
        hdr->channel_id = p->data.ephemeral.channel_id;
        break;
    case PACKET_BOT_EVENT:
        hdr->channel_id = p->data.bot_event.channel_id;
        hdr->message_id = p->data.bot_event.message_id;
        break;
    default:
        break;
    }
}
