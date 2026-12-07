#include "ui/message_window.h"

#include <stdlib.h>
#include <string.h>

ErrCode mw_init(MessageWindow *window) {
    if (window == NULL) {
        return ERR_INVALID_ARG;
    }
    MessageWindow fresh = {0};
    ErrCode err = arena_init(&fresh.arenas[0], MW_ARENA_BYTES);
    if (err == ERR_OK) {
        err = arena_init(&fresh.arenas[1], MW_ARENA_BYTES);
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
    memset(window, 0, sizeof(*window));
}

void mw_reset(MessageWindow *window, uint64_t channel_id) {
    arena_reset(&window->arenas[0]);
    arena_reset(&window->arenas[1]);
    window->count = 0;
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

uint64_t mw_first_id(const MessageWindow *window) {
    return (window->count > 0) ? window->items[0].id : 0u;
}

uint64_t mw_last_id(const MessageWindow *window) {
    return (window->count > 0) ? window->items[window->count - 1].id : 0u;
}

// Drops MW_TRIM_CHUNK messages from one end. Survivors' strings are copied
// into the spare arena, then the old arena is reset in one call.
static void mw_trim(MessageWindow *window, MwTrimSide side) {
    size_t drop = (window->count < MW_TRIM_CHUNK) ? window->count : MW_TRIM_CHUNK;
    size_t first = (side == MW_TRIM_OLDEST) ? drop : 0u;
    size_t keep = window->count - drop;
    Arena *old_arena = &window->arenas[window->active_arena];
    Arena *new_arena = &window->arenas[1u - window->active_arena];
    arena_reset(new_arena);
    for (size_t i = 0; i < keep; i++) {
        ChatMessage msg = window->items[first + i];
        // Cannot fail: the arena is sized for MW_CAPACITY worst-case messages.
        msg.author = arena_copy_str(new_arena, msg.author);
        msg.body = arena_copy_str(new_arena, msg.body);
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
    if (window->count == 0) {
        return false;
    }
    bool is_older = id < mw_first_id(window);
    bool is_newer = id > mw_last_id(window);
    return (is_older && window->has_older) || (is_newer && window->has_newer);
}

// A message is text, an attachment, or both.
static bool mw_msg_is_valid(const ChatMessage *msg) {
    bool has_content = msg->body.len > 0 || msg->has_attachment;
    return msg->id != 0 && has_content && msg->body.len <= PROTO_MAX_TEXT_BYTES &&
           msg->author.len <= PROTO_MAX_NAME_BYTES && msg->body.ptr != NULL;
}

MwInsertResult mw_insert(MessageWindow *window, const ChatMessage *msg, MwTrimSide trim_side) {
    if (window == NULL || msg == NULL || !mw_msg_is_valid(msg)) {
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
    ChatMessage copy = *msg;
    copy.author = arena_copy_str(arena, msg->author);
    copy.body = arena_copy_str(arena, msg->body);
    copy.height = 0.0f;
    copy.height_width = 0.0f;
    if (copy.author.ptr == NULL || copy.body.ptr == NULL) {
        return MW_FAILED;
    }
    size_t pos = mw_lower_bound(window, msg->id);
    memmove(&window->items[pos + 1], &window->items[pos], (window->count - pos) * sizeof(ChatMessage));
    window->items[pos] = copy;
    window->count++;
    return MW_INSERTED;
}

void mw_clear_reactions(MessageWindow *window, uint64_t first_id, uint64_t last_id) {
    for (size_t i = mw_lower_bound(window, first_id); i < window->count && window->items[i].id <= last_id; i++) {
        ChatMessage *msg = &window->items[i];
        if (msg->reaction_count > 0) {
            msg->reaction_count = 0;
            msg->height = 0.0f;  // The reaction row disappears.
        }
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
    MsgReaction *r = &msg->reactions[msg->reaction_count++];
    memset(r, 0, sizeof(*r));
    memcpy(r->name, name.ptr, name.len);
    r->count = count;
    r->is_mine = is_mine;
    msg->height = 0.0f;
}
