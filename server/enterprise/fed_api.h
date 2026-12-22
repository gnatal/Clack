#ifndef CLACK_SERVER_ENTERPRISE_FED_API_H
#define CLACK_SERVER_ENTERPRISE_FED_API_H

#include "hub/hub_ctx.h"
#include "net/link.h"
#include "platform/plat_net.h"

void hub_fed_init(Hub *hub);
void hub_fed_shutdown(Hub *hub);
ErrCode hub_fed_prepare(Hub *hub);
size_t hub_fed_poll_fds(const Hub *hub, PlatPollFd *fds);
void hub_fed_on_poll(Hub *hub, const PlatPollFd *fds, size_t count);
void hub_fed_tick(Hub *hub, int64_t now_ms);
int64_t hub_fed_next_deadline(const Hub *hub);
ErrCode hub_fed_on_packet(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_fed_on_secured(Hub *hub, HubConn *conn, const LinkPeer *peer);
void hub_fed_on_conn_close(Hub *hub, const HubConn *conn);
void hub_fed_on_member(Hub *hub, int32_t channel_index, int32_t user_index, bool is_member);
void hub_fed_on_message(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t message_id,
                        ByteSlice ciphertext);

void hub_fed_on_thread_reply(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t message_id,
                             uint64_t parent_id, ByteSlice ciphertext);

void hub_fed_on_edit(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t target_id, ByteSlice ciphertext);
void hub_fed_on_delete(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t target_id);
void hub_fed_on_reaction(Hub *hub, int32_t channel_index, int32_t user_index, uint64_t target_id, bool is_add,
                         StrSlice emoji);

void hub_fed_on_attachment(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t message_id,
                           const uint8_t sha256[32], uint64_t size_bytes, ByteSlice ciphertext);

void hub_fed_on_doc_op(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t doc_id, uint8_t doc_kind,
                       uint64_t seq, ByteSlice ciphertext);

void hub_fed_on_key_rotate(Hub *hub, int32_t user_index);
void hub_fed_on_sender_key(Hub *hub, int32_t channel_index, int32_t sender_index, int32_t recipient_index,
                           uint32_t epoch, ByteSlice ciphertext);

ErrCode hub_append_remote_user(Hub *hub, uint64_t id, StrSlice name, uint64_t global_id, int32_t *out_index);

#endif
