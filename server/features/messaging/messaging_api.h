#ifndef CLACK_SERVER_FEATURES_MESSAGING_MESSAGING_API_H
#define CLACK_SERVER_FEATURES_MESSAGING_MESSAGING_API_H

#include "hub/hub_ctx.h"

typedef struct {
    int32_t user_index;
    HubConn *conn;
} HubMessageSender;

ErrCode hub_handle_send_e2ee(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_send_text(Hub *hub, HubConn *conn, const Packet *packet);
void hub_fan_out_raw(Hub *hub, int32_t channel_index, const ProtoFrameHeader *hdr,
                     ByteSlice encoded_payload);
void hub_fan_out_message(Hub *hub, int32_t channel_index, const Packet *message);
ErrCode hub_persist_and_fan_out_message(Hub *hub, const HubMessageSender *sender, int32_t channel_index,
                                        Packet *msg, uint8_t frame_flags, uint64_t client_nonce);
ErrCode hub_handle_backfill_all(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_sync(Hub *hub, HubConn *conn, const Packet *packet);

#endif
