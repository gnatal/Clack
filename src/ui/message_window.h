#ifndef CLACK_UI_MESSAGE_WINDOW_H
#define CLACK_UI_MESSAGE_WINDOW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/arena.h"
#include "core/attachment.h"
#include "core/emoji_data.h"
#include "core/err.h"
#include "core/str.h"
#include "net/protocol.h"

// The loaded slice of the active channel: up to MW_CAPACITY consecutive
// messages, sorted by id, paged in and out of the local database as the user
// scrolls. Pure logic (no SDL), unit tested.
//
// Invariant: confirmed messages form a CONTIGUOUS range of channel history.
// Pending optimistic sends sit at the tail with synthetic ids >= MW_PENDING_ID_BASE
// until reconciled asynchronously by a server MESSAGE_ACK frame (Part 7).
//
// Memory (the "View / Channel arena" tier, Part 7):
//   * Message author and body strings live in contiguous growable arena blocks
//     referenced by ArenaSlice (uint32_t offset, uint32_t len), never individual
//     malloc() allocations or raw pointers that break on growth.
//   * Arenas start small (64 KiB each) and grow only if needed up to
//     MW_ARENA_MAX_BYTES, keeping idle & active client RAM well below 15 MB.
//   * Trimming copies survivors into the spare arena and resets the old one in
//     one O(1) bulk reset; channel switching resets both arenas in nanoseconds.

#define MW_CAPACITY            1000u
#define MW_TRIM_CHUNK          (MW_CAPACITY / 4u)
#define MW_MAX_MESSAGE_BYTES   ((size_t)PROTO_MAX_TEXT_BYTES + 1u + PROTO_MAX_NAME_BYTES + 1u)
#define MW_ARENA_INITIAL_BYTES (64u * 1024u)
#define MW_ARENA_BYTES         ((size_t)MW_CAPACITY * MW_MAX_MESSAGE_BYTES + 4096u)

// Synthetic id range for optimistic local messages not yet ACKed by the server.
// Strictly above any real SQLite autoincrement id so items[] stays sorted.
#define MW_PENDING_ID_BASE     (1ull << 62)

// Distinct reaction names shown under one message (the hub enforces the same
// cap, HUB_MAX_REACTIONS_PER_MESSAGE).
#define MSG_MAX_REACTIONS 20u

typedef struct {
    char name[EMOJI_MAX_NAME_BYTES + 1];  // Shortcode or custom emote name.
    uint32_t count;
    bool is_mine;
} MsgReaction;

typedef enum {
    MSG_DELIVERY_CONFIRMED = 0,
    MSG_DELIVERY_PENDING   = 1,  // Optimistically rendered; awaiting server MESSAGE_ACK.
    MSG_DELIVERY_FAILED    = 2,  // Local send failed or disconnected before ACK.
    MSG_DELIVERY_QUEUED    = 3,  // Persisted in pending_outbox; flushes on reconnect (Part 12).
} MsgDeliveryState;

// Input descriptor passed to mw_insert / mw_insert_pending / mw_insert_queued.
typedef struct {
    uint64_t id;  // Confirmed server id (ignored / 0 for mw_insert_pending).
    uint64_t author_id;
    StrSlice author;
    StrSlice body;
    int64_t sent_at_ms;
    bool has_attachment;
    Attachment attachment;
    uint64_t parent_id;
    bool broadcast_to_channel;
    uint32_t reply_count;
    int64_t last_reply_at_ms;
    int64_t edited_at_ms;
    bool is_deleted;
} ChatMessageInput;

typedef struct {
    uint64_t id;
    uint64_t client_nonce;      // Non-zero while pending, queued, or failed; 0 once reconciled.
    MsgDeliveryState delivery;
    uint64_t author_id;
    ArenaSlice author_slice;    // (offset, len) in the active window arena.
    ArenaSlice body_slice;      // (offset, len) in the active window arena.
    int64_t sent_at_ms;
    bool has_attachment;
    Attachment attachment;  // Value type: no arena needed.
    uint64_t parent_id;
    bool broadcast_to_channel;
    uint32_t reply_count;
    int64_t last_reply_at_ms;
    int64_t edited_at_ms;
    bool is_deleted;
    // Part 22: reactions live in the window's sparse pool (most messages
    // have none, and an inline array cost ~800 bytes per loaded message).
    // 1-based index of this message's block, 0 = no reactions; read them
    // with mw_msg_reaction.
    uint32_t reaction_block;
    uint32_t reaction_count;  // In first-used order, at most MSG_MAX_REACTIONS.
    // Layout cache, filled in after the row is drawn. 0 = never measured.
    float height;
    float height_width;  // Feed width the height was measured at.
} ChatMessage;

// One message's reactions (Part 22 reaction pool).
typedef struct {
    MsgReaction items[MSG_MAX_REACTIONS];
} MsgReactionBlock;

