#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hub/hub_routes.h"
#include "test_util.h"

static bool packet_type_is_known(PacketType type) {
    switch (type) {
    case PACKET_AUTH:
    case PACKET_CREATE_CHANNEL:
    case PACKET_INVITE:
    case PACKET_SEND_TEXT:
    case PACKET_SYNC:
    case PACKET_SEND_ATTACHMENT:
    case PACKET_BLOB_PUT:
    case PACKET_BLOB_CHUNK:
    case PACKET_BLOB_GET:
    case PACKET_REACT:
    case PACKET_EMOTE_ADD:
    case PACKET_SET_PROFILE:
    case PACKET_SET_AVATAR:
    case PACKET_SIGN_OUT:
    case PACKET_OPEN_DM:
    case PACKET_CALL_START:
    case PACKET_CALL_ACCEPT:
    case PACKET_CALL_HANGUP:
    case PACKET_CALL_MEDIA_STATE:
    case PACKET_PUBLISH_IDENTITY:
    case PACKET_SEND_E2EE:
    case PACKET_LEAVE_CHANNEL:
    case PACKET_KICK:
    case PACKET_SEND_SENDER_KEY:
    case PACKET_INVITE_LINK_CREATE:
    case PACKET_INVITE_LINK_REVOKE:
    case PACKET_INVITE_LINK_LIST:
    case PACKET_PIN_SET:
    case PACKET_TYPING:
    case PACKET_READ_CURSOR:
    case PACKET_SCHEDULED_CREATE:
    case PACKET_SCHEDULED_CANCEL:
    case PACKET_SCHEDULED_LIST:
    case PACKET_BOOKMARK_SYNC:
    case PACKET_SET_PRESENCE:
    case PACKET_USER_GROUP_SET:
    case PACKET_CHANGE_PASSWORD:
    case PACKET_DELETE_ACCOUNT:
    case PACKET_TOTP:
    case PACKET_TOTP_VERIFY:
    case PACKET_KEY_BACKUP:
    case PACKET_DEVICE_LINK:
    case PACKET_CHANNEL_LIST_PUBLIC:
    case PACKET_CHANNEL_JOIN:
    case PACKET_CHANNEL_UPDATE:
    case PACKET_OPEN_GROUP_DM:
    case PACKET_CONVERT_GROUP_DM:
    case PACKET_GUEST_INVITE_CREATE:
    case PACKET_DOC_SYNC:
    case PACKET_SIDEBAR_SYNC:
    case PACKET_DOC_OP:
    case PACKET_FED:
    case PACKET_BACKFILL_ALL:
    case PACKET_HUDDLE_START:
    case PACKET_HUDDLE_JOIN:
    case PACKET_HUDDLE_LEAVE:
    case PACKET_HUDDLE_STATE:
    case PACKET_HUDDLE_KEY:
    case PACKET_ADMIN:
    case PACKET_REPORT_MESSAGE:
    case PACKET_WELCOME:
    case PACKET_USER:
    case PACKET_CHANNEL:
    case PACKET_MEMBER:
    case PACKET_MESSAGE:
    case PACKET_SYNC_DONE:
    case PACKET_ERROR:
    case PACKET_BLOB_PUT_READY:
    case PACKET_BLOB_PUT_DONE:
    case PACKET_BLOB_DATA:
    case PACKET_BLOB_ERROR:
    case PACKET_EMOTE:
    case PACKET_REACTION:
    case PACKET_PROFILE:
    case PACKET_CALL_RING:
    case PACKET_CALL_ANSWERED:
    case PACKET_CALL_ENDED:
    case PACKET_CALL_STATE:
    case PACKET_MESSAGE_ACK:
    case PACKET_IDENTITY_KEY:
    case PACKET_E2EE_MESSAGE:
    case PACKET_MEMBER_LEFT:
    case PACKET_SENDER_KEY:
    case PACKET_WORKSPACE_INFO:
    case PACKET_INVITE_LINK:
    case PACKET_INVITE_LINK_LIST_DONE:
    case PACKET_PIN_UPDATE:
    case PACKET_SCHEDULED_ITEM:
    case PACKET_SCHEDULED_LIST_DONE:
    case PACKET_USER_GROUP:
    case PACKET_CHANNEL_DIRECTORY:
    case PACKET_CHANNEL_LIST_DONE:
    case PACKET_CHANNEL_REMOVED:
    case PACKET_DOC_SYNC_DONE:
    case PACKET_BACKFILL_DONE:
    case PACKET_HUDDLE_PARTICIPANTS:
    case PACKET_ADMIN_RESULT:
    case PACKET_ADMIN_USER:
    case PACKET_ADMIN_AUDIT:
    case PACKET_ADMIN_REPORT:
    case PACKET_ADMIN_STATS:
    case PACKET_ADMIN_LIST_DONE:
    case PACKET_MODERATION:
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
    }
    return false;
}

static void test_every_known_type_is_routed_or_outbound(void) {
    for (int value = 0; value < (int)HUB_ROUTE_SLOTS; value++) {
        PacketType type = (PacketType)value;
        const HubRoute *route = hub_route_find(type);
        if (!packet_type_is_known(type)) {
            CHECK(route->access == HUB_ROUTE_UNSET);
            CHECK(route->handle == NULL);
            continue;
        }
        CHECK(route->access != HUB_ROUTE_UNSET);
        bool is_outbound = (route->access == HUB_ROUTE_OUTBOUND);
        CHECK(is_outbound == (route->handle == NULL));
    }
}

static void test_client_requests_have_handlers(void) {
    for (int value = (int)PACKET_AUTH; value <= (int)PACKET_REPORT_MESSAGE; value++) {
        PacketType type = (PacketType)value;
        if (packet_type_is_known(type)) {
            CHECK(hub_route_find(type)->handle != NULL);
        }
    }
}

