#include "enterprise/admin_api.h"
#include "enterprise/fed_api.h"
#include "enterprise/moderation_api.h"
#include "features/account/account_api.h"
#include "features/apps/apps_api.h"
#include "features/auth/auth_api.h"
#include "features/calls/calls_api.h"
#include "features/channels/channels_api.h"
#include "features/docs/docs_api.h"
#include "features/media/media_api.h"
#include "features/productivity/productivity_api.h"
#include "hub/hub_routes.h"
#include <string.h>
#include <time.h>
#include "hub/hub_ctx.h"
#include "features/messaging/messaging_api.h"

static ErrCode route_sign_out(Hub *hub, HubConn *conn, const Packet *packet) {
    (void)packet;
    return hub_handle_sign_out(hub, conn);
}

static ErrCode route_invite_link_list(Hub *hub, HubConn *conn, const Packet *packet) {
    (void)packet;
    return hub_handle_invite_link_list(hub, conn);
}

static ErrCode route_scheduled_list(Hub *hub, HubConn *conn, const Packet *packet) {
    (void)packet;
    return hub_handle_scheduled_list(hub, conn);
}

static ErrCode route_channel_list_public(Hub *hub, HubConn *conn, const Packet *packet) {
    (void)packet;
    return hub_handle_channel_list_public(hub, conn);
}

