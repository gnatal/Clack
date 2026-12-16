#ifndef CLACK_UI_BOOKMARKS_BAR_H
#define CLACK_UI_BOOKMARKS_BAR_H

// Part 16 / Part 20 (v18): a channel's Bookmarks Bar: shared links, folders,
// and file/canvas targets under the channel header, kept as a last-writer-wins
// map of items (the channel's document 1, kind BOOKMARKS). Not to be confused
// with Part 14B's personal Saved Items.
//
// Op plaintext (inside a sealed DOC_OP), big-endian:
//   u8 version (1), u16 record count, then records:
//     ITEM (1):    CrdtId id, CrdtId ts, u8 is_deleted, text title, text url
//     ITEM_V2 (2): CrdtId id, CrdtId ts, u8 is_deleted, u8 kind, CrdtId folder_id,
//                  u64 target_id, text title, text url
//
// A link url must be http(s):// (opened in the browser) or clack:// (a
// permalink), with no spaces or control characters. Folders have an empty url;
// file targets carry clack://file/<sha256> or a non-empty SHA-256 hex digest;
// canvas targets carry a non-zero target_id (document id).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/crdt.h"

#define BAR_MAX_ITEMS        64u
#define BAR_MAX_TITLE_BYTES  80u
#define BAR_MAX_URL_BYTES    512u
#define BAR_MAX_OP_BYTES     1024u

typedef enum {
    BAR_KIND_LINK   = 0,
    BAR_KIND_FOLDER = 1,
    BAR_KIND_FILE   = 2,
    BAR_KIND_CANVAS = 3,
} BarItemKind;

typedef struct {
    CrdtId id;
    CrdtId ts;
    bool is_deleted;
    BarItemKind kind;
    CrdtId folder_id;   // Zero = top-level bar; non-zero = inside that folder.
    uint64_t target_id; // Canvas doc_id or message_id for FILE/CANVAS targets.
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
bool bar_target_is_valid(BarItemKind kind, StrSlice url, uint64_t target_id);
// ERR_MALFORMED_PACKET leaves the bar unchanged.
ErrCode bar_apply(BookmarksBar *bar, ByteSlice op);
// Adds (zero id), edits or deletes a URL link item (v1 compatible).
ErrCode bar_make_item(BookmarksBar *bar, uint64_t replica, CrdtId id, StrSlice title, StrSlice url, bool is_deleted,
                      uint8_t *out, size_t cap, size_t *out_len);
// Part 20: adds, edits or deletes a link, folder, file or canvas bookmark.
ErrCode bar_make_item_ex(BookmarksBar *bar, uint64_t replica, CrdtId id, BarItemKind kind, CrdtId folder_id,
                         uint64_t target_id, StrSlice title, StrSlice url, bool is_deleted, uint8_t *out, size_t cap,
                         size_t *out_len);
// Live items in order (top-level + folder children); returns count written.
size_t bar_visible(const BookmarksBar *bar, uint32_t *out_indexes, size_t cap);
// Live items whose folder_id matches folder_id (zero for top-level bar).
size_t bar_visible_in_folder(const BookmarksBar *bar, CrdtId folder_id, uint32_t *out_indexes, size_t cap);

#endif
