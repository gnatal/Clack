#ifndef CLACK_UI_AVATAR_TABLE_H
#define CLACK_UI_AVATAR_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/profile.h"

// Avatar textures the UI has loaded (Part 5), keyed by the content digest
// of the rendition. Keying by digest is the whole cache-invalidation story:
// a user who changes their avatar announces a new digest, which is a new
// entry here (and a new file in the disk cache), while every user whose
// digest is unchanged keeps hitting the entry they already have. Nothing is
// ever downloaded twice for the same picture, and an old picture can never
// be shown for a new digest.
//
// Pure logic: textures are opaque and released through a callback, so this
// is unit tested without a GPU. Capacity is fixed; when it is full, the
// entry drawn least recently (and not this frame) is recycled.

#define AVATAR_TABLE_CAPACITY 512u

typedef enum {
    AVATAR_STATE_NONE,      // Known, nothing requested (or recycled).
    AVATAR_STATE_LOADING,   // A worker is reading/decoding it.
    AVATAR_STATE_FETCHING,  // Downloading from the hub.
    AVATAR_STATE_READY,     // Texture set.
    AVATAR_STATE_FAILED,
} AvatarState;

typedef struct {
    bool is_used;
    AvatarRef ref;
    AvatarState state;
    ErrCode error;
    void *texture;
    uint32_t px;  // Side to decode at (set by the app when it requests it).
    uint64_t last_used_frame;
} AvatarEntry;

typedef void (*AvatarTextureFreeFn)(void *texture, void *userdata);

typedef struct {
    AvatarEntry *items;  // AVATAR_TABLE_CAPACITY slots (heap).
    uint64_t frame;
    AvatarTextureFreeFn free_fn;
    void *free_userdata;
} AvatarTable;

ErrCode avatar_table_init(AvatarTable *table, AvatarTextureFreeFn free_fn, void *userdata);
void avatar_table_destroy(AvatarTable *table);

AvatarEntry *avatar_table_find(AvatarTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]);
const AvatarEntry *avatar_table_find_const(const AvatarTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]);
// Finds the entry for `ref`, or creates it (state NONE), recycling the
// least recently drawn entry when full. NULL for an invalid ref, or when
// every entry was drawn this frame.
AvatarEntry *avatar_table_get(AvatarTable *table, const AvatarRef *ref);

void avatar_table_begin_frame(AvatarTable *table);
void avatar_table_touch(AvatarTable *table, AvatarEntry *entry);
// Takes ownership of `texture` (replacing any previous one) and marks READY.
void avatar_table_set_texture(AvatarTable *table, AvatarEntry *entry, void *texture);
// Releases every texture and forgets every entry (e.g. renderer reset).
void avatar_table_clear(AvatarTable *table);

#endif
