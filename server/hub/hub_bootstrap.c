#include <string.h>
#include <time.h>

#include "hub/hub_ctx.h"
#include "features/channels/channels_api.h"
#include "features/productivity/productivity_api.h"
#include "features/media/media_api.h"
#include "features/auth/auth_api.h"
#include "features/account/account_api.h"
#include "features/calls/calls_api.h"
#include "features/apps/apps_api.h"
#include "enterprise/moderation_api.h"

bool hub_boot_has_room(const HubConn *conn) {
    return !conn->should_close &&
           link_tx_free(conn->link) >= HUB_LIVE_RESERVE_BYTES + LINK_MAX_WIRE_PACKET_BYTES;
}

static void hub_boot_users(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->user_count && hub_boot_has_room(conn)) {
        if (hub_user_can_see(hub, conn->user_index, (int32_t)conn->boot_i)) {
            Packet p = hub_user_packet(&hub->users[conn->boot_i]);
            hub_send(conn, &p);
        }
        conn->boot_i++;
    }
    if (conn->boot_i >= hub->user_count) {
        conn->boot_phase = BOOT_PROFILES;
        conn->boot_i = 0;
    }
}

static void hub_boot_channels(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->channel_count && hub_boot_has_room(conn)) {
        int32_t ch = (int32_t)conn->boot_i;
        if (hub_is_member(hub, conn->user_index, ch)) {
            Packet p = hub_channel_packet(hub, &hub->channels[ch]);
            hub_send(conn, &p);
        }
        conn->boot_i++;
    }
    if (conn->boot_i >= hub->channel_count) {
        conn->boot_phase = BOOT_MEMBERS;
        conn->boot_i = 0;
        conn->boot_j = 0;
    }
}

static void hub_boot_members(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->channel_count && hub_boot_has_room(conn)) {
        int32_t ch = (int32_t)conn->boot_i;
        if (!hub_is_member(hub, conn->user_index, ch) || conn->boot_j >= hub->user_count) {
            conn->boot_i++;
            conn->boot_j = 0;
            continue;
        }
        int32_t user = (int32_t)conn->boot_j;
        if (hub_is_member(hub, user, ch)) {
            Packet p = hub_member_packet(hub, ch, user);
            hub_send(conn, &p);
        }
        conn->boot_j++;
    }
    if (conn->boot_i >= hub->channel_count) {
        conn->boot_phase = BOOT_PINS;
        conn->boot_i = 0;
        conn->boot_after_id = 0;
    }
}

static void hub_boot_identities(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->user_count && hub_boot_has_room(conn)) {
        const HubUser *user = &hub->users[conn->boot_i];
        if (user->has_e2ee_key && hub_user_can_see(hub, conn->user_index, (int32_t)conn->boot_i)) {
            Packet p = hub_identity_packet(user);
            hub_send(conn, &p);
        }
        conn->boot_i++;
    }
    if (conn->boot_i >= hub->user_count) {
        conn->boot_phase = BOOT_SENDER_KEYS;
        conn->boot_i = 0;
        conn->boot_sender_key_row = 0;
    }
}

void hub_pump_bootstrap(Hub *hub, HubConn *conn) {
    if (conn->user_index < 0) {
        return;
    }
    switch (conn->boot_phase) {
    case BOOT_USERS:      hub_boot_users(hub, conn); break;
    case BOOT_PROFILES:   hub_boot_profiles(hub, conn); break;
    case BOOT_IDENTITIES: hub_boot_identities(hub, conn); break;
    case BOOT_SENDER_KEYS: hub_boot_sender_keys(hub, conn); break;
    case BOOT_CHANNELS:   hub_boot_channels(hub, conn); break;
    case BOOT_MEMBERS:    hub_boot_members(hub, conn); break;
    case BOOT_PINS:       hub_boot_pins(hub, conn); break;
    case BOOT_READ_CURSORS: hub_boot_read_cursors(hub, conn); break;
    case BOOT_BOOKMARKS:  hub_boot_bookmarks(hub, conn); break;
    case BOOT_EMOTES:     hub_boot_emotes(hub, conn); break;
    case BOOT_USER_GROUPS: hub_boot_user_groups(hub, conn); break;
    case BOOT_HUDDLES:    hub_boot_huddles(hub, conn); break;
    case BOOT_COMMANDS:   hub_boot_commands(hub, conn); break;
    case BOOT_WARNINGS:   hub_boot_warnings(hub, conn); break;
    case BOOT_DONE:       break;
    }
}
