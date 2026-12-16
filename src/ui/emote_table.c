#include "ui/emote_table.h"

#include <stdlib.h>
#include <string.h>

static uint32_t emote_hash(StrSlice name) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < name.len; i++) {
        h ^= (uint8_t)name.ptr[i];
        h *= 16777619u;
    }
    return h;
}

ErrCode emote_table_init(EmoteTable *table, size_t budget_bytes, EmoteTextureFreeFn free_fn, void *userdata) {
    if (table == NULL || free_fn == NULL) {
        return ERR_INVALID_ARG;
    }
    *table = (EmoteTable){0};
    table->items = calloc(EMOTE_MAX_COUNT, sizeof(Emote));
    table->slots = calloc(EMOTE_TABLE_SLOTS, sizeof(uint16_t));
    if (table->items == NULL || table->slots == NULL) {
        emote_table_destroy(table);
        return ERR_OUT_OF_MEMORY;
    }
    table->budget_bytes = budget_bytes;
    table->free_fn = free_fn;
    table->free_userdata = userdata;
    table->frame = 1;
    return ERR_OK;
}

static void emote_release(EmoteTable *table, Emote *emote) {
    if (emote->texture != NULL) {
        table->free_fn(emote->texture, table->free_userdata);
        emote->texture = NULL;
        table->texture_bytes -= emote->tex_bytes;
        emote->tex_bytes = 0;
    }
    if (emote->state == EMOTE_STATE_READY) {
        emote->state = EMOTE_STATE_NONE;
    }
}

void emote_table_drop_textures(EmoteTable *table) {
    for (size_t i = 0; i < table->count; i++) {
        emote_release(table, &table->items[i]);
    }
}

void emote_table_destroy(EmoteTable *table) {
    if (table == NULL) {
        return;
    }
    if (table->items != NULL && table->free_fn != NULL) {
        emote_table_drop_textures(table);
    }
    free(table->items);
    table->items = NULL;
    free(table->slots);
    table->slots = NULL;
    table->count = 0;
}

// Slot holding `name`, or the empty slot where it would go.
static size_t emote_slot_for(const EmoteTable *table, StrSlice name) {
    size_t mask = EMOTE_TABLE_SLOTS - 1u;
    size_t slot = emote_hash(name) & mask;
    // The table is never more than 1/4 full, so an empty slot always exists.
    while (table->slots[slot] != 0) {
        const Emote *e = &table->items[table->slots[slot] - 1u];
        if (str_equals(str_from_cstr(e->name), name)) {
            break;
        }
        slot = (slot + 1u) & mask;
    }
    return slot;
}

int32_t emote_table_find(const EmoteTable *table, StrSlice name) {
    if (table->items == NULL || name.len == 0 || name.len > EMOJI_MAX_NAME_BYTES) {
        return -1;
    }
    uint16_t entry = table->slots[emote_slot_for(table, name)];
    return (entry == 0) ? -1 : (int32_t)(entry - 1u);
}

static bool emote_id_known(const EmoteTable *table, uint64_t id) {
    for (size_t i = 0; i < table->count; i++) {
        if (table->items[i].id == id) {
            return true;
        }
    }
    return false;
}

ErrCode emote_table_add(EmoteTable *table, uint64_t id, StrSlice name, const uint8_t sha256[ATTACH_SHA256_BYTES],
                        uint64_t size, uint64_t creator_id) {
    if (table == NULL || sha256 == NULL || !emote_name_is_valid(name) || size == 0 || size > EMOTE_MAX_BYTES) {
        return ERR_INVALID_ARG;
    }
    if (emote_id_known(table, id)) {
        return ERR_OK;  // Bootstrap and live broadcasts may overlap.
    }
    size_t slot = emote_slot_for(table, name);
    if (table->slots[slot] != 0) {
        return ERR_ALREADY_EXISTS;
    }
    if (table->count >= EMOTE_MAX_COUNT) {
        return ERR_LIMIT_REACHED;
    }
    Emote *e = &table->items[table->count];
    *e = (Emote){0};
    e->id = id;
    memcpy(e->name, name.ptr, name.len);
    memcpy(e->sha256, sha256, ATTACH_SHA256_BYTES);
    e->size = size;
    e->creator_id = creator_id;
    table->count++;
    table->slots[slot] = (uint16_t)table->count;
    return ERR_OK;
}

// Part 21: every slot again, after a removal or rename moved names.
static void emote_rebuild_slots(EmoteTable *table) {
    memset(table->slots, 0, EMOTE_TABLE_SLOTS * sizeof(table->slots[0]));
    for (size_t i = 0; i < table->count; i++) {
        size_t slot = emote_slot_for(table, str_from_cstr(table->items[i].name));
        table->slots[slot] = (uint16_t)(i + 1u);
    }
}

