#ifndef CLACK_SERVER_HUB_INTERNAL_H
#define CLACK_SERVER_HUB_INTERNAL_H

// Shared between hub.c (event loop, connections) and hub_proto.c (packet
// handlers, fan-out). Not part of the public hub API.

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "blob_store.h"
#include "core/emoji_data.h"
#include "hub.h"
#include "net/link.h"
#include "net/protocol.h"
#include "server_db.h"

// Capacity limits. Every table is allocated once at startup, so memory use is
// bounded and known up front.
#define HUB_MAX_USERS          16384u
#define HUB_MAX_CHANNELS       1024u
#define HUB_MAX_CONNS          1000u
#define HUB_CHANNEL_BITS       (HUB_MAX_CHANNELS / 8u)
#define HUB_DEFAULT_CHANNEL    "general"

// Per-connection transmit buffer, and how it is shared between kinds of
// traffic. Backfill and bootstrap only use space above HUB_LIVE_RESERVE_BYTES,
// so live messages always have room unless the client stops reading.
#define HUB_TX_BUFFER_BYTES    (256u * 1024u)
#define HUB_LIVE_RESERVE_BYTES (64u * 1024u)
#define HUB_SYNC_PAGE_BYTES    (128u * 1024u)
#define HUB_SYNC_PAGE_MESSAGES 256u
// Data connections (blob transfers) a single user may hold open at once.
#define HUB_MAX_DATA_CONNS_PER_USER 2u
// Distinct reaction names on one message (Part 4). Bounds the reaction row a
// client draws under each message and the work an abusive user can cause.
#define HUB_MAX_REACTIONS_PER_MESSAGE 20u

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    size_t name_len;
    uint8_t token_hash[SDB_TOKEN_HASH_BYTES];
    uint32_t online_count;  // Open authenticated connections.
    TokenBucket bucket;
    uint8_t channel_bits[HUB_CHANNEL_BITS];  // Bit i: member of channels[i].
} HubUser;

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    size_t name_len;
} HubChannel;

typedef struct {
    uint64_t id;
    uint64_t creator_id;
    char name[EMOJI_MAX_NAME_BYTES + 1];
    size_t name_len;
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;
} HubEmote;

// After AUTH the hub streams the initial state in phases, a little at a time
// as the transmit buffer drains (a large directory never blocks the loop).
typedef enum {
    BOOT_USERS,     // Every user, with presence.
    BOOT_CHANNELS,  // Channels this user belongs to.
    BOOT_MEMBERS,   // Members of those channels.
    BOOT_EMOTES,    // Custom emotes (hub-wide).
    BOOT_DONE,
} BootPhase;

typedef struct {
    Link *link;
    int32_t user_index;  // -1 until AUTH succeeds. Identity comes ONLY from here.
    int64_t auth_deadline_ms;
    bool should_close;   // Closed at the end of the loop iteration (never mid-dispatch).
    ErrCode close_reason;
    BootPhase boot_phase;
    uint32_t boot_i;
    uint32_t boot_j;
    // Bit i: this connection finished SYNC for channels[i] and now receives
    // live messages for it. Until then live messages are held back, so every
    // client sees each channel's ids strictly increasing (see docs).
    uint8_t synced_bits[HUB_CHANNEL_BITS];

    // --- Data connections only (AUTH purpose = data, Part 3) ---
    bool is_data;
    BlobWriter *upload;       // Active upload, or NULL.
    int download_fd;          // Active download (-1 = none).
    uint8_t download_sha[ATTACH_SHA256_BYTES];
    uint64_t download_size;
    uint64_t download_offset;
} HubConn;

struct Hub {
    HubConfig config;
    ServerDb *db;
    BlobStore *blobs;
    int listen_fd;
    uint16_t port;
    int wake_read_fd;
    int wake_write_fd;
    atomic_bool should_stop;

    HubUser *users;  // Sorted by id (ids only grow), HUB_MAX_USERS capacity.
    uint32_t user_count;
    HubChannel *channels;  // Sorted by id, HUB_MAX_CHANNELS capacity.
    uint32_t channel_count;
    HubEmote *emotes;  // Registration order, EMOTE_MAX_COUNT capacity.
    uint32_t emote_count;
    uint64_t last_reaction_seq;  // Highest reaction seq handed out.
    HubConn *conns[HUB_MAX_CONNS];
    uint32_t conn_count;
};

// --- Bit sets ---
bool hub_bit_get(const uint8_t *bits, uint32_t index);
void hub_bit_set(uint8_t *bits, uint32_t index, bool value);

// --- Lookups (return -1 when absent) ---
int32_t hub_find_user_by_id(const Hub *hub, uint64_t id);
int32_t hub_find_user_by_name(const Hub *hub, StrSlice name);
int32_t hub_find_channel_by_id(const Hub *hub, uint64_t id);
int32_t hub_find_channel_by_name(const Hub *hub, StrSlice name);
bool hub_is_member(const Hub *hub, int32_t user_index, int32_t channel_index);

// --- State changes shared by startup and handlers ---
// Appends a user/channel (ids must be larger than every existing id).
ErrCode hub_append_user(Hub *hub, uint64_t id, StrSlice name, const uint8_t *token_hash,
                        int32_t *out_index);
ErrCode hub_append_channel(Hub *hub, uint64_t id, StrSlice name, int32_t *out_index);

// --- Outbound helpers (hub_proto.c) ---
// Queues a packet; a full buffer marks the connection as a slow consumer.
void hub_send(HubConn *conn, const Packet *packet);
void hub_close_conn_later(HubConn *conn, ErrCode reason);
void hub_send_error(HubConn *conn, ProtoError code, uint64_t channel_id);
// Presence change or new user: tells every authenticated connection.
void hub_broadcast_user(Hub *hub, int32_t user_index);
// Streams the next part of the initial state, if any, while buffer room lasts.
void hub_pump_bootstrap(Hub *hub, HubConn *conn);
// Dispatches one packet from an established connection.
ErrCode hub_handle_packet(Hub *hub, HubConn *conn, const Packet *packet);
// Rate limiting shared by every handler: sends RATE_LIMITED and returns false
// when the user's bucket is empty.
bool hub_take_token(Hub *hub, HubConn *conn, uint64_t channel_id);
// Delivers a stored message to every synced member connection.
void hub_fan_out_message(Hub *hub, int32_t channel_index, const Packet *message);

// --- Emotes and reactions (hub_emoji.c) ---
ErrCode hub_load_emotes(Hub *hub);
ErrCode hub_handle_emote_add(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_react(Hub *hub, HubConn *conn, const Packet *packet);
// Bootstrap phase BOOT_EMOTES.
void hub_boot_emotes(Hub *hub, HubConn *conn);
// Sends reaction changes in a channel after `after_seq` within `budget`
// bytes. Returns the last seq sent (or after_seq) and whether more remain.
ErrCode hub_sync_reactions(Hub *hub, HubConn *conn, uint64_t channel_id, uint64_t after_seq, size_t budget,
                           uint64_t *out_last_seq, bool *out_has_more);

// --- Blobs (hub_blob.c) ---
ErrCode hub_handle_blob_packet(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_send_attachment(Hub *hub, HubConn *conn, const Packet *packet);
// Streams the active download while the transmit buffer has room.
void hub_pump_download(Hub *hub, HubConn *conn);
bool hub_conn_has_download_work(const HubConn *conn);
// Aborts any upload and closes any download (connection teardown).
void hub_conn_release_transfers(HubConn *conn);

int64_t hub_wall_clock_ms(void);

#endif
