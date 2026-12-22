#ifndef CLACK_SERVER_ENTERPRISE_FED_INTERNAL_H
#define CLACK_SERVER_ENTERPRISE_FED_INTERNAL_H

#include "hub/hub_ctx.h"
#include "net/fed.h"

int32_t hub_fed_find_channel(const Hub *hub, uint32_t peer_index, uint64_t crypto_id);
uint32_t hub_fed_peer_by_label(const Hub *hub, StrSlice label);
void hub_fed_send(Hub *hub, uint32_t peer_index, FedEnvelope *env);
void hub_fed_send_user(Hub *hub, uint32_t peer_index, int32_t user_index);
void hub_fed_send_member_ch(Hub *hub, uint32_t peer_index, uint64_t crypto_id, int32_t user_index,
                            bool is_member);
ErrCode hub_fed_on_hello(Hub *hub, HubConn *conn, uint32_t peer_index, const FedEnvelope *env);
ErrCode hub_fed_dispatch(Hub *hub, HubConn *conn, uint32_t peer_index, const FedEnvelope *env);

#endif