static const HubRoute HUB_ROUTES[HUB_ROUTE_SLOTS] = {
    [PACKET_AUTH]                  = {.access = HUB_ROUTE_PRE_AUTH, .handle = hub_handle_auth},
    [PACKET_CREATE_CHANNEL]        = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_create_channel},
    [PACKET_INVITE]                = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_invite},
    [PACKET_SEND_TEXT]             = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_send_text},
    [PACKET_SYNC]                  = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_sync},
    [PACKET_SEND_ATTACHMENT]       = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_send_attachment},
    [PACKET_REACT]                 = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_react},
    [PACKET_EMOTE_ADD]             = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_emote_add},
    [PACKET_SET_PROFILE]           = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_set_profile},
    [PACKET_SET_AVATAR]            = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_set_avatar},
    [PACKET_SIGN_OUT]              = {.access = HUB_ROUTE_CHAT, .handle = route_sign_out},
    [PACKET_OPEN_DM]               = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_open_dm},
    [PACKET_CALL_START]            = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_call_start},
    [PACKET_CALL_ACCEPT]           = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_call_accept},
    [PACKET_CALL_HANGUP]           = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_call_hangup},
    [PACKET_CALL_MEDIA_STATE]      = {.access = HUB_ROUTE_CHAT, .limit = HUB_ROUTE_LIMIT_SIGNAL, .handle = hub_handle_call_media_state},
    [PACKET_PUBLISH_IDENTITY]      = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_publish_identity},
    [PACKET_SEND_E2EE]             = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_send_e2ee},
    [PACKET_LEAVE_CHANNEL]         = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_leave_channel},
    [PACKET_KICK]                  = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_kick},
    [PACKET_SEND_SENDER_KEY]       = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_send_sender_key},
    [PACKET_INVITE_LINK_CREATE]    = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_invite_link_create},
    [PACKET_INVITE_LINK_REVOKE]    = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_invite_link_revoke},
    [PACKET_INVITE_LINK_LIST]      = {.access = HUB_ROUTE_CHAT, .handle = route_invite_link_list},
    [PACKET_PIN_SET]               = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_pin_set},
    [PACKET_TYPING]                = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_typing},
    [PACKET_READ_CURSOR]           = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_read_cursor},
    [PACKET_SCHEDULED_CREATE]      = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_scheduled_create},
    [PACKET_SCHEDULED_CANCEL]      = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_scheduled_cancel},
    [PACKET_SCHEDULED_LIST]        = {.access = HUB_ROUTE_CHAT, .handle = route_scheduled_list},
    [PACKET_BOOKMARK_SYNC]         = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_bookmark_sync},
    [PACKET_SET_PRESENCE]          = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_set_presence},
    [PACKET_USER_GROUP_SET]        = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_user_group_set},
    [PACKET_CHANGE_PASSWORD]       = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_change_password},
    [PACKET_DELETE_ACCOUNT]        = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_delete_account},
    [PACKET_TOTP]                  = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_totp},
    [PACKET_KEY_BACKUP]            = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_key_backup},
    [PACKET_DEVICE_LINK]           = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_device_link},
    [PACKET_CHANNEL_LIST_PUBLIC]   = {.access = HUB_ROUTE_CHAT, .handle = route_channel_list_public},
    [PACKET_CHANNEL_JOIN]          = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_channel_join},
    [PACKET_CHANNEL_UPDATE]        = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_channel_update},
    [PACKET_OPEN_GROUP_DM]         = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_open_group_dm},
    [PACKET_CONVERT_GROUP_DM]      = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_convert_group_dm},
    [PACKET_GUEST_INVITE_CREATE]   = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_guest_invite_create},
    [PACKET_DOC_SYNC]              = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_doc_sync},
    [PACKET_SIDEBAR_SYNC]          = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_sidebar_sync},
    [PACKET_DOC_OP]                = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_doc_op},
    [PACKET_BACKFILL_ALL]          = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_backfill_all},
    [PACKET_HUDDLE_START]          = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_huddle_start},
    [PACKET_HUDDLE_JOIN]           = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_huddle_join},
    [PACKET_HUDDLE_LEAVE]          = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_huddle_leave},
    [PACKET_HUDDLE_STATE]          = {.access = HUB_ROUTE_CHAT, .limit = HUB_ROUTE_LIMIT_SIGNAL, .handle = hub_handle_huddle_state},
    [PACKET_HUDDLE_KEY]            = {.access = HUB_ROUTE_CHAT, .limit = HUB_ROUTE_LIMIT_SIGNAL, .handle = hub_handle_huddle_key},
    [PACKET_ADMIN]                 = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_admin},
    [PACKET_REPORT_MESSAGE]        = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_report_message},
    [PACKET_COMMAND_REGISTER]      = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_command_register},
    [PACKET_COMMAND_INVOKE]        = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_command_invoke},
    [PACKET_CARD_ACTION]           = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_card_action},
    [PACKET_BOT_RESPOND]           = {.access = HUB_ROUTE_CHAT, .handle = hub_handle_bot_respond},
    [PACKET_FED]                   = {.access = HUB_ROUTE_FED, .handle = hub_fed_on_packet},
    [PACKET_TOTP_VERIFY]           = {.access = HUB_ROUTE_TOTP, .handle = hub_handle_totp_verify},
    [PACKET_BLOB_PUT]              = {.access = HUB_ROUTE_DATA, .handle = hub_handle_blob_put},
    [PACKET_BLOB_CHUNK]            = {.access = HUB_ROUTE_DATA, .handle = hub_handle_blob_chunk},
    [PACKET_BLOB_GET]              = {.access = HUB_ROUTE_DATA, .handle = hub_handle_blob_get},
    [PACKET_WELCOME]               = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_USER]                  = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_CHANNEL]               = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_MEMBER]                = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_MESSAGE]               = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_SYNC_DONE]             = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_ERROR]                 = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_BLOB_PUT_READY]        = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_BLOB_PUT_DONE]         = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_BLOB_DATA]             = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_BLOB_ERROR]            = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_EMOTE]                 = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_REACTION]              = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_PROFILE]               = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_CALL_RING]             = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_CALL_ANSWERED]         = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_CALL_ENDED]            = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_CALL_STATE]            = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_MESSAGE_ACK]           = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_IDENTITY_KEY]          = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_E2EE_MESSAGE]          = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_MEMBER_LEFT]           = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_SENDER_KEY]            = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_WORKSPACE_INFO]        = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_INVITE_LINK]           = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_INVITE_LINK_LIST_DONE] = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_PIN_UPDATE]            = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_SCHEDULED_ITEM]        = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_SCHEDULED_LIST_DONE]   = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_USER_GROUP]            = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_CHANNEL_DIRECTORY]     = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_CHANNEL_LIST_DONE]     = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_CHANNEL_REMOVED]       = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_DOC_SYNC_DONE]         = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_BACKFILL_DONE]         = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_HUDDLE_PARTICIPANTS]   = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_ADMIN_RESULT]          = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_ADMIN_USER]            = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_ADMIN_AUDIT]           = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_ADMIN_REPORT]          = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_ADMIN_STATS]           = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_ADMIN_LIST_DONE]       = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_MODERATION]            = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_COMMAND]               = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_EPHEMERAL]             = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_BOT_EVENT]             = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_ADMIN_BOT]             = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_ADMIN_WEBHOOK]         = {.access = HUB_ROUTE_OUTBOUND},
    [PACKET_ADMIN_DELIVERY]        = {.access = HUB_ROUTE_OUTBOUND},
};

