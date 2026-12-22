#ifndef CLACK_SERVER_FEATURES_ACCOUNT_ACCOUNT_API_H
#define CLACK_SERVER_FEATURES_ACCOUNT_ACCOUNT_API_H

#include "hub/hub_ctx.h"

ErrCode hub_handle_set_presence(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_user_group_set(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_device_link(Hub *hub, HubConn *conn, const Packet *packet);
void hub_refresh_presence(Hub *hub, int32_t index, const HubConn *joining, const HubConn *leaving);
ErrCode hub_load_user_groups(Hub *hub);
void hub_boot_user_groups(Hub *hub, HubConn *conn);
bool hub_user_group_name_taken(const Hub *hub, StrSlice name);
void hub_account_tick(Hub *hub, int64_t now_mono_ms);
void hub_account_on_conn_close(Hub *hub, const HubConn *conn);
void hub_note_status_expiry(Hub *hub, int64_t expires_at_ms);
void hub_account_free(Hub *hub);
void hub_user_groups_forget_user(Hub *hub, uint64_t user_id);
ErrCode hub_handle_set_profile(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_profile_apply(Hub *hub, HubUser *user, const Packet *packet);
ErrCode hub_handle_set_avatar(Hub *hub, HubConn *conn, const Packet *packet);
void hub_profile_on_result(Hub *hub, HubJob *job);
void hub_boot_profiles(Hub *hub, HubConn *conn);
Packet hub_profile_packet(const HubUser *user);

ErrCode hub_handle_publish_identity(Hub *hub, HubConn *conn, const Packet *packet);

#endif
