#include "ui/media_table.h"

#include <stdlib.h>
#include <string.h>

ErrCode media_table_init(MediaTable *table, size_t budget_bytes, MediaTextureFreeFn free_fn, void *userdata) {
    if (table == NULL || budget_bytes == 0) {
        return ERR_INVALID_ARG;
    }
    memset(table, 0, sizeof(*table));
    table->entries = calloc(MEDIA_TABLE_CAPACITY, sizeof(MediaEntry));
    if (table->entries == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    table->budget_bytes = budget_bytes;
    table->free_fn = free_fn;
    table->free_userdata = userdata;
    return ERR_OK;
}

static void media_table_drop_texture(MediaTable *table, MediaEntry *entry) {
    if (entry->texture == NULL) {
        return;
    }
    if (table->free_fn != NULL) {
        table->free_fn(entry->texture, table->free_userdata);
    }
    entry->texture = NULL;
    table->texture_bytes -= entry->tex_bytes;
    entry->tex_bytes = 0;
    entry->tex_width = 0;
    entry->tex_height = 0;
    if (entry->state == MEDIA_ENTRY_READY) {
        entry->state = MEDIA_ENTRY_NONE;  // Reload from the disk cache when shown again.
    }
}

void media_table_destroy(MediaTable *table) {
    if (table == NULL || table->entries == NULL) {
        return;
    }
    for (size_t i = 0; i < MEDIA_TABLE_CAPACITY; i++) {
        media_table_drop_texture(table, &table->entries[i]);
    }
    free(table->entries);
    table->entries = NULL;
}

// Index of the entry for sha256, or MEDIA_TABLE_CAPACITY when absent.
static size_t media_table_index(const MediaTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    for (size_t i = 0; table->entries != NULL && i < MEDIA_TABLE_CAPACITY; i++) {
        const MediaEntry *entry = &table->entries[i];
        if (entry->is_used && attachment_sha_equal(entry->sha256, sha256)) {
            return i;
        }
    }
    return MEDIA_TABLE_CAPACITY;
}

MediaEntry *media_table_find(MediaTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    size_t i = media_table_index(table, sha256);
    return (i < MEDIA_TABLE_CAPACITY) ? &table->entries[i] : NULL;
}

MediaEntry *media_table_find_by_cipher(MediaTable *table,
                                       const uint8_t cipher_sha256[ATTACH_SHA256_BYTES]) {
    for (size_t i = 0; table->entries != NULL && i < MEDIA_TABLE_CAPACITY; i++) {
        MediaEntry *entry = &table->entries[i];
        if (entry->is_used && entry->e2ee.is_encrypted &&
            attachment_sha_equal(entry->e2ee.cipher_sha256, cipher_sha256)) {
            return entry;
        }
    }
    return NULL;
}

const MediaEntry *media_table_find_const(const MediaTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    size_t i = media_table_index(table, sha256);
    return (i < MEDIA_TABLE_CAPACITY) ? &table->entries[i] : NULL;
}

static bool media_entry_is_busy(const MediaEntry *entry) {
    return entry->state == MEDIA_ENTRY_LOADING || entry->state == MEDIA_ENTRY_FETCHING;
}

// A free slot, else the least recently used idle entry (recycled).
static MediaEntry *media_table_free_slot(MediaTable *table) {
    MediaEntry *victim = NULL;
    for (size_t i = 0; i < MEDIA_TABLE_CAPACITY; i++) {
        MediaEntry *entry = &table->entries[i];
        if (!entry->is_used) {
            return entry;
        }
        bool is_candidate = !media_entry_is_busy(entry) && entry->last_used_frame < table->frame;
        if (is_candidate && (victim == NULL || entry->last_used_frame < victim->last_used_frame)) {
            victim = entry;
        }
    }
    if (victim != NULL) {
        media_table_drop_texture(table, victim);
        memset(victim, 0, sizeof(*victim));
    }
    return victim;
}

MediaEntry *media_table_get(MediaTable *table, const Attachment *att) {
    if (table == NULL || table->entries == NULL || att == NULL) {
        return NULL;
    }
    MediaEntry *entry = media_table_find(table, att->sha256);
    if (entry != NULL) {
        if (att->e2ee.is_encrypted && !entry->e2ee.is_encrypted) {
            entry->e2ee = att->e2ee;
        }
        return entry;
    }
    entry = media_table_free_slot(table);
    if (entry == NULL) {
        return NULL;
    }
    entry->is_used = true;
    memcpy(entry->sha256, att->sha256, sizeof(entry->sha256));
    entry->size = att->size;
    entry->kind = att->kind;
    entry->e2ee = att->e2ee;
    entry->state = MEDIA_ENTRY_NONE;
    entry->last_used_frame = table->frame;
    return entry;
}

void media_table_begin_frame(MediaTable *table) {
    table->frame++;
}

void media_table_touch(MediaTable *table, MediaEntry *entry, uint64_t now_ms) {
    entry->last_used_frame = table->frame;
    entry->last_used_ms = now_ms;
}

// Evicts least recently drawn textures (never this frame's) until within budget.
static void media_table_enforce_budget(MediaTable *table) {
    while (table->texture_bytes > table->budget_bytes) {
        MediaEntry *victim = NULL;
        for (size_t i = 0; i < MEDIA_TABLE_CAPACITY; i++) {
            MediaEntry *entry = &table->entries[i];
            bool is_candidate = entry->texture != NULL && entry->last_used_frame < table->frame;
            if (is_candidate && (victim == NULL || entry->last_used_frame < victim->last_used_frame)) {
                victim = entry;
            }
        }
        if (victim == NULL) {
            return;  // Everything left is on screen right now.
        }
        media_table_drop_texture(table, victim);
    }
}

void media_table_set_texture(MediaTable *table, MediaEntry *entry, void *texture, uint32_t width,
                             uint32_t height) {
    media_table_drop_texture(table, entry);
    entry->texture = texture;
    entry->tex_width = width;
    entry->tex_height = height;
    entry->tex_bytes = (size_t)width * (size_t)height * 4u;  // Sides <= MEDIA_MAX_THUMB_SIDE.
    table->texture_bytes += entry->tex_bytes;
    entry->state = MEDIA_ENTRY_READY;
    // A fresh texture counts as just used, so it is not the first evicted.
    entry->last_used_frame = table->frame;
    media_table_enforce_budget(table);
}

void media_table_trim(MediaTable *table, uint64_t now_ms, uint64_t idle_ms) {
    for (size_t i = 0; table->entries != NULL && i < MEDIA_TABLE_CAPACITY; i++) {
        MediaEntry *entry = &table->entries[i];
        bool is_idle = entry->last_used_ms + idle_ms <= now_ms && entry->last_used_frame < table->frame;
        if (entry->texture != NULL && is_idle) {
            media_table_drop_texture(table, entry);
        }
    }
}

size_t media_table_texture_count(const MediaTable *table) {
    size_t count = 0;
    for (size_t i = 0; table->entries != NULL && i < MEDIA_TABLE_CAPACITY; i++) {
        count += (table->entries[i].texture != NULL) ? 1u : 0u;
    }
    return count;
}
