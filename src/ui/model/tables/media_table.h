#ifndef CLACK_UI_MEDIA_TABLE_H
#define CLACK_UI_MEDIA_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"

#define MEDIA_TABLE_CAPACITY     512u
#define MEDIA_TABLE_BUDGET_BYTES ((size_t)96u * 1024u * 1024u)

typedef enum {
    MEDIA_ENTRY_NONE,
    MEDIA_ENTRY_LOADING,
    MEDIA_ENTRY_FETCHING,
    MEDIA_ENTRY_READY,
    MEDIA_ENTRY_FAILED,
} MediaEntryState;

typedef struct {
    bool is_used;
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;
    AttachKind kind;
    MediaEntryState state;
    ErrCode error;
    void *texture;
    uint32_t tex_width;
    uint32_t tex_height;
    size_t tex_bytes;
    uint64_t last_used_frame;
    uint64_t last_used_ms;
    uint64_t transfer_done;
    uint64_t transfer_total;
    AttachmentCrypto e2ee;
} MediaEntry;

typedef void (*MediaTextureFreeFn)(void *texture, void *userdata);

typedef struct {
    MediaEntry *entries;
    size_t texture_bytes;
    size_t budget_bytes;
    uint64_t frame;
    MediaTextureFreeFn free_fn;
    void *free_userdata;
} MediaTable;

ErrCode media_table_init(MediaTable *table, size_t budget_bytes, MediaTextureFreeFn free_fn, void *userdata);
void media_table_destroy(MediaTable *table);

MediaEntry *media_table_find(MediaTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]);
MediaEntry *media_table_find_by_cipher(MediaTable *table,
                                       const uint8_t cipher_sha256[ATTACH_SHA256_BYTES]);
const MediaEntry *media_table_find_const(const MediaTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]);
MediaEntry *media_table_get(MediaTable *table, const Attachment *att);

void media_table_begin_frame(MediaTable *table);
void media_table_touch(MediaTable *table, MediaEntry *entry, uint64_t now_ms);
void media_table_set_texture(MediaTable *table, MediaEntry *entry, void *texture, uint32_t width,
                             uint32_t height);
void media_table_trim(MediaTable *table, uint64_t now_ms, uint64_t idle_ms);
size_t media_table_texture_count(const MediaTable *table);

#endif
