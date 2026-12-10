#ifndef CLACK_UI_BOOKMARKS_H
#define CLACK_UI_BOOKMARKS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/reminders.h"

// Pure, SDL-free Saved Items ("Later") table and personal sync binary codec
// (Part 14B). Packs both BookmarkTable and ReminderTable into a bounded
// payload that is sealed client-side before travelling via PACKET_BOOKMARK_SYNC.

#define BOOKMARKS_MAX_COUNT            64u
#define BOOKMARK_PREVIEW_BYTES         128u
#define PERSONAL_SYNC_MAX_PLAIN_BYTES  31900u

typedef enum {
    BOOKMARK_IN_PROGRESS = 0,
    BOOKMARK_COMPLETED   = 1,
    BOOKMARK_ARCHIVED    = 2,
} BookmarkStatus;

typedef struct {
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t author_id;
    int64_t saved_at_ms;
    BookmarkStatus status;
    char preview[BOOKMARK_PREVIEW_BYTES + 1];
} BookmarkItem;

typedef struct {
    BookmarkItem items[BOOKMARKS_MAX_COUNT];
    uint32_t count;
} BookmarkTable;

void bookmarks_clear(BookmarkTable *table);
bool bookmarks_upsert(BookmarkTable *table, const BookmarkItem *item);
bool bookmarks_set_status(BookmarkTable *table, uint64_t channel_id, uint64_t message_id,
                          BookmarkStatus status);
bool bookmarks_remove(BookmarkTable *table, uint64_t channel_id, uint64_t message_id);
BookmarkItem *bookmarks_find(BookmarkTable *table, uint64_t channel_id, uint64_t message_id);
const BookmarkItem *bookmarks_find_const(const BookmarkTable *table, uint64_t channel_id,
                                         uint64_t message_id);
bool bookmarks_contains(const BookmarkTable *table, uint64_t channel_id, uint64_t message_id);
uint32_t bookmarks_count_by_status(const BookmarkTable *table, BookmarkStatus status);

// Encodes both tables into a compact big-endian binary blob for client-side
// AEAD sealing (PACKET_BOOKMARK_SYNC).
ErrCode personal_sync_encode(const BookmarkTable *bm, const ReminderTable *rem,
                             uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode personal_sync_decode(ByteSlice plain, BookmarkTable *out_bm, ReminderTable *out_rem);

#endif
