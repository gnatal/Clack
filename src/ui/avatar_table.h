#ifndef CLACK_UI_AVATAR_TABLE_H
#define CLACK_UI_AVATAR_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/profile.h"

#define AVATAR_TABLE_CAPACITY 512u

typedef enum {
    AVATAR_STATE_NONE,
    AVATAR_STATE_LOADING,
    AVATAR_STATE_FETCHING,
    AVATAR_STATE_READY,
    AVATAR_STATE_FAILED,
} AvatarState;

typedef struct {
    bool is_used;
    AvatarRef ref;
    AvatarState state;
    ErrCode error;
    void *texture;
    uint32_t px;
    uint64_t last_used_frame;
} AvatarEntry;

typedef void (*AvatarTextureFreeFn)(void *texture, void *userdata);

typedef struct {
    AvatarEntry *items;
    uint64_t frame;
    AvatarTextureFreeFn free_fn;
    void *free_userdata;
} AvatarTable;

ErrCode avatar_table_init(AvatarTable *table, AvatarTextureFreeFn free_fn, void *userdata);
void avatar_table_destroy(AvatarTable *table);

AvatarEntry *avatar_table_find(AvatarTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]);
const AvatarEntry *avatar_table_find_const(const AvatarTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]);
AvatarEntry *avatar_table_get(AvatarTable *table, const AvatarRef *ref);

void avatar_table_begin_frame(AvatarTable *table);
void avatar_table_touch(AvatarTable *table, AvatarEntry *entry);
void avatar_table_set_texture(AvatarTable *table, AvatarEntry *entry, void *texture);
void avatar_table_clear(AvatarTable *table);

#endif