static int32_t emote_index_of_id(const EmoteTable *table, uint64_t id) {
    for (size_t i = 0; i < table->count; i++) {
        if (table->items[i].id == id) {
            return (int32_t)i;
        }
    }
    return -1;
}

bool emote_table_remove(EmoteTable *table, uint64_t id) {
    int32_t index = (table != NULL) ? emote_index_of_id(table, id) : -1;
    if (index < 0) {
        return false;
    }
    emote_release(table, &table->items[index]);
    size_t tail = table->count - (size_t)index - 1u;
    if (tail > 0) {
        memmove(&table->items[index], &table->items[index + 1], tail * sizeof(Emote));
    }
    table->count--;
    table->items[table->count] = (Emote){0};
    emote_rebuild_slots(table);
    return true;
}

ErrCode emote_table_rename(EmoteTable *table, uint64_t id, StrSlice name) {
    if (table == NULL || !emote_name_is_valid(name)) {
        return ERR_INVALID_ARG;
    }
    int32_t index = emote_index_of_id(table, id);
    if (index < 0) {
        return ERR_NOT_FOUND;
    }
    int32_t holder = emote_table_find(table, name);
    if (holder == index) {
        return ERR_OK;
    }
    if (holder >= 0) {
        return ERR_ALREADY_EXISTS;
    }
    Emote *e = &table->items[index];
    memset(e->name, 0, sizeof(e->name));
    memcpy(e->name, name.ptr, name.len);
    emote_rebuild_slots(table);
    return ERR_OK;
}

Emote *emote_table_find_sha(EmoteTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    for (size_t i = 0; i < table->count; i++) {
        if (attachment_sha_equal(table->items[i].sha256, sha256)) {
            return &table->items[i];
        }
    }
    return NULL;
}

Emote *emote_table_at(EmoteTable *table, size_t index) {
    return (index < table->count) ? &table->items[index] : NULL;
}

const Emote *emote_table_at_const(const EmoteTable *table, size_t index) {
    return (index < table->count) ? &table->items[index] : NULL;
}

void emote_table_begin_frame(EmoteTable *table) {
    table->frame++;
}

void emote_table_touch(EmoteTable *table, Emote *emote) {
    emote->last_used_frame = table->frame;
}

static void emote_evict_to_budget(EmoteTable *table, const Emote *keep) {
    while (table->texture_bytes > table->budget_bytes) {
        Emote *victim = NULL;
        for (size_t i = 0; i < table->count; i++) {
            Emote *e = &table->items[i];
            bool is_candidate = e != keep && e->texture != NULL && e->last_used_frame < table->frame;
            if (is_candidate && (victim == NULL || e->last_used_frame < victim->last_used_frame)) {
                victim = e;
            }
        }
        if (victim == NULL) {
            return;  // Everything left is on screen: allow going over briefly.
        }
        emote_release(table, victim);
    }
}

void emote_table_set_texture(EmoteTable *table, Emote *emote, void *texture, uint32_t frame_px,
                             uint32_t frame_count, const uint16_t *delays_ms) {
    if (texture == NULL || frame_count == 0 || frame_count > EMOTE_MAX_FRAMES || delays_ms == NULL) {
        return;
    }
    emote_release(table, emote);
    emote->texture = texture;
    emote->frame_px = frame_px;
    emote->frame_count = frame_count;
    emote->total_ms = 0;
    for (uint32_t i = 0; i < frame_count; i++) {
        emote->delays_ms[i] = delays_ms[i];
        emote->total_ms += (frame_count > 1) ? delays_ms[i] : 0u;
    }
    emote->tex_bytes = (size_t)frame_px * frame_px * 4u * frame_count;
    emote->state = EMOTE_STATE_READY;
    emote->last_used_frame = table->frame;
    table->texture_bytes += emote->tex_bytes;
    emote_evict_to_budget(table, emote);
}

uint32_t emote_frame_at(const Emote *emote, uint64_t now_ms, uint32_t *out_wait_ms) {
    uint32_t wait = UINT32_MAX;
    uint32_t frame = 0;
    if (emote->frame_count > 1 && emote->total_ms > 0) {
        uint32_t t = (uint32_t)(now_ms % emote->total_ms);
        uint32_t acc = 0;
        for (frame = 0; frame < emote->frame_count; frame++) {
            acc += emote->delays_ms[frame];
            if (t < acc) {
                wait = acc - t;
                break;
            }
        }
        if (frame >= emote->frame_count) {
            frame = emote->frame_count - 1u;
            wait = 1u;
        }
    }
    if (out_wait_ms != NULL) {
        *out_wait_ms = wait;
    }
    return frame;
}
