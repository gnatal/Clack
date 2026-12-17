#include "ui/message_window.h"

#include <stdlib.h>
#include <string.h>

#include "core/grow.h"

ErrCode mw_init(MessageWindow *window) {
    if (window == NULL) {
        return ERR_INVALID_ARG;
    }
    MessageWindow fresh = {0};
    ErrCode err = arena_init_growable(&fresh.arenas[0], MW_ARENA_INITIAL_BYTES, MW_ARENA_BYTES);
    if (err == ERR_OK) {
        err = arena_init_growable(&fresh.arenas[1], MW_ARENA_INITIAL_BYTES, MW_ARENA_BYTES);
    }
    if (err == ERR_OK) {
        fresh.items = calloc(MW_CAPACITY, sizeof(ChatMessage));
        err = (fresh.items != NULL) ? ERR_OK : ERR_OUT_OF_MEMORY;
    }
    if (err != ERR_OK) {
        mw_destroy(&fresh);
        return err;
    }
    *window = fresh;
    return ERR_OK;
}

void mw_destroy(MessageWindow *window) {
    if (window == NULL) {
        return;
    }
    arena_destroy(&window->arenas[0]);
    arena_destroy(&window->arenas[1]);
    free(window->items);
    free(window->reaction_blocks);
    free(window->reaction_free);
    memset(window, 0, sizeof(*window));
}

// ---------------------------------------------------------------------------
// Reaction pool (Part 22)
// ---------------------------------------------------------------------------

// Returns msg's block to the pool (no-op without one).
static void mw_release_reactions(MessageWindow *window, ChatMessage *msg) {
    uint32_t block = msg->reaction_block;
    msg->reaction_block = 0;
    msg->reaction_count = 0;
    if (block == 0) {
        return;
    }
    void *items = window->reaction_free;
    // Never more free entries than blocks handed out, which is <= MW_CAPACITY + 1.
    ErrCode err = grow_reserve(&items, &window->reaction_free_cap, window->reaction_free_count + 1u,
                               sizeof(uint32_t), MW_CAPACITY + 1u);
    window->reaction_free = items;
    if (err == ERR_OK) {
        window->reaction_free[window->reaction_free_count++] = block;
    }
    // On failure the block is only leaked until the next mw_reset.
}

// A cleared block for msg (reusing a returned one first); false when the
// pool cannot grow.
static bool mw_acquire_reactions(MessageWindow *window, ChatMessage *msg) {
    uint32_t block = 0;
    if (window->reaction_free_count > 0) {
        block = window->reaction_free[--window->reaction_free_count];
    } else {
        void *items = window->reaction_blocks;
        if (grow_reserve(&items, &window->reaction_block_cap, window->reaction_block_used + 1u,
                         sizeof(MsgReactionBlock), MW_CAPACITY + 1u) != ERR_OK) {
            window->reaction_blocks = items;
            return false;
        }
        window->reaction_blocks = items;
        window->reaction_block_used++;
        block = (uint32_t)window->reaction_block_used;
    }
    memset(&window->reaction_blocks[block - 1u], 0, sizeof(MsgReactionBlock));
    msg->reaction_block = block;
    msg->reaction_count = 0;
    return true;
}

void mw_reset(MessageWindow *window, uint64_t channel_id) {
    arena_reset(&window->arenas[0]);
    arena_reset(&window->arenas[1]);
    window->active_arena = 0;
    window->count = 0;
    window->reaction_block_used = 0;  // Every block is free again.
    window->reaction_free_count = 0;
    window->channel_id = channel_id;
    window->has_older = false;
    window->has_newer = false;
}

// Index of the first item with id >= `id`.
static size_t mw_lower_bound(const MessageWindow *window, uint64_t id) {
    size_t lo = 0;
    size_t hi = window->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        if (window->items[mid].id < id) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo;
}

int64_t mw_find(const MessageWindow *window, uint64_t id) {
    size_t i = mw_lower_bound(window, id);
    return (i < window->count && window->items[i].id == id) ? (int64_t)i : -1;
}

int64_t mw_find_nonce(const MessageWindow *window, uint64_t client_nonce) {
    if (window == NULL || client_nonce == 0) {
        return -1;
    }
    // Pending entries live at the tail, so scanning backwards is O(1) typically.
    for (size_t i = window->count; i > 0; i--) {
        const ChatMessage *msg = &window->items[i - 1u];
        if (msg->client_nonce == client_nonce) {
            return (int64_t)(i - 1u);
        }
        if (!mw_id_is_pending(msg->id)) {
            break;
        }
    }
    return -1;
}

