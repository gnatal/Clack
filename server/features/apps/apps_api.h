#ifndef CLACK_SERVER_FEATURES_APPS_APPS_API_H
#define CLACK_SERVER_FEATURES_APPS_APPS_API_H

#include "enterprise/hub_rbac.h"
#include "hub/hub_ctx.h"

ErrCode hub_load_apps(Hub *hub);
void hub_apps_free(Hub *hub);
ErrCode hub_hooks_open(Hub *hub);

bool hub_bot_may_send(const Hub *hub, const HubConn *conn, PacketType type);
void hub_apps_on_user_disabled(Hub *hub, int32_t user_index);
void hub_boot_commands(Hub *hub, HubConn *conn);
void hub_apps_introduce_bot(Hub *hub, int32_t viewer_index, int32_t bot_index);

ErrCode hub_apps_prepare_text(const HubUser *author, StrSlice text, char *buf, size_t cap, StrSlice *out_text);
ErrCode hub_apps_post(Hub *hub, int32_t bot_index, int32_t channel_index, StrSlice text);
void hub_apps_note_failure(Hub *hub, ProtoDeliveryKind kind, uint64_t bot_id, uint64_t channel_id,
                           const char *detail);

ErrCode hub_handle_command_register(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_command_invoke(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_card_action(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_bot_respond(Hub *hub, HubConn *conn, const Packet *packet);

ErrCode hub_admin_run_app_op(const AdminRequest *req);

#endif
