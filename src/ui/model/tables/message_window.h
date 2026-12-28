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

#define MW_CAPACITY            1000u
#define MW_TRIM_CHUNK          (MW_CAPACITY / 4u)
#define MW_MAX_MESSAGE_BYTES   ((size_t)PROTO_MAX_TEXT_BYTES + 1u + PROTO_MAX_NAME_BYTES + 1u)
#define MW_ARENA_INITIAL_BYTES (64u * 1024u)
#define MW_ARENA_BYTES         ((size_t)MW_CAPACITY * MW_MAX_MESSAGE_BYTES + 4096u)

#define MW_PENDING_ID_BASE     (1ull << 62)

#define MSG_MAX_REACTIONS 20u

typedef struct {
    char name[EMOJI_MAX_NAME_BYTES + 1];
    uint32_t count;
    bool is_mine;
} MsgReaction;

typedef enum {
    MSG_DELIVERY_CONFIRMED = 0,
    MSG_DELIVERY_PENDING   = 1,
    MSG_DELIVERY_FAILED    = 2,
    MSG_DELIVERY_QUEUED    = 3,
} MsgDeliveryState;

typedef struct {
    uint64_t id;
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
    uint64_t client_nonce;
    MsgDeliveryState delivery;
    uint64_t author_id;
    ArenaSlice author_slice;
    ArenaSlice body_slice;
    ArenaSlice card_slice;
    int64_t sent_at_ms;
    bool has_attachment;
    uint32_t attachment_slot;
    uint64_t parent_id;
    bool broadcast_to_channel;
    uint32_t reply_count;
    int64_t last_reply_at_ms;
    int64_t edited_at_ms;
    bool is_deleted;
    uint32_t reaction_block;
    uint32_t reaction_count;
    float height;
    float height_width;
} ChatMessage;

typedef struct {
    MsgReaction items[MSG_MAX_REACTIONS];
} MsgReactionBlock;

typedef struct {
    Arena arenas[2];
    uint32_t active_arena;
    ChatMessage *items;
    size_t count;
    size_t cap;
    uint64_t channel_id;
    uint64_t pending_seq;
    bool has_older;
    bool has_newer;
    MsgReactionBlock *reaction_blocks;
    size_t reaction_block_cap;
    size_t reaction_block_used;
    uint32_t *reaction_free;
    size_t reaction_free_count;
    size_t reaction_free_cap;
    Attachment *attachments;
    size_t attachment_cap;
    size_t attachment_used;
    uint32_t *attachment_free;
    size_t attachment_free_count;
    size_t attachment_free_cap;
} MessageWindow;

typedef enum {
    MW_TRIM_OLDEST,
    MW_TRIM_NEWEST,
} MwTrimSide;

typedef enum {
    MW_INSERTED,
    MW_DUPLICATE,
    MW_OUT_OF_RANGE,
    MW_FAILED,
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

static inline StrSlice mw_msg_card(const MessageWindow *window, const ChatMessage *msg) {
    return arena_slice_str(&window->arenas[window->active_arena], msg->card_slice);
}

static inline const MsgReaction *mw_msg_reaction(const MessageWindow *window, const ChatMessage *msg,
                                                 uint32_t slot) {
    if (slot >= msg->reaction_count || msg->reaction_block == 0 ||
        msg->reaction_block > window->reaction_block_used) {
        return NULL;
    }
    return &window->reaction_blocks[msg->reaction_block - 1u].items[slot];
}

static inline const Attachment *mw_msg_attachment(const MessageWindow *window, const ChatMessage *msg) {
    if (window == NULL || msg == NULL || !msg->has_attachment || msg->attachment_slot == 0 ||
        msg->attachment_slot > window->attachment_used) {
        return NULL;
    }
    return &window->attachments[msg->attachment_slot - 1u];
}

ErrCode mw_init(MessageWindow *window);
void mw_destroy(MessageWindow *window);
void mw_reset(MessageWindow *window, uint64_t channel_id);

MwInsertResult mw_insert(MessageWindow *window, const ChatMessageInput *msg, MwTrimSide trim_side);
bool mw_replace(MessageWindow *window, const ChatMessageInput *msg);

MwInsertResult mw_insert_pending(MessageWindow *window, uint64_t client_nonce,
                                 const ChatMessageInput *msg);
MwInsertResult mw_insert_queued(MessageWindow *window, uint64_t client_nonce,
                                const ChatMessageInput *msg);
bool mw_apply_edit(MessageWindow *window, uint64_t message_id, StrSlice new_body, int64_t edited_at_ms);
bool mw_apply_delete(MessageWindow *window, uint64_t message_id);
bool mw_bump_reply_count(MessageWindow *window, uint64_t parent_id, int64_t reply_at_ms);
bool mw_dec_reply_count(MessageWindow *window, uint64_t parent_id);
const ChatMessage *mw_last_own_editable(const MessageWindow *window, uint64_t self_user_id);
bool mw_reconcile_ack(MessageWindow *window, uint64_t client_nonce, uint64_t message_id,
                      int64_t sent_at_ms);
bool mw_fail_pending(MessageWindow *window, uint64_t client_nonce);
void mw_fail_all_pending(MessageWindow *window);

int64_t mw_find(const MessageWindow *window, uint64_t id);
int64_t mw_find_nonce(const MessageWindow *window, uint64_t client_nonce);
uint64_t mw_first_id(const MessageWindow *window);
uint64_t mw_last_id(const MessageWindow *window);

void mw_clear_reactions(MessageWindow *window, uint64_t first_id, uint64_t last_id);
void mw_add_reaction(MessageWindow *window, uint64_t id, StrSlice name, uint32_t count, bool is_mine);
void mw_invalidate_heights(MessageWindow *window);

#endif
