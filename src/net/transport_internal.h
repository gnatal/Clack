#ifndef CLACK_NET_TRANSPORT_INTERNAL_H
#define CLACK_NET_TRANSPORT_INTERNAL_H

// Shared by transport.c (chat link, thread loop) and transfer.c (data link,
// uploads and downloads). Everything below "network thread only" is touched
// exclusively by the transport's own thread.

#include <pthread.h>
#include <stdatomic.h>

#include "core/queue.h"
#include "core/slab_ring.h"
#include "net/link.h"
#include "net/tls.h"
#include "net/transport.h"
#include "platform/plat_net.h"

typedef enum {
    UPLOAD_QUEUED,       // Waiting for the data link / its turn.
    UPLOAD_AWAIT_READY,  // BLOB_PUT sent.
    UPLOAD_SENDING,      // Streaming chunks as the TX buffer drains.
    UPLOAD_AWAIT_DONE,   // All bytes sent; waiting for the hub's digest check.
    UPLOAD_POSTING,      // Verified; SEND_ATTACHMENT goes out on the chat link.
} UploadStage;

typedef struct {
    bool is_used;
    UploadStage stage;
    uint64_t seq;  // FIFO order.
    uint64_t channel_id;
    char emote_name[PROTO_MAX_NAME_BYTES + 1];  // Non-empty: EMOTE_ADD, not a post.
    bool is_avatar;                             // SET_AVATAR, not a post.
    bool is_e2ee;                               // SEND_E2EE, not plaintext SEND_ATTACHMENT.
    uint64_t parent_id;
    bool broadcast_to_channel;
    uint8_t *e2ee_envelope;                     // Owned (malloc), e2ee_envelope_len bytes.
    size_t e2ee_envelope_len;
    Attachment attachment;
    uint8_t *bytes;  // Owned.
    uint64_t sent;
    uint32_t attempts;
    int64_t last_progress_ms;
} UploadJob;

typedef struct {
    bool is_used;
    bool is_active;
    uint64_t seq;
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;      // Expected size.
    uint8_t *buffer;    // Owned once the first chunk arrives.
    uint64_t received;
    uint32_t attempts;
    int64_t last_progress_ms;
} DownloadJob;

typedef struct {
    int connect_fd;  // >= 0 while a non-blocking connect() is in flight.
    Link *link;
    bool is_authenticated;
    int64_t next_connect_ms;
    int64_t idle_since_ms;  // Closed after a while with no work.
    uint64_t next_seq;
    UploadJob uploads[NET_MAX_UPLOADS];
    DownloadJob downloads[NET_MAX_DOWNLOADS];
} DataLink;

struct Transport {
    // --- Shared between threads (thread-safe members only) ---
    Queue *commands;
    Queue *events;
    SlabRing *cmd_slab;    // Zero-malloc arena slab for outbound SEND_TEXT bodies.
    SlabRing *event_slab;  // Zero-malloc arena slab for inbound MESSAGE bodies.
    int wake_read_fd;      // Self-pipe: written by transport_send to interrupt poll().
    int wake_write_fd;
    atomic_bool should_stop;
    pthread_t thread;
    bool has_thread;
    NetWakeFn wake_fn;
    void *wake_userdata;

    // --- Network thread only (after start) ---
    // SECRET: wiped on free. Once a WELCOME carries a token the method
    // becomes NET_AUTH_TOKEN and the password is wiped.
    NetCredentials creds;
    int connect_fd;   // Chat link: >= 0 while connect() is in flight.
    Link *link;       // Chat link: non-NULL once TCP is up.
    bool is_authenticated;
    bool should_reconnect;
    char remote_host[NET_MAX_HOST_BYTES + 1];
    uint16_t remote_port;
    TlsContext *tls_ctx;  // Non-NULL when the hub is reached over TLS 1.3 (Part 13).
    int64_t next_connect_ms;
    DataLink data;
};

// --- transport.c ---
void net_emit(Transport *t, NetEvent *evt);
// Starts a non-blocking TCP connect to the hub (IPv6 or IPv4, whichever
// the name resolves to first). Returns -1 on failure.
int net_dial(const Transport *t);
// Wraps a freshly connected socket in a Link (and TLS when configured).
// On failure the fd is closed.
ErrCode net_link_open(Transport *t, int fd, Link **out_link);
// Queues AUTH on a freshly secured link (data links: token only).
ErrCode net_send_auth(Transport *t, Link *link, ProtoAuthPurpose purpose);
// The pin check both links run in on_secured before sending AUTH.
ErrCode net_check_identity(Transport *t, const LinkPeer *peer, bool *out_is_new);

// --- transport_v14.c (Part 15) ---
// Fills *evt for a v14 server-to-client packet (may update t's credentials).
ErrCode net_v14_on_packet(Transport *t, const Packet *p, NetEvent *evt);
void net_v14_command_to_packet(const NetCommand *cmd, Packet *p);
void net_v14_command_release(NetCommand *cmd);
void net_v14_event_release(NetEvent *evt);

// --- transport_v15.c (Part 16) ---
// Fills *evt for a v15 server-to-client packet.
ErrCode net_v15_on_packet(const Packet *p, NetEvent *evt);
void net_v15_command_to_packet(const NetCommand *cmd, Packet *p);
void net_v15_command_release(NetCommand *cmd);
void net_v15_event_release(NetEvent *evt);
// Fills the v15 tail of a CHANNEL event (allocates the description).
ErrCode net_v15_on_channel(const Packet *p, NetEvent *evt);

// --- transport_v19.c (Part 21) ---
ErrCode net_v19_on_packet(const Packet *p, NetEvent *evt);
void net_v19_command_to_packet(const NetCommand *cmd, Packet *p);
void net_v19_command_release(NetCommand *cmd);
void net_v19_event_release(NetEvent *evt);
void net_v19_fill_channel(const Packet *p, NetEvent *evt);
// Copies the compliance policy and SSO descriptor, verifying the policy
// signature against the pinned hub identity.
void net_v19_fill_workspace(const Transport *t, const Packet *p, NetEvent *evt);

// --- transfer.c ---
void transfer_init(Transport *t);
void transfer_free(Transport *t);  // Closes the data link, frees every job.
// Takes ownership of the command's bytes.
void transfer_queue_upload(Transport *t, NetCommand *cmd);
void transfer_queue_fetch(Transport *t, const NetCommand *cmd);
// Adds the data link's descriptor to the poll set (0 or 1 entries).
size_t transfer_poll_fds(const Transport *t, PlatPollFd *out);
void transfer_on_poll(Transport *t, const PlatPollFd *pfd);
// Connects / closes on demand, starts jobs, streams chunks, posts uploads.
void transfer_tick(Transport *t);
// Milliseconds until the data link has timed work to do (capped by caller).
int64_t transfer_wait_ms(const Transport *t, int64_t now);

#endif
