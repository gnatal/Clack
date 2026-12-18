#ifndef CLACK_UI_EMOTE_TABLE_H
#define CLACK_UI_EMOTE_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/emoji_data.h"
#include "core/err.h"
#include "core/str.h"

#define EMOTE_TABLE_BUDGET_BYTES ((size_t)48u * 1024u * 1024u)
#define EMOTE_TABLE_SLOTS 2048u

typedef enum {
    EMOTE_STATE_NONE,
    EMOTE_STATE_LOADING,
    EMOTE_STATE_FETCHING,
    EMOTE_STATE_READY,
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
    void *texture;
    uint32_t frame_count;
    uint32_t frame_px;
    uint16_t delays_ms[EMOTE_MAX_FRAMES];
    uint32_t total_ms;
    size_t tex_bytes;
    uint64_t last_used_frame;
} Emote;

typedef void (*EmoteTextureFreeFn)(void *texture, void *userdata);

typedef struct {
    Emote *items;
    size_t count;
    uint16_t *slots;
    size_t texture_bytes;
    size_t budget_bytes;
    uint64_t frame;
    EmoteTextureFreeFn free_fn;
    void *free_userdata;
} EmoteTable;

ErrCode emote_table_init(EmoteTable *table, size_t budget_bytes, EmoteTextureFreeFn free_fn, void *userdata);
void emote_table_destroy(EmoteTable *table);

ErrCode emote_table_add(EmoteTable *table, uint64_t id, StrSlice name, const uint8_t sha256[ATTACH_SHA256_BYTES],
                        uint64_t size, uint64_t creator_id);
bool emote_table_remove(EmoteTable *table, uint64_t id);
ErrCode emote_table_rename(EmoteTable *table, uint64_t id, StrSlice name);
int32_t emote_table_find(const EmoteTable *table, StrSlice name);
Emote *emote_table_find_sha(EmoteTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]);
Emote *emote_table_at(EmoteTable *table, size_t index);
const Emote *emote_table_at_const(const EmoteTable *table, size_t index);

void emote_table_begin_frame(EmoteTable *table);
void emote_table_touch(EmoteTable *table, Emote *emote);
void emote_table_set_texture(EmoteTable *table, Emote *emote, void *texture, uint32_t frame_px,
                             uint32_t frame_count, const uint16_t *delays_ms);
void emote_table_drop_textures(EmoteTable *table);

uint32_t emote_frame_at(const Emote *emote, uint64_t now_ms, uint32_t *out_wait_ms);

#endif