static void test_out_of_range_type_is_rejected(void) {
    const HubRoute *route = hub_route_find((PacketType)1000);
    CHECK(route->access == HUB_ROUTE_UNSET);
    CHECK(route->handle == NULL);
    CHECK(!hub_route_admits(route->access, HUB_CONN_CHAT));
}

static void test_special_routes(void) {
    CHECK(hub_route_find(PACKET_AUTH)->access == HUB_ROUTE_PRE_AUTH);
    CHECK(hub_route_find(PACKET_TOTP_VERIFY)->access == HUB_ROUTE_TOTP);
    CHECK(hub_route_find(PACKET_FED)->access == HUB_ROUTE_FED);
    CHECK(hub_route_find(PACKET_BLOB_PUT)->access == HUB_ROUTE_DATA);
    CHECK(hub_route_find(PACKET_BLOB_CHUNK)->access == HUB_ROUTE_DATA);
    CHECK(hub_route_find(PACKET_BLOB_GET)->access == HUB_ROUTE_DATA);
    CHECK(hub_route_find(PACKET_SEND_TEXT)->access == HUB_ROUTE_CHAT);
    CHECK(hub_route_find(PACKET_WELCOME)->access == HUB_ROUTE_OUTBOUND);
}

static void test_conn_phase_precedence(void) {
    HubConn conn = {0};
    conn.user_index = 3;
    CHECK(hub_conn_phase(&conn) == HUB_CONN_CHAT);
    conn.is_data = true;
    CHECK(hub_conn_phase(&conn) == HUB_CONN_DATA);
    conn.is_data = false;
    conn.user_index = -1;
    CHECK(hub_conn_phase(&conn) == HUB_CONN_UNAUTHED);
    conn.is_auth_pending = true;
    CHECK(hub_conn_phase(&conn) == HUB_CONN_AUTH_PENDING);
    conn.is_totp_pending = true;
    CHECK(hub_conn_phase(&conn) == HUB_CONN_TOTP_PENDING);
    conn.is_fed = true;
    CHECK(hub_conn_phase(&conn) == HUB_CONN_FED);
}

typedef struct {
    HubRouteAccess access;
    bool admits[6];
} AdmitRow;

static void test_guard_matrix(void) {
    static const HubConnPhase PHASES[6] = {
        HUB_CONN_FED, HUB_CONN_TOTP_PENDING, HUB_CONN_AUTH_PENDING,
        HUB_CONN_UNAUTHED, HUB_CONN_DATA, HUB_CONN_CHAT,
    };
    static const AdmitRow ROWS[] = {
        {HUB_ROUTE_UNSET,    {false, false, false, false, false, false}},
        {HUB_ROUTE_OUTBOUND, {false, false, false, false, false, false}},
        {HUB_ROUTE_PRE_AUTH, {false, false, false, true,  false, false}},
        {HUB_ROUTE_TOTP,     {false, true,  false, false, false, false}},
        {HUB_ROUTE_CHAT,     {false, false, false, false, false, true}},
        {HUB_ROUTE_DATA,     {false, false, false, false, true,  false}},
        {HUB_ROUTE_FED,      {true,  true,  true,  true,  true,  true}},
    };
    for (size_t r = 0; r < sizeof(ROWS) / sizeof(ROWS[0]); r++) {
        for (size_t p = 0; p < 6; p++) {
            CHECK(hub_route_admits(ROWS[r].access, PHASES[p]) == ROWS[r].admits[p]);
        }
    }
}

static bool is_signal_route(PacketType type) {
    return type == PACKET_CALL_MEDIA_STATE || type == PACKET_HUDDLE_STATE || type == PACKET_HUDDLE_KEY;
}

static void test_signal_routes_are_limited(void) {
    for (uint32_t t = 0; t < HUB_ROUTE_SLOTS; t++) {
        const HubRoute *route = hub_route_find((PacketType)t);
        HubRouteLimit want = is_signal_route((PacketType)t) ? HUB_ROUTE_LIMIT_SIGNAL : HUB_ROUTE_LIMIT_NONE;
        CHECK(route->limit == want);
    }
}

static void test_signal_bucket(void) {
    HubConn conn = {0};
    hub_route_init_conn(&conn, 1000);
    for (uint32_t i = 0; i < HUB_SIGNAL_BURST; i++) {
        CHECK(hub_route_within_limit(&conn, HUB_ROUTE_LIMIT_SIGNAL, 1000));
    }
    CHECK(!hub_route_within_limit(&conn, HUB_ROUTE_LIMIT_SIGNAL, 1000));
    CHECK(hub_route_within_limit(&conn, HUB_ROUTE_LIMIT_NONE, 1000));
    int64_t one_token_ms = 1000 / (int64_t)HUB_SIGNAL_PER_SECOND;
    CHECK(hub_route_within_limit(&conn, HUB_ROUTE_LIMIT_SIGNAL, 1000 + one_token_ms));
    CHECK(!hub_route_within_limit(&conn, HUB_ROUTE_LIMIT_SIGNAL, 1000 + one_token_ms));
}

int main(void) {
    RUN_TEST(test_every_known_type_is_routed_or_outbound);
    RUN_TEST(test_client_requests_have_handlers);
    RUN_TEST(test_out_of_range_type_is_rejected);
    RUN_TEST(test_special_routes);
    RUN_TEST(test_conn_phase_precedence);
    RUN_TEST(test_guard_matrix);
    RUN_TEST(test_signal_routes_are_limited);
    RUN_TEST(test_signal_bucket);
    return test_finish("hub_routes");
}
