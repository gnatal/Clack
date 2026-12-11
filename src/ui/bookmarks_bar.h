#ifndef CLACK_UI_BOOKMARKS_BAR_H
#define CLACK_UI_BOOKMARKS_BAR_H

// Part 16: a channel's Bookmarks Bar: a few shared links under the channel
// header, kept as a last-writer-wins map of items (the channel's document 1,
// kind BOOKMARKS). Not to be confused with Part 14B's personal Saved Items.
//
// Op plaintext (inside a sealed DOC_OP), big-endian:
//   u8 version (1), u16 record count, then records:
//     ITEM (1): CrdtId id, CrdtId ts, u8 is_deleted, text title, text url
//
// A url must be http(s):// (opened in the browser) or clack:// (a
// permalink), with no spaces or control characters.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/crdt.h"

#define BAR_MAX_ITEMS        32u
#define BAR_MAX_TITLE_BYTES  80u
#define BAR_MAX_URL_BYTES    512u
#define BAR_MAX_OP_BYTES     1024u

typedef struct {
    CrdtId id;
    CrdtId ts;
    bool is_deleted;
    char title[BAR_MAX_TITLE_BYTES + 1];
    char url[BAR_MAX_URL_BYTES + 1];
} BarItem;

typedef struct {
    BarItem items[BAR_MAX_ITEMS];  // First-write order.
    uint32_t count;
    uint64_t clock;
} BookmarksBar;

void bar_init(BookmarksBar *bar);
bool bar_url_is_valid(StrSlice url);
// ERR_MALFORMED_PACKET leaves the bar unchanged.
ErrCode bar_apply(BookmarksBar *bar, ByteSlice op);
// Adds (zero id), edits or deletes an item: encodes one op (apply it after).
ErrCode bar_make_item(BookmarksBar *bar, uint64_t replica, CrdtId id, StrSlice title, StrSlice url, bool is_deleted,
                      uint8_t *out, size_t cap, size_t *out_len);
// Live items in order; returns how many indexes were written.
size_t bar_visible(const BookmarksBar *bar, uint32_t *out_indexes, size_t cap);

#endif
