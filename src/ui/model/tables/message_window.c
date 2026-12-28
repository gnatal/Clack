#include "ui/model/tables/message_window.h"

#include "core/card.h"

#include <stdlib.h>
#include <string.h>

#include "core/grow.h"

ErrCode mw_init(MessageWindow *window) {
    if (window == NULL) {
        return ERR_INVALID_ARG;
    }
    memset(window, 0, sizeof(*window));
    return ERR_OK;
}

static bool mw_ensure_storage(MessageWindow *window, size_t need_items) {
    Arena *active = &window->arenas[window->active_arena];
    if (active->base == NULL &&
        arena_init_growable(active, MW_ARENA_INITIAL_BYTES, MW_ARENA_BYTES) != ERR_OK) {
        return false;
    }
    if (need_items <= window->cap) {
        return true;
    }
    void *items = window->items;
    ErrCode err = grow_reserve(&items, &window->cap, need_items, sizeof(ChatMessage), MW_CAPACITY);
    window->items = items;
    return err == ERR_OK;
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
    free(window->attachments);
    free(window->attachment_free);
    memset(window, 0, sizeof(*window));
}

static void mw_release_attachment(MessageWindow *window, ChatMessage *msg) {
    uint32_t slot = msg->attachment_slot;
    msg->attachment_slot = 0;
    msg->has_attachment = false;
    if (slot == 0) {
        return;
    }
    void *items = window->attachment_free;
    ErrCode err = grow_reserve(&items, &window->attachment_free_cap, window->attachment_free_count + 1u,
                               sizeof(uint32_t), MW_CAPACITY + 1u);
    window->attachment_free = items;
    if (err == ERR_OK) {
        window->attachment_free[window->attachment_free_count++] = slot;
    }
}

static bool mw_acquire_attachment(MessageWindow *window, const Attachment *att, uint32_t *out_slot) {
    uint32_t slot = 0;
    if (window->attachment_free_count > 0) {
        slot = window->attachment_free[--window->attachment_free_count];
    } else {
        void *items = window->attachments;
        if (grow_reserve(&items, &window->attachment_cap, window->attachment_used + 1u,
                         sizeof(Attachment), MW_CAPACITY + 1u) != ERR_OK) {
            window->attachments = items;
            return false;
        }
        window->attachments = items;
        window->attachment_used++;
        slot = (uint32_t)window->attachment_used;
    }
    window->attachments[slot - 1u] = *att;
    *out_slot = slot;
    return true;
}

static void mw_release_reactions(MessageWindow *window, ChatMessage *msg) {
    uint32_t block = msg->reaction_block;
    msg->reaction_block = 0;
    msg->reaction_count = 0;
    if (block == 0) {
        return;
    }
    void *items = window->reaction_free;
    ErrCode err = grow_reserve(&items, &window->reaction_free_cap, window->reaction_free_count + 1u,
                               sizeof(uint32_t), MW_CAPACITY + 1u);
    window->reaction_free = items;
    if (err == ERR_OK) {
        window->reaction_free[window->reaction_free_count++] = block;
    }
}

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
    window->reaction_block_used = 0;
    window->reaction_free_count = 0;
    window->attachment_used = 0;
    window->attachment_free_count = 0;
    window->channel_id = channel_id;
    window->has_older = false;
    window->has_newer = false;
}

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
    for (size_t i = window->count; i > 0; i--) {
        if (!mw_id_is_pending(window->items[i - 1u].id)) {
            return window->items[i - 1u].id;
        }
    }
    return 0u;
}