static const HubRoute HUB_ROUTE_REJECT = {.access = HUB_ROUTE_UNSET};

const HubRoute *hub_route_find(PacketType type) {
    size_t index = (size_t)type;
    if (index >= HUB_ROUTE_SLOTS) {
        return &HUB_ROUTE_REJECT;
    }
    return &HUB_ROUTES[index];
}

HubConnPhase hub_conn_phase(const HubConn *conn) {
    if (conn->is_fed) {
        return HUB_CONN_FED;
    }
    if (conn->is_totp_pending) {
        return HUB_CONN_TOTP_PENDING;
    }
    if (conn->is_auth_pending) {
        return HUB_CONN_AUTH_PENDING;
    }
    if (conn->user_index < 0) {
        return HUB_CONN_UNAUTHED;
    }
    return conn->is_data ? HUB_CONN_DATA : HUB_CONN_CHAT;
}

static bool hub_phase_accepts(HubRouteAccess access, HubConnPhase phase) {
    switch (phase) {
    case HUB_CONN_FED:          return false;
    case HUB_CONN_TOTP_PENDING: return access == HUB_ROUTE_TOTP;
    case HUB_CONN_AUTH_PENDING: return false;
    case HUB_CONN_UNAUTHED:     return access == HUB_ROUTE_PRE_AUTH;
    case HUB_CONN_DATA:         return access == HUB_ROUTE_DATA;
    case HUB_CONN_CHAT:         return access == HUB_ROUTE_CHAT;
    }
    return false;
}

bool hub_route_admits(HubRouteAccess access, HubConnPhase phase) {
    switch (access) {
    case HUB_ROUTE_UNSET:    return false;
    case HUB_ROUTE_OUTBOUND: return false;
    case HUB_ROUTE_FED:      return true;
    case HUB_ROUTE_PRE_AUTH:
    case HUB_ROUTE_TOTP:
    case HUB_ROUTE_CHAT:
    case HUB_ROUTE_DATA:
        return hub_phase_accepts(access, phase);
    }
    return false;
}

static const RateLimit HUB_SIGNAL_RATE = {
    .burst = HUB_SIGNAL_BURST,
    .per_second = HUB_SIGNAL_PER_SECOND,
};

void hub_route_init_conn(HubConn *conn, int64_t now_ms) {
    rate_bucket_init(&conn->signal_bucket, &HUB_SIGNAL_RATE, now_ms);
}

bool hub_route_within_limit(HubConn *conn, HubRouteLimit limit, int64_t now_ms) {
    switch (limit) {
    case HUB_ROUTE_LIMIT_NONE:
        return true;
    case HUB_ROUTE_LIMIT_SIGNAL:
        return rate_bucket_take(&conn->signal_bucket, &HUB_SIGNAL_RATE, now_ms);
    }
    return false;
}

ErrCode hub_handle_packet(Hub *hub, HubConn *conn, const Packet *packet) {
    if (conn->should_close) {
        return ERR_OK;
    }
    const HubRoute *route = hub_route_find(packet->type);
    if (!hub_route_admits(route->access, hub_conn_phase(conn))) {
        return ERR_MALFORMED_PACKET;
    }
    if (!hub_route_within_limit(conn, route->limit, link_now_ms())) {
        return ERR_OK;
    }
    if (!hub_bot_may_send(hub, conn, packet->type)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);
        return ERR_OK;
    }
    return route->handle(hub, conn, packet);
}
