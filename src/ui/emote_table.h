#ifndef CLACK_UI_EMOTE_TABLE_H
#define CLACK_UI_EMOTE_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/emoji_data.h"
#include "core/err.h"
#include "core/str.h"

// The hub's custom emotes as the UI knows them (Part 4): name, content
// digest, load state and the decoded frames as one GPU texture strip
// (frames side by side, EMOTE_DISPLAY_PX square each).
//
// Pure logic: textures are opaque and released through a callback, so this
// is unit tested without a GPU (tests/unit/test_emote_table.c). Texture
// memory is bounded like MediaTable: past the budget, emotes not drawn this
// frame are released least recently used first and reloaded from the disk
// cache when they scroll back into view.

#define EMOTE_TABLE_BUDGET_BYTES ((size_t)48u * 1024u * 1024u)
// Hash slots for name lookup (power of two, > 2x EMOTE_MAX_COUNT).
#define EMOTE_TABLE_SLOTS 2048u

typedef enum {
    EMOTE_STATE_NONE,      // Known, nothing requested (or texture evicted).
    EMOTE_STATE_LOADING,   // A worker is reading/decoding it.
    EMOTE_STATE_FETCHING,  // Downloading from the hub.
    EMOTE_STATE_READY,     // Texture set.
    EMOTE_STATE_FAILED,
} EmoteState;

typedef struct {
    uint64_t id;
    char name[EMOJI_MAX_NAME_BYTES + 1];
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;
    uint64_t creator_id;
    EmoteState state;
    ErrCode error;
    void *texture;           // Strip of frame_count frames.
    uint32_t frame_count;
    uint32_t frame_px;       // Side of one frame in the strip.
    uint16_t delays_ms[EMOTE_MAX_FRAMES];
    uint32_t total_ms;       // Sum of delays (0 for still images).
    size_t tex_bytes;
    uint64_t last_used_frame;
} Emote;

typedef void (*EmoteTextureFreeFn)(void *texture, void *userdata);

typedef struct {
    Emote *items;  // EMOTE_MAX_COUNT slots, in registration order (heap).
    size_t count;
    uint16_t *slots;  // Name hash -> index + 1 (0 = empty).
    size_t texture_bytes;
    size_t budget_bytes;
    uint64_t frame;
    EmoteTextureFreeFn free_fn;
    void *free_userdata;
} EmoteTable;

ErrCode emote_table_init(EmoteTable *table, size_t budget_bytes, EmoteTextureFreeFn free_fn, void *userdata);
void emote_table_destroy(EmoteTable *table);

// Registers an emote announced by the hub. A repeat of a known id is a
// no-op; a name already used by another id, an invalid name or a full
// table is refused.
ErrCode emote_table_add(EmoteTable *table, uint64_t id, StrSlice name, const uint8_t sha256[ATTACH_SHA256_BYTES],
                        uint64_t size, uint64_t creator_id);
// Part 21: an admin removed or renamed an emote (by id). Remove releases its
// texture; rename refuses a name another emote holds.
bool emote_table_remove(EmoteTable *table, uint64_t id);
ErrCode emote_table_rename(EmoteTable *table, uint64_t id, StrSlice name);
// Index of an emote by name, or -1.
int32_t emote_table_find(const EmoteTable *table, StrSlice name);
Emote *emote_table_find_sha(EmoteTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]);
Emote *emote_table_at(EmoteTable *table, size_t index);
const Emote *emote_table_at_const(const EmoteTable *table, size_t index);

void emote_table_begin_frame(EmoteTable *table);
void emote_table_touch(EmoteTable *table, Emote *emote);
// Takes ownership of `texture` (a strip of frame_count frames) and the
// delays, then evicts other textures down to the budget.
void emote_table_set_texture(EmoteTable *table, Emote *emote, void *texture, uint32_t frame_px,
                             uint32_t frame_count, const uint16_t *delays_ms);
// Releases every texture (keeps the emote list).
void emote_table_drop_textures(EmoteTable *table);

// Frame to show at `now_ms`, and the time until it changes (UINT32_MAX for
// still emotes). Animations share one clock, so copies stay in step.
uint32_t emote_frame_at(const Emote *emote, uint64_t now_ms, uint32_t *out_wait_ms);

#endif
