#ifndef CLACK_SERVER_FEATURES_MEDIA_MEDIA_API_H
#define CLACK_SERVER_FEATURES_MEDIA_MEDIA_API_H

#include "hub/hub_ctx.h"

ErrCode hub_load_emotes(Hub *hub);
ErrCode hub_handle_emote_add(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_react(Hub *hub, HubConn *conn, const Packet *packet);
void hub_boot_emotes(Hub *hub, HubConn *conn);
ErrCode hub_sync_reactions(Hub *hub, HubConn *conn, uint64_t channel_id, uint64_t after_seq, size_t budget,
                           uint64_t *out_last_seq, bool *out_has_more);

ErrCode hub_handle_blob_put(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_blob_chunk(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_blob_get(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_send_attachment(Hub *hub, HubConn *conn, const Packet *packet);
void hub_pump_download(Hub *hub, HubConn *conn);
bool hub_conn_has_download_work(const HubConn *conn);
void hub_conn_release_transfers(Hub *hub, HubConn *conn);
int32_t hub_find_emote_by_id(const Hub *hub, uint64_t emote_id);
ErrCode hub_emote_delete(Hub *hub, int32_t emote_index);
ErrCode hub_emote_rename(Hub *hub, int32_t emote_index, StrSlice name);

#endif