typedef struct {
    Arena arenas[2];
    uint32_t active_arena;
    ChatMessage *items;  // MW_CAPACITY slots (heap).
    size_t count;
    uint64_t channel_id;
    uint64_t pending_seq;  // Monotonic suffix for MW_PENDING_ID_BASE ids.
    bool has_older;
    bool has_newer;
    // Part 22: reaction blocks, handed out on a message's first reaction and
    // returned when its reactions are cleared or the message leaves the
    // window. Grows on demand up to one block per loaded message.
    MsgReactionBlock *reaction_blocks;
    size_t reaction_block_cap;
    size_t reaction_block_used;  // Blocks ever handed out since the last reset.
    uint32_t *reaction_free;     // 1-based indexes of returned blocks.
    size_t reaction_free_count;
    size_t reaction_free_cap;
} MessageWindow;

// Which end to drop from when the window is full.
typedef enum {
    MW_TRIM_OLDEST,  // Appending newer messages (user is at the bottom).
    MW_TRIM_NEWEST,  // Prepending older messages (user scrolled up).
} MwTrimSide;

typedef enum {
    MW_INSERTED,
    MW_DUPLICATE,     // Same id (or client_nonce) already present.
    MW_OUT_OF_RANGE,  // Would break contiguity; the database still has it.
    MW_FAILED,        // Invalid input or out of memory.
} MwInsertResult;

static inline bool mw_id_is_pending(uint64_t id) {
    return id >= MW_PENDING_ID_BASE;
}

static inline StrSlice mw_msg_author(const MessageWindow *window, const ChatMessage *msg) {
    return arena_slice_str(&window->arenas[window->active_arena], msg->author_slice);
}

static inline StrSlice mw_msg_body(const MessageWindow *window, const ChatMessage *msg) {
    return arena_slice_str(&window->arenas[window->active_arena], msg->body_slice);
}

// Reaction `slot` of `msg` (a message of `window`), or NULL past the last one.
static inline const MsgReaction *mw_msg_reaction(const MessageWindow *window, const ChatMessage *msg,
                                                 uint32_t slot) {
    if (slot >= msg->reaction_count || msg->reaction_block == 0 ||
        msg->reaction_block > window->reaction_block_used) {
        return NULL;
    }
    return &window->reaction_blocks[msg->reaction_block - 1u].items[slot];
}

ErrCode mw_init(MessageWindow *window);
void mw_destroy(MessageWindow *window);
// Empties the window and points it at another channel in O(1).
void mw_reset(MessageWindow *window, uint64_t channel_id);

// Copies msg's strings into the active arena as ArenaSlices. Layout fields start unmeasured.
MwInsertResult mw_insert(MessageWindow *window, const ChatMessageInput *msg, MwTrimSide trim_side);

// Optimistic local send (Part 7): appends a pending message immediately using
// `client_nonce` (must be non-zero). Reconciled asynchronously via mw_reconcile_ack.
MwInsertResult mw_insert_pending(MessageWindow *window, uint64_t client_nonce,
                                 const ChatMessageInput *msg);
// Offline compose queue entry (Part 12): rendered with MSG_DELIVERY_QUEUED.
MwInsertResult mw_insert_queued(MessageWindow *window, uint64_t client_nonce,
                                const ChatMessageInput *msg);
// In-place message edit / deletion tombstone / thread reply counter updates (Part 12).
bool mw_apply_edit(MessageWindow *window, uint64_t message_id, StrSlice new_body, int64_t edited_at_ms);
bool mw_apply_delete(MessageWindow *window, uint64_t message_id);
bool mw_bump_reply_count(MessageWindow *window, uint64_t parent_id, int64_t reply_at_ms);
bool mw_dec_reply_count(MessageWindow *window, uint64_t parent_id);
const ChatMessage *mw_last_own_editable(const MessageWindow *window, uint64_t self_user_id);
// Reconciles a pending message matching `client_nonce` to the authoritative
// server `message_id` and `sent_at_ms`, preserving sorted order and deduplicating
// if the confirmed message already arrived. Returns true if a pending entry matched.
bool mw_reconcile_ack(MessageWindow *window, uint64_t client_nonce, uint64_t message_id,
                      int64_t sent_at_ms);
// Marks a pending optimistic message as failed. Returns true if found.
bool mw_fail_pending(MessageWindow *window, uint64_t client_nonce);
// Marks all still-pending optimistic messages as failed (e.g. on disconnect).
void mw_fail_all_pending(MessageWindow *window);

// Index of `id` (confirmed or synthetic pending), or -1.
int64_t mw_find(const MessageWindow *window, uint64_t id);
// Index of pending/failed message with `client_nonce`, or -1.
int64_t mw_find_nonce(const MessageWindow *window, uint64_t client_nonce);
// Confirmed message id bounds (ignores pending optimistic sends); 0 when none.
uint64_t mw_first_id(const MessageWindow *window);
uint64_t mw_last_id(const MessageWindow *window);

// Reactions come from the database (store pages), never from counting live
// events, so a refresh replaces them. Both invalidate the row's height.
// Clears the reactions of every loaded message with first_id <= id <= last_id.
void mw_clear_reactions(MessageWindow *window, uint64_t first_id, uint64_t last_id);
// Appends one aggregated reaction to message `id` (ignored when the message
// is not loaded, the name is invalid or the message is at its cap).
void mw_add_reaction(MessageWindow *window, uint64_t id, StrSlice name, uint32_t count, bool is_mine);
// Clears cached row heights after a zoom or message-density change (Part 11).
void mw_invalidate_heights(MessageWindow *window);

#endif
