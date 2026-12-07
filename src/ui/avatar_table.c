#include "ui/avatar_table.h"

#include <stdlib.h>
#include <string.h>

ErrCode avatar_table_init(AvatarTable *table, AvatarTextureFreeFn free_fn, void *userdata) {
    if (table == NULL) {
        return ERR_INVALID_ARG;
    }
    AvatarTable fresh = {0};
    fresh.items = calloc(AVATAR_TABLE_CAPACITY, sizeof(AvatarEntry));
    if (fresh.items == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    fresh.free_fn = free_fn;
    fresh.free_userdata = userdata;
    *table = fresh;
    return ERR_OK;
}

static void avatar_table_release(AvatarTable *table, AvatarEntry *entry) {
    if (entry->texture != NULL && table->free_fn != NULL) {
        table->free_fn(entry->texture, table->free_userdata);
    }
    memset(entry, 0, sizeof(*entry));
}

void avatar_table_clear(AvatarTable *table) {
    if (table == NULL || table->items == NULL) {
        return;
    }
    for (size_t i = 0; i < AVATAR_TABLE_CAPACITY; i++) {
        avatar_table_release(table, &table->items[i]);
    }
}

void avatar_table_destroy(AvatarTable *table) {
    if (table == NULL) {
        return;
    }
    avatar_table_clear(table);
    free(table->items);
    memset(table, 0, sizeof(*table));
}

const AvatarEntry *avatar_table_find_const(const AvatarTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    if (table == NULL || table->items == NULL || sha256 == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < AVATAR_TABLE_CAPACITY; i++) {
        const AvatarEntry *entry = &table->items[i];
        if (entry->is_used && attachment_sha_equal(entry->ref.sha256, sha256)) {
            return entry;
        }
    }
    return NULL;
}

AvatarEntry *avatar_table_find(AvatarTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    if (table == NULL || table->items == NULL || sha256 == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < AVATAR_TABLE_CAPACITY; i++) {
        AvatarEntry *entry = &table->items[i];
        if (entry->is_used && attachment_sha_equal(entry->ref.sha256, sha256)) {
            return entry;
        }
    }
    return NULL;
}

// A free slot, else the least recently drawn one not drawn this frame.
// Loads in flight are recycled too: their result simply finds no entry.
static AvatarEntry *avatar_table_victim(AvatarTable *table) {
    AvatarEntry *oldest = NULL;
    for (size_t i = 0; i < AVATAR_TABLE_CAPACITY; i++) {
        AvatarEntry *entry = &table->items[i];
        if (!entry->is_used) {
            return entry;
        }
        bool is_older = oldest == NULL || entry->last_used_frame < oldest->last_used_frame;
        if (entry->last_used_frame < table->frame && is_older) {
            oldest = entry;
        }
    }
    return oldest;
}

AvatarEntry *avatar_table_get(AvatarTable *table, const AvatarRef *ref) {
    if (table == NULL || table->items == NULL || ref == NULL || !avatar_ref_is_valid(ref)) {
        return NULL;
    }
    AvatarEntry *entry = avatar_table_find(table, ref->sha256);
    if (entry != NULL) {
        return entry;
    }
    entry = avatar_table_victim(table);
    if (entry == NULL) {
        return NULL;
    }
    avatar_table_release(table, entry);
    entry->is_used = true;
    entry->ref = *ref;
    entry->state = AVATAR_STATE_NONE;
    entry->last_used_frame = table->frame;
    return entry;
}

void avatar_table_begin_frame(AvatarTable *table) {
    if (table != NULL) {
        table->frame++;
    }
}

void avatar_table_touch(AvatarTable *table, AvatarEntry *entry) {
    if (table != NULL && entry != NULL) {
        entry->last_used_frame = table->frame;
    }
}

void avatar_table_set_texture(AvatarTable *table, AvatarEntry *entry, void *texture) {
    if (table == NULL || entry == NULL) {
        return;
    }
    if (entry->texture != NULL && entry->texture != texture && table->free_fn != NULL) {
        table->free_fn(entry->texture, table->free_userdata);
    }
    entry->texture = texture;
    entry->state = AVATAR_STATE_READY;
    entry->error = ERR_OK;
}