static bool mw_trim(MessageWindow *window, MwTrimSide side) {
    size_t drop = (window->count < MW_TRIM_CHUNK) ? window->count : MW_TRIM_CHUNK;
    size_t first = (side == MW_TRIM_OLDEST) ? drop : 0u;
    size_t keep = window->count - drop;
    Arena *old_arena = &window->arenas[window->active_arena];
    Arena *new_arena = &window->arenas[1u - window->active_arena];
    if (new_arena->base == NULL &&
        arena_init_growable(new_arena, MW_ARENA_INITIAL_BYTES, MW_ARENA_BYTES) != ERR_OK) {
        return false;
    }
    size_t drop_first = (side == MW_TRIM_OLDEST) ? 0u : keep;
    for (size_t i = drop_first; i < drop_first + drop; i++) {
        mw_release_reactions(window, &window->items[i]);
        mw_release_attachment(window, &window->items[i]);
    }
    arena_reset(new_arena);
    for (size_t i = 0; i < keep; i++) {
        ChatMessage msg = window->items[first + i];
        msg.author_slice = arena_push_str(new_arena, arena_slice_str(old_arena, msg.author_slice));
        msg.body_slice = arena_push_str(new_arena, arena_slice_str(old_arena, msg.body_slice));
        msg.card_slice = arena_push_str(new_arena, arena_slice_str(old_arena, msg.card_slice));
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
    return true;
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

static bool mw_input_is_valid(const ChatMessageInput *msg, bool require_id) {
    bool has_content = msg->body.len > 0 || msg->has_attachment || msg->is_deleted;
    bool id_ok = !require_id || (msg->id != 0 && !mw_id_is_pending(msg->id));
    return id_ok && has_content && msg->body.len <= PROTO_MAX_TEXT_BYTES &&
           msg->author.len <= PROTO_MAX_NAME_BYTES &&
           (msg->body.len == 0 || msg->body.ptr != NULL);
}

static bool mw_build_item(MessageWindow *window, const ChatMessageInput *in, uint64_t id,
                          uint64_t client_nonce, MsgDeliveryState delivery, ChatMessage *out) {
    Arena *arena = &window->arenas[window->active_arena];
    ChatMessage copy = {0};
    copy.id = id;
    copy.client_nonce = client_nonce;
    copy.delivery = delivery;
    copy.author_id = in->author_id;
    copy.author_slice = arena_push_str(arena, in->author);
    StrSlice fallback = in->body;
    StrSlice card = str_make("", 0);
    (void)card_split_body(in->body, &fallback, &card);
    copy.body_slice = arena_push_str(arena, fallback);
    copy.card_slice = arena_push_str(arena, card);
    copy.sent_at_ms = in->sent_at_ms;
    copy.has_attachment = in->has_attachment && !in->is_deleted;
    copy.parent_id = in->parent_id;
    copy.broadcast_to_channel = in->broadcast_to_channel;
    copy.reply_count = in->reply_count;
    copy.last_reply_at_ms = in->last_reply_at_ms;
    copy.edited_at_ms = in->edited_at_ms;
    copy.is_deleted = in->is_deleted;
    if (!arena_slice_is_valid(copy.author_slice) || !arena_slice_is_valid(copy.body_slice) ||
        !arena_slice_is_valid(copy.card_slice)) {
        return false;
    }
    if (copy.has_attachment && !mw_acquire_attachment(window, &in->attachment, &copy.attachment_slot)) {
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
        if (!mw_trim(window, trim_side)) {
            return MW_FAILED;
        }
        if (mw_is_out_of_range(window, msg->id)) {
            return MW_OUT_OF_RANGE;
        }
    }
    if (!mw_ensure_storage(window, window->count + 1u)) {
        return MW_FAILED;
    }
    ChatMessage item = {0};
    if (!mw_build_item(window, msg, msg->id, 0u, MSG_DELIVERY_CONFIRMED, &item)) {
        return MW_FAILED;
    }
    size_t pos = mw_lower_bound(window, msg->id);
    memmove(&window->items[pos + 1], &window->items[pos], (window->count - pos) * sizeof(ChatMessage));
    window->items[pos] = item;
    window->count++;
    return MW_INSERTED;
}

bool mw_replace(MessageWindow *window, const ChatMessageInput *msg) {
    if (window == NULL || msg == NULL || !mw_input_is_valid(msg, true) || msg->is_deleted) {
        return false;
    }
    int64_t idx = mw_find(window, msg->id);
    if (idx < 0) {
        return false;
    }
    ChatMessage *item = &window->items[idx];
    if (item->is_deleted || item->edited_at_ms != 0 || item->author_id != msg->author_id) {
        return false;
    }
    Arena *arena = &window->arenas[window->active_arena];
    StrSlice fallback = msg->body;
    StrSlice card = str_make("", 0);
    (void)card_split_body(msg->body, &fallback, &card);
    ArenaSlice body_slice = arena_push_str(arena, fallback);
    ArenaSlice card_slice = arena_push_str(arena, card);
    if (!arena_slice_is_valid(body_slice) || !arena_slice_is_valid(card_slice)) {
        return false;
    }
    uint32_t att_slot = 0;
    if (msg->has_attachment && !mw_acquire_attachment(window, &msg->attachment, &att_slot)) {
        return false;
    }
    mw_release_attachment(window, item);
    item->body_slice = body_slice;
    item->card_slice = card_slice;
    item->has_attachment = msg->has_attachment;
    item->attachment_slot = att_slot;
    item->parent_id = msg->parent_id;
    item->broadcast_to_channel = msg->broadcast_to_channel;
    item->height = 0.0f;
    item->height_width = 0.0f;
    return true;
}

static MwInsertResult mw_insert_tail_state(MessageWindow *window, uint64_t client_nonce,
                                           MsgDeliveryState delivery, const ChatMessageInput *msg) {
    if (window == NULL || msg == NULL || client_nonce == 0 || !mw_input_is_valid(msg, false)) {
        return MW_FAILED;
    }
    if (mw_find_nonce(window, client_nonce) >= 0) {
        return MW_DUPLICATE;
    }
    if (window->count >= MW_CAPACITY && !mw_trim(window, MW_TRIM_OLDEST)) {
        return MW_FAILED;
    }
    if (!mw_ensure_storage(window, window->count + 1u)) {
        return MW_FAILED;
    }
    uint64_t pending_id = MW_PENDING_ID_BASE + (++window->pending_seq);
    ChatMessage item = {0};
    if (!mw_build_item(window, msg, pending_id, client_nonce, delivery, &item)) {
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
    msg->card_slice = msg->body_slice;
    mw_release_attachment(window, msg);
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
    memmove(&window->items[pos], &window->items[pos + 1u],
            (window->count - pos - 1u) * sizeof(ChatMessage));
    window->count--;

    if (mw_find(window, message_id) >= 0) {
        mw_release_reactions(window, &item);
        mw_release_attachment(window, &item);
        return true;
    }
    item.id = message_id;
    item.client_nonce = 0;
    item.delivery = MSG_DELIVERY_CONFIRMED;
    item.sent_at_ms = sent_at_ms;
    item.height = 0.0f;
    item.height_width = 0.0f;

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
            msg->height = 0.0f;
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
