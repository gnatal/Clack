#ifndef CLACK_UI_BOOKMARKS_BAR_H
#define CLACK_UI_BOOKMARKS_BAR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/model/sync/crdt.h"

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
    CrdtId folder_id;
    uint64_t target_id;
    char title[BAR_MAX_TITLE_BYTES + 1];
    char url[BAR_MAX_URL_BYTES + 1];
} BarItem;

typedef struct {
    BarItem items[BAR_MAX_ITEMS];
    uint32_t count;
    uint64_t clock;
} BookmarksBar;

void bar_init(BookmarksBar *bar);
bool bar_url_is_valid(StrSlice url);
bool bar_target_is_valid(BarItemKind kind, StrSlice url, uint64_t target_id);
ErrCode bar_apply(BookmarksBar *bar, ByteSlice op);
ErrCode bar_make_item(BookmarksBar *bar, uint64_t replica, CrdtId id, StrSlice title, StrSlice url, bool is_deleted,
                      uint8_t *out, size_t cap, size_t *out_len);
ErrCode bar_make_item_ex(BookmarksBar *bar, uint64_t replica, CrdtId id, BarItemKind kind, CrdtId folder_id,
                         uint64_t target_id, StrSlice title, StrSlice url, bool is_deleted, uint8_t *out, size_t cap,
                         size_t *out_len);
size_t bar_visible(const BookmarksBar *bar, uint32_t *out_indexes, size_t cap);
size_t bar_visible_in_folder(const BookmarksBar *bar, CrdtId folder_id, uint32_t *out_indexes, size_t cap);

#endif