uint64_t mw_first_id(const MessageWindow *window) {
    if (window->count == 0 || mw_id_is_pending(window->items[0].id)) {
        return 0u;
    }
    return window->items[0].id;
}

uint64_t mw_last_id(const MessageWindow *window) {
    // Walk back past any pending optimistic tail entries to find the last
    // authoritative server id.
    for (size_t i = window->count; i > 0; i--) {
        if (!mw_id_is_pending(window->items[i - 1u].id)) {
            return window->items[i - 1u].id;
        }
    }
    return 0u;
}

// Drops MW_TRIM_CHUNK messages from one end. Survivors' arena slices are
// compacted into the spare arena, then the old arena is reset in one O(1) call.
static void mw_trim(MessageWindow *window, MwTrimSide side) {
    size_t drop = (window->count < MW_TRIM_CHUNK) ? window->count : MW_TRIM_CHUNK;
    size_t first = (side == MW_TRIM_OLDEST) ? drop : 0u;
    size_t keep = window->count - drop;
    Arena *old_arena = &window->arenas[window->active_arena];
    Arena *new_arena = &window->arenas[1u - window->active_arena];
    size_t drop_first = (side == MW_TRIM_OLDEST) ? 0u : keep;
    for (size_t i = drop_first; i < drop_first + drop; i++) {
        mw_release_reactions(window, &window->items[i]);
    }
    arena_reset(new_arena);
    for (size_t i = 0; i < keep; i++) {
        ChatMessage msg = window->items[first + i];
        // Compact slices into new_arena (max_capacity guarantees fit).
        msg.author_slice = arena_push_str(new_arena, arena_slice_str(old_arena, msg.author_slice));
        msg.body_slice = arena_push_str(new_arena, arena_slice_str(old_arena, msg.body_slice));
        window->items[i] = msg;
    }
    arena_reset(old_arena);
    window->active_arena = 1u - window->active_arena;
    window->count = keep;
    if (side == MW_TRIM_OLDEST) {
        window->has_older = true;
    } else {
        window->has_newer = true;
    }
}

static bool mw_is_out_of_range(const MessageWindow *window, uint64_t id) {
    uint64_t first = mw_first_id(window);
    uint64_t last = mw_last_id(window);
    if (first == 0 || last == 0) {
        return false;
    }
    bool is_older = id < first;
    bool is_newer = id > last;
    return (is_older && window->has_older) || (is_newer && window->has_newer);
}

// A message is text, an attachment, both, or a deletion tombstone.
static bool mw_input_is_valid(const ChatMessageInput *msg, bool require_id) {
    bool has_content = msg->body.len > 0 || msg->has_attachment || msg->is_deleted;
    bool id_ok = !require_id || (msg->id != 0 && !mw_id_is_pending(msg->id));
    return id_ok && has_content && msg->body.len <= PROTO_MAX_TEXT_BYTES &&
           msg->author.len <= PROTO_MAX_NAME_BYTES &&
           (msg->body.len == 0 || msg->body.ptr != NULL);
}

static bool mw_build_item(Arena *arena, const ChatMessageInput *in, uint64_t id,
                          uint64_t client_nonce, MsgDeliveryState delivery, ChatMessage *out) {
    ChatMessage copy = {0};
    copy.id = id;
    copy.client_nonce = client_nonce;
    copy.delivery = delivery;
    copy.author_id = in->author_id;
    copy.author_slice = arena_push_str(arena, in->author);
    copy.body_slice = arena_push_str(arena, in->body);
    copy.sent_at_ms = in->sent_at_ms;
    copy.has_attachment = in->has_attachment && !in->is_deleted;
    if (copy.has_attachment) {
        copy.attachment = in->attachment;
    }
    copy.parent_id = in->parent_id;
    copy.broadcast_to_channel = in->broadcast_to_channel;
    copy.reply_count = in->reply_count;
    copy.last_reply_at_ms = in->last_reply_at_ms;
    copy.edited_at_ms = in->edited_at_ms;
    copy.is_deleted = in->is_deleted;
    if (!arena_slice_is_valid(copy.author_slice) || !arena_slice_is_valid(copy.body_slice)) {
        return false;
    }
    *out = copy;
    return true;
}

