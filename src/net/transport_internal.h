#ifndef CLACK_NET_TRANSPORT_INTERNAL_H
#define CLACK_NET_TRANSPORT_INTERNAL_H

#include <pthread.h>
#include <stdatomic.h>

#include "core/queue.h"
#include "core/slab_ring.h"
#include "net/link.h"
#include "net/tls.h"
#include "net/transport.h"
#include "platform/plat_net.h"

typedef enum {
    UPLOAD_QUEUED,
    UPLOAD_AWAIT_READY,
    UPLOAD_SENDING,
    UPLOAD_AWAIT_DONE,
    UPLOAD_POSTING,
} UploadStage;

typedef struct {
    bool is_used;
    UploadStage stage;
    uint64_t seq;
    uint64_t channel_id;
    char emote_name[PROTO_MAX_NAME_BYTES + 1];
    bool is_avatar;
    bool is_e2ee;
    uint64_t parent_id;
    bool broadcast_to_channel;
    uint8_t *e2ee_envelope;
    size_t e2ee_envelope_len;
    Attachment attachment;
    uint8_t *bytes;
    uint64_t sent;
    uint32_t attempts;
    int64_t last_progress_ms;
} UploadJob;

typedef struct {
    bool is_used;
    bool is_active;
    uint64_t seq;
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;
    uint8_t *buffer;
    uint64_t received;
    uint32_t attempts;
    int64_t last_progress_ms;
} DownloadJob;

typedef struct {
    int connect_fd;
    Link *link;
    bool is_authenticated;
    int64_t next_connect_ms;
    int64_t idle_since_ms;
    uint64_t next_seq;
    UploadJob uploads[NET_MAX_UPLOADS];
    DownloadJob downloads[NET_MAX_DOWNLOADS];
} DataLink;

struct Transport {
    Queue *commands;
    Queue *events;
    SlabRing *event_slab;
    int wake_read_fd;
    int wake_write_fd;
    atomic_bool should_stop;
    pthread_t thread;
    bool has_thread;
    NetWakeFn wake_fn;
    void *wake_userdata;

    NetCredentials creds;
    int connect_fd;
    Link *link;
    bool is_authenticated;
    bool should_reconnect;
    char remote_host[NET_MAX_HOST_BYTES + 1];
    uint16_t remote_port;
    TlsContext *tls_ctx;
    int64_t next_connect_ms;
    DataLink data;
};

void net_emit(Transport *t, NetEvent *evt);
int net_dial(const Transport *t);
ErrCode net_link_open(Transport *t, int fd, Link **out_link);
ErrCode net_send_auth(Transport *t, Link *link, ProtoAuthPurpose purpose);
ErrCode net_check_identity(Transport *t, const LinkPeer *peer, bool *out_is_new);

ErrCode net_v14_on_packet(Transport *t, const Packet *p, NetEvent *evt);
void net_v14_command_to_packet(const NetCommand *cmd, Packet *p);
void net_v14_command_release(NetCommand *cmd);
void net_v14_event_release(NetEvent *evt);

ErrCode net_v15_on_packet(const Packet *p, NetEvent *evt);
void net_v15_command_to_packet(const NetCommand *cmd, Packet *p);
void net_v15_command_release(NetCommand *cmd);
void net_v15_event_release(NetEvent *evt);
ErrCode net_v15_on_channel(const Packet *p, NetEvent *evt);

ErrCode net_v19_on_packet(const Packet *p, NetEvent *evt);
ErrCode net_v20_on_packet(const Packet *p, NetEvent *evt);
void net_v20_command_to_packet(const NetCommand *cmd, Packet *p);
void net_v20_command_release(NetCommand *cmd);
void net_v20_event_release(NetEvent *evt);
void net_v19_command_to_packet(const NetCommand *cmd, Packet *p);
void net_v19_command_release(NetCommand *cmd);
void net_v19_event_release(NetEvent *evt);
void net_v19_fill_channel(const Packet *p, NetEvent *evt);
void net_v19_fill_workspace(const Transport *t, const Packet *p, NetEvent *evt);

void transfer_init(Transport *t);
void transfer_free(Transport *t);
void transfer_queue_upload(Transport *t, NetCommand *cmd);
void transfer_queue_fetch(Transport *t, const NetCommand *cmd);
size_t transfer_poll_fds(const Transport *t, PlatPollFd *out);
void transfer_on_poll(Transport *t, const PlatPollFd *pfd);
void transfer_tick(Transport *t);
int64_t transfer_wait_ms(const Transport *t, int64_t now);

#endif
