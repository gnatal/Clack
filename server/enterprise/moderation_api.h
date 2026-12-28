#ifndef CLACK_SERVER_ENTERPRISE_MODERATION_API_H
#define CLACK_SERVER_ENTERPRISE_MODERATION_API_H

#include "hub/hub_ctx.h"
#include "storage/retention.h"

ErrCode hub_handle_report_message(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_ban_user(Hub *hub, int32_t user_index, uint64_t by_user_id);
ErrCode hub_unban_user(Hub *hub, int32_t user_index);
ErrCode hub_moderate_remove_message(Hub *hub, int32_t channel_index, uint64_t message_id, uint64_t author_id,
                                    uint64_t by_user_id);

bool hub_user_may_post(const Hub *hub, int32_t user_index, int32_t channel_index, bool is_thread_reply);
bool hub_refuse_if_cannot_post(Hub *hub, HubConn *conn, int32_t channel_index, bool is_thread_reply);
bool hub_barrier_blocks(const Hub *hub, int32_t a_index, int32_t b_index);
bool hub_barrier_blocks_channel(const Hub *hub, int32_t channel_index, int32_t user_index);
ErrCode hub_run_retention(Hub *hub, RetentionReport *out_report);
void hub_retention_tick(Hub *hub, int64_t now_wall_ms);
ErrCode hub_warn_user(Hub *hub, int32_t user_index, uint64_t channel_id, uint64_t message_id,
                      uint64_t by_user_id, StrSlice note);
void hub_boot_warnings(Hub *hub, HubConn *conn);

#endif