MwInsertResult mw_insert(MessageWindow *window, const ChatMessageInput *msg, MwTrimSide trim_side) {
    if (window == NULL || msg == NULL || !mw_input_is_valid(msg, true)) {
        return MW_FAILED;
    }
    if (mw_find(window, msg->id) >= 0) {
        return MW_DUPLICATE;
    }
    if (mw_is_out_of_range(window, msg->id)) {
        return MW_OUT_OF_RANGE;
    }
    if (window->count >= MW_CAPACITY) {
        mw_trim(window, trim_side);
        if (mw_is_out_of_range(window, msg->id)) {
            return MW_OUT_OF_RANGE;  // It fell into the part we just dropped.
        }
    }
    Arena *arena = &window->arenas[window->active_arena];
    ChatMessage item = {0};
    if (!mw_build_item(arena, msg, msg->id, 0u, MSG_DELIVERY_CONFIRMED, &item)) {
        return MW_FAILED;
    }
    size_t pos = mw_lower_bound(window, msg->id);
    memmove(&window->items[pos + 1], &window->items[pos], (window->count - pos) * sizeof(ChatMessage));
    window->items[pos] = item;
    window->count++;
    return MW_INSERTED;
}

static MwInsertResult mw_insert_tail_state(MessageWindow *window, uint64_t client_nonce,
                                           MsgDeliveryState delivery, const ChatMessageInput *msg) {
    if (window == NULL || msg == NULL || client_nonce == 0 || !mw_input_is_valid(msg, false)) {
        return MW_FAILED;
    }
    if (mw_find_nonce(window, client_nonce) >= 0) {
        return MW_DUPLICATE;
    }
    if (window->count >= MW_CAPACITY) {
        mw_trim(window, MW_TRIM_OLDEST);
    }
    uint64_t pending_id = MW_PENDING_ID_BASE + (++window->pending_seq);
    Arena *arena = &window->arenas[window->active_arena];
    ChatMessage item = {0};
    if (!mw_build_item(arena, msg, pending_id, client_nonce, delivery, &item)) {
        return MW_FAILED;
    }
    window->items[window->count] = item;
    window->count++;
    return MW_INSERTED;
}

MwInsertResult mw_insert_pending(MessageWindow *window, uint64_t client_nonce,
                                 const ChatMessageInput *msg) {
    return mw_insert_tail_state(window, client_nonce, MSG_DELIVERY_PENDING, msg);
}

MwInsertResult mw_insert_queued(MessageWindow *window, uint64_t client_nonce,
                                const ChatMessageInput *msg) {
    return mw_insert_tail_state(window, client_nonce, MSG_DELIVERY_QUEUED, msg);
}

bool mw_apply_edit(MessageWindow *window, uint64_t message_id, StrSlice new_body, int64_t edited_at_ms) {
    if (window == NULL || message_id == 0 || new_body.len == 0 || new_body.len > PROTO_MAX_TEXT_BYTES) {
        return false;
    }
    int64_t idx = mw_find(window, message_id);
    if (idx < 0) {
        return false;
    }
    ChatMessage *msg = &window->items[idx];
    if (msg->is_deleted) {
        return false;
    }
    Arena *arena = &window->arenas[window->active_arena];
    ArenaSlice slice = arena_push_str(arena, new_body);
    if (!arena_slice_is_valid(slice)) {
        return false;
    }
    msg->body_slice = slice;
    msg->edited_at_ms = (edited_at_ms > 0) ? edited_at_ms : 1;
    msg->height = 0.0f;
    msg->height_width = 0.0f;
    return true;
}

bool mw_apply_delete(MessageWindow *window, uint64_t message_id) {
    if (window == NULL || message_id == 0) {
        return false;
    }
    int64_t idx = mw_find(window, message_id);
    if (idx < 0) {
        return false;
    }
    ChatMessage *msg = &window->items[idx];
    msg->is_deleted = true;
    msg->body_slice = arena_push_str(&window->arenas[window->active_arena], str_make("", 0));
    msg->has_attachment = false;
    memset(&msg->attachment, 0, sizeof(msg->attachment));
    msg->height = 0.0f;
    msg->height_width = 0.0f;
    return true;
}

bool mw_bump_reply_count(MessageWindow *window, uint64_t parent_id, int64_t reply_at_ms) {
    if (window == NULL || parent_id == 0) {
        return false;
    }
    int64_t idx = mw_find(window, parent_id);
    if (idx < 0) {
        return false;
    }
    ChatMessage *msg = &window->items[idx];
    msg->reply_count++;
    if (reply_at_ms > msg->last_reply_at_ms) {
        msg->last_reply_at_ms = reply_at_ms;
    }
    msg->height = 0.0f;
    msg->height_width = 0.0f;
    return true;
}

bool mw_dec_reply_count(MessageWindow *window, uint64_t parent_id) {
    if (window == NULL || parent_id == 0) {
        return false;
    }
    int64_t idx = mw_find(window, parent_id);
    if (idx < 0) {
        return false;
    }
    ChatMessage *msg = &window->items[idx];
    if (msg->reply_count > 0) {
        msg->reply_count--;
        msg->height = 0.0f;
        msg->height_width = 0.0f;
        return true;
    }
    return false;
}

