#ifndef CLACK_SERVER_FEATURES_CHANNELS_CHANNELS_API_H
#define CLACK_SERVER_FEATURES_CHANNELS_CHANNELS_API_H

#include "hub/hub_ctx.h"

ErrCode hub_handle_leave_channel(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_kick(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_send_sender_key(Hub *hub, HubConn *conn, const Packet *packet);
void hub_boot_sender_keys(Hub *hub, HubConn *conn);
Packet hub_channel_packet(const Hub *hub, const HubChannel *channel);
void hub_announce_channel(Hub *hub, int32_t channel_index);
void hub_introduce_channel(Hub *hub, int32_t channel_index, int32_t user_index);
ErrCode hub_join_member(Hub *hub, int32_t channel_index, int32_t user_index);
ErrCode hub_handle_channel_list_public(Hub *hub, HubConn *conn);
ErrCode hub_handle_channel_join(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_channel_update(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_open_group_dm(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_convert_group_dm(Hub *hub, HubConn *conn, const Packet *packet);
void hub_pump_directory(Hub *hub, HubConn *conn);
bool hub_refuse_if_archived(Hub *hub, HubConn *conn, int32_t channel_index);
ErrCode hub_note_departure(Hub *hub, int32_t channel_index);
ErrCode hub_remove_member(Hub *hub, int32_t channel_index, int32_t user_index, uint64_t by_user_id);
ErrCode hub_channel_set_archived(Hub *hub, int32_t channel_index, bool is_archived);
ErrCode hub_channel_delete(Hub *hub, int32_t channel_index, uint64_t by_user_id);

ErrCode hub_handle_create_channel(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_invite(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_open_dm(Hub *hub, HubConn *conn, const Packet *packet);

#endif
