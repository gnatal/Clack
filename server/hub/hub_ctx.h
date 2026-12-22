#ifndef CLACK_SERVER_HUB_HUB_CTX_H
#define CLACK_SERVER_HUB_HUB_CTX_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "hub/hub.h"
#include "hub/hub_limits.h"
#include "hub/hub_model.h"
#include "hub/hub_worker.h"
#include "net/link.h"
#include "net/protocol.h"
#include "net/tls.h"
#include "platform/plat_net.h"
#include "storage/blob_store.h"
#include "storage/segment_log.h"
#include "storage/server_db.h"
#include "features/calls/calls_state.h"
#include "features/media/media_state.h"
#include "features/account/account_state.h"
#include "features/auth/auth_state.h"
#include "features/productivity/productivity_state.h"
#include "ops/ops_state.h"
#include "enterprise/fed_state.h"
#include "enterprise/moderation_state.h"
#include "enterprise/admin_state.h"

struct Hub {
    HubConfig config;
    ServerDb *db;
    BlobStore *blobs;
    int listen_fd;
    int listen_fd_v6;
    uint16_t port;
    int wake_read_fd;
    int wake_write_fd;
    atomic_bool should_stop;

    HubUser *users;
    uint32_t user_count;
    HubChannel *channels;
    uint32_t channel_count;
    HubConn *conns[HUB_MAX_CONNS];
    uint32_t conn_count;
    uint64_t next_conn_serial;

    LinkIdentity identity;
    uint8_t token_key[AUTH_TOKEN_KEY_BYTES];
    HubWorker *worker;

    SegmentLog *seglog;
    uint64_t next_message_id;
    uint8_t *fanout_buf;

    char workspace_name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];
    TlsContext *tls_ctx;
    int64_t started_at_mono_ms;
    uint64_t boot_segment_records;
    char seg_dir[HUB_MAX_PATH_BYTES];
    uint8_t *scratch_blob_buf;
    uint8_t *scratch_ct_buf;

    HubCallState call;
    HubEmojiState emoji;
    HubAccountState account;
    HubAuthState auth;
    HubProductivityState productivity;
    HubOpsState ops;
    HubFedState fed;
    HubModerationState moderation;
    HubAdminState admin;
};

bool hub_bit_get(const uint8_t *bits, uint32_t index);
void hub_bit_set(uint8_t *bits, uint32_t index, bool value);
int32_t hub_find_user_by_id(const Hub *hub, uint64_t id);
int32_t hub_find_user_by_name(const Hub *hub, StrSlice name);
int32_t hub_find_channel_by_id(const Hub *hub, uint64_t id);
int32_t hub_find_channel_by_name(const Hub *hub, StrSlice name);
bool hub_is_member(const Hub *hub, int32_t user_index, int32_t channel_index);
void hub_set_membership(Hub *hub, int32_t channel_index, int32_t user_index, bool is_member);
int32_t hub_find_group_dm(const Hub *hub, const uint64_t *member_ids, size_t count);
ErrCode hub_append_group_dm_channel(Hub *hub, uint64_t id, int32_t *out_index);
ErrCode hub_append_user(Hub *hub, uint64_t id, StrSlice name, const uint8_t *token_hash,
                        int32_t *out_index);

ErrCode hub_append_channel(Hub *hub, uint64_t id, StrSlice name, int32_t *out_index);
ErrCode hub_append_dm_channel(Hub *hub, uint64_t id, uint64_t lo, uint64_t hi, int32_t *out_index);
int32_t hub_find_dm(const Hub *hub, uint64_t user_a, uint64_t user_b);
void hub_send(HubConn *conn, const Packet *packet);
void hub_send_raw(HubConn *conn, const ProtoFrameHeader *hdr, ByteSlice encoded_payload);
void hub_close_conn_later(HubConn *conn, ErrCode reason);
void hub_send_error(HubConn *conn, ProtoError code, uint64_t channel_id);
void hub_broadcast_user(Hub *hub, int32_t user_index);
void hub_broadcast(Hub *hub, const Packet *packet);
HubConn *hub_find_conn_by_serial(Hub *hub, uint64_t serial);
bool hub_boot_has_room(const HubConn *conn);
void hub_pump_bootstrap(Hub *hub, HubConn *conn);
ErrCode hub_handle_packet(Hub *hub, HubConn *conn, const Packet *packet);
bool hub_take_token(Hub *hub, HubConn *conn, uint64_t channel_id);
bool hub_quota_allows(const Hub *hub, int32_t user_index, uint64_t add_bytes);
void hub_fan_out_raw(Hub *hub, int32_t channel_index, const ProtoFrameHeader *hdr,
                     ByteSlice encoded_payload);

void hub_fan_out_message(Hub *hub, int32_t channel_index, const Packet *message);
ErrCode hub_persist_and_fan_out_message(Hub *hub, HubConn *sender, int32_t channel_index,
                                        Packet *msg, uint8_t frame_flags, uint64_t client_nonce);

void hub_send_to_user(Hub *hub, int32_t user_index, const Packet *p);
void hub_send_to_members(Hub *hub, int32_t channel_index, const Packet *p);
Packet hub_identity_packet(const HubUser *user);
Packet hub_user_packet(const HubUser *user);
Packet hub_member_packet(const Hub *hub, int32_t channel_index, int32_t user_index);
int64_t hub_wall_clock_ms(void);
ErrCode hub_open_tcp_listener(const char *host, uint16_t port, int backlog, int *out_fd, uint16_t *out_port);

#endif