const ChatMessage *mw_last_own_editable(const MessageWindow *window, uint64_t self_user_id) {
    if (window == NULL || self_user_id == 0) {
        return NULL;
    }
    for (size_t i = window->count; i > 0; i--) {
        const ChatMessage *msg = &window->items[i - 1u];
        if (msg->delivery == MSG_DELIVERY_CONFIRMED && !msg->is_deleted &&
            msg->author_id == self_user_id && !mw_id_is_pending(msg->id)) {
            return msg;
        }
    }
    return NULL;
}

bool mw_reconcile_ack(MessageWindow *window, uint64_t client_nonce, uint64_t message_id,
                      int64_t sent_at_ms) {
    if (window == NULL || client_nonce == 0 || message_id == 0 || mw_id_is_pending(message_id)) {
        return false;
    }
    int64_t idx = mw_find_nonce(window, client_nonce);
    if (idx < 0) {
        return false;
    }
    size_t pos = (size_t)idx;
    ChatMessage item = window->items[pos];
    // Remove from old tail slot first.
    memmove(&window->items[pos], &window->items[pos + 1u],
            (window->count - pos - 1u) * sizeof(ChatMessage));
    window->count--;

    // If the confirmed PACKET_MESSAGE already arrived, the duplicate pending
    // placeholder is simply dropped.
    if (mw_find(window, message_id) >= 0) {
        mw_release_reactions(window, &item);
        return true;
    }
    item.id = message_id;
    item.client_nonce = 0;
    item.delivery = MSG_DELIVERY_CONFIRMED;
    item.sent_at_ms = sent_at_ms;
    item.height = 0.0f;
    item.height_width = 0.0f;

    // Re-insert into sorted server-id order; arena slices stay valid in place.
    size_t dst = mw_lower_bound(window, message_id);
    memmove(&window->items[dst + 1u], &window->items[dst],
            (window->count - dst) * sizeof(ChatMessage));
    window->items[dst] = item;
    window->count++;
    return true;
}

bool mw_fail_pending(MessageWindow *window, uint64_t client_nonce) {
    int64_t idx = mw_find_nonce(window, client_nonce);
    if (idx < 0) {
        return false;
    }
    ChatMessage *msg = &window->items[idx];
    msg->delivery = MSG_DELIVERY_FAILED;
    msg->height = 0.0f;
    msg->height_width = 0.0f;
    return true;
}

void mw_fail_all_pending(MessageWindow *window) {
    if (window == NULL) {
        return;
    }
    for (size_t i = window->count; i > 0; i--) {
        ChatMessage *msg = &window->items[i - 1u];
        if (!mw_id_is_pending(msg->id)) {
            break;
        }
        if (msg->delivery == MSG_DELIVERY_PENDING) {
            msg->delivery = MSG_DELIVERY_FAILED;
            msg->height = 0.0f;
            msg->height_width = 0.0f;
        }
    }
}

void mw_clear_reactions(MessageWindow *window, uint64_t first_id, uint64_t last_id) {
    for (size_t i = mw_lower_bound(window, first_id); i < window->count && window->items[i].id <= last_id; i++) {
        ChatMessage *msg = &window->items[i];
        if (msg->reaction_count > 0) {
            msg->height = 0.0f;  // The reaction row disappears.
        }
        mw_release_reactions(window, msg);
    }
}

void mw_add_reaction(MessageWindow *window, uint64_t id, StrSlice name, uint32_t count, bool is_mine) {
    int64_t index = mw_find(window, id);
    if (index < 0 || count == 0 || !emoji_name_is_valid(name)) {
        return;
    }
    ChatMessage *msg = &window->items[index];
    if (msg->reaction_count >= MSG_MAX_REACTIONS) {
        return;
    }
    if (msg->reaction_block == 0 && !mw_acquire_reactions(window, msg)) {
        return;
    }
    MsgReaction *r = &window->reaction_blocks[msg->reaction_block - 1u].items[msg->reaction_count++];
    memset(r, 0, sizeof(*r));
    memcpy(r->name, name.ptr, name.len);
    r->count = count;
    r->is_mine = is_mine;
    msg->height = 0.0f;
}

void mw_invalidate_heights(MessageWindow *window) {
    if (window == NULL || window->items == NULL) {
        return;
    }
    for (size_t i = 0; i < window->count; i++) {
        window->items[i].height = 0.0f;
        window->items[i].height_width = 0.0f;
    }
}
