#ifndef CLACK_UI_MEDIA_TABLE_H
#define CLACK_UI_MEDIA_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"

// What the UI knows about each attachment it has shown recently: whether
// the blob is cached, being fetched or decoded, and its GPU texture (the
// "Explicit Heap / LRU" tier of CLAUDE.md §2). Pure logic: textures are
// opaque pointers released through a callback, so this is unit tested
// without a GPU (tests/unit/test_media_table.c).
//
// Texture memory is bounded: once the textures exceed the budget, the least
// recently drawn ones that are not on screen this frame are released (their
// entry goes back to MEDIA_ENTRY_NONE and is reloaded from the disk cache if
// scrolled back to). Textures not drawn for a while are released too, so
// memory returns to its baseline after scrolling through a media-heavy feed.

#define MEDIA_TABLE_CAPACITY     512u
#define MEDIA_TABLE_BUDGET_BYTES ((size_t)96u * 1024u * 1024u)

typedef enum {
    MEDIA_ENTRY_NONE,      // Nothing requested yet (or texture evicted).
    MEDIA_ENTRY_LOADING,   // A worker is reading / verifying / decoding it.
    MEDIA_ENTRY_FETCHING,  // Downloading from the hub.
    MEDIA_ENTRY_READY,     // Cached locally (texture set for images/videos).
    MEDIA_ENTRY_FAILED,    // Unavailable or undecodable; `error` says why.
} MediaEntryState;

typedef struct {
    bool is_used;
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;
    AttachKind kind;
    MediaEntryState state;
    ErrCode error;
    void *texture;  // Owned through the table's free callback.
    uint32_t tex_width;
    uint32_t tex_height;
    size_t tex_bytes;
    uint64_t last_used_frame;
    uint64_t last_used_ms;
    uint64_t transfer_done;   // Download progress while FETCHING.
    uint64_t transfer_total;
    AttachmentCrypto e2ee;    // Part 9: encrypted DM blob fetch & decryption info.
} MediaEntry;

typedef void (*MediaTextureFreeFn)(void *texture, void *userdata);

typedef struct {
    MediaEntry *entries;  // MEDIA_TABLE_CAPACITY slots (heap).
    size_t texture_bytes;
    size_t budget_bytes;
    uint64_t frame;  // Advanced by media_table_begin_frame.
    MediaTextureFreeFn free_fn;
    void *free_userdata;
} MediaTable;

ErrCode media_table_init(MediaTable *table, size_t budget_bytes, MediaTextureFreeFn free_fn, void *userdata);
// Releases every texture.
void media_table_destroy(MediaTable *table);

MediaEntry *media_table_find(MediaTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]);
MediaEntry *media_table_find_by_cipher(MediaTable *table,
                                       const uint8_t cipher_sha256[ATTACH_SHA256_BYTES]);
const MediaEntry *media_table_find_const(const MediaTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]);
// Finds or creates the entry for an attachment. When the table is full the
// least recently used idle entry is recycled; NULL if every entry is busy.
MediaEntry *media_table_get(MediaTable *table, const Attachment *att);

void media_table_begin_frame(MediaTable *table);
// Marks an entry as on screen in the current frame (protects its texture).
void media_table_touch(MediaTable *table, MediaEntry *entry, uint64_t now_ms);
// Stores a decoded texture (taking ownership), then evicts down to budget.
void media_table_set_texture(MediaTable *table, MediaEntry *entry, void *texture, uint32_t width,
                             uint32_t height);
// Releases textures not drawn during the last idle_ms milliseconds.
void media_table_trim(MediaTable *table, uint64_t now_ms, uint64_t idle_ms);
size_t media_table_texture_count(const MediaTable *table);

#endif
