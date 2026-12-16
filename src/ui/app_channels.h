#ifndef CLACK_UI_APP_CHANNELS_H
#define CLACK_UI_APP_CHANNELS_H

// Part 16 client state: the channel browser, channel details, group DMs,
// guest invites, the personal sidebar layout and the active channel's
// end-to-end encrypted documents (canvases, lists, the bookmarks bar).
//
// Owned by AppState (AppState.chan, heap) on the main thread. Only pure
// modules are included here, so components may read it.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "crypto/doc_keys.h"
#include "net/protocol.h"
#include "ui/bookmarks_bar.h"
#include "ui/canvas_crdt.h"
#include "ui/list_table.h"
#include "ui/sidebar_sections.h"

// What MODAL_CHANNELS shows.
typedef enum {
    CHV_BROWSER,        // Public channels: join or open.
    CHV_DETAILS,        // Topic, description, rename, visibility, archive, delete, section.
    CHV_NEW_GROUP_DM,   // Names of 2..8 people.
    CHV_CONVERT,        // Group DM -> private channel: its name.
    CHV_GUEST_INVITE,   // Kind and channels of a guest invite.
    CHV_SECTIONS,       // Manage sidebar sections and sort.
    CHV_BOOKMARK_ADD,   // Title and link for the bookmarks bar.
    CHV_DOCS,           // The channel's canvases and lists.
    CHV_NEW_DOC,        // Name a new canvas or list.
    CHV_CANVAS,         // The canvas editor.
    CHV_LIST,           // The list grid.
    CHV_LIST_COLUMN,    // Add a column (name + type).
    CHV_LIST_CELL,      // Edit one cell.
    CHV_LIST_COMMENTS,  // A row's comments.
} ChannelView;

// Buttons of the Part 16 views: one hit kind carries the action and its
// parameter (channel_action_index), as Part 15 does.
typedef enum {
    CH_ACT_BROWSE_OPEN = 1,
    CH_ACT_BROWSE_JOIN,        // param = directory index.
    CH_ACT_BROWSE_SORT,        // Part 20: param = BrowserSort (0=A-Z, 1=members, 2=newest).
    CH_ACT_DETAILS_OPEN,
    CH_ACT_SAVE_TOPIC,
    CH_ACT_SAVE_DESCRIPTION,
    CH_ACT_RENAME,
    CH_ACT_TOGGLE_PRIVATE,
    CH_ACT_ARCHIVE,
    CH_ACT_UNARCHIVE,
    CH_ACT_DELETE,             // Needs the typed name.
    CH_ACT_STAR_TOGGLE,
    CH_ACT_MOVE_TO_SECTION,    // param = section index + 1 (0: default group).
    CH_ACT_GROUP_DM_OPEN,
    CH_ACT_GROUP_DM_CREATE,
    CH_ACT_CONVERT_OPEN,
    CH_ACT_CONVERT_SUBMIT,
    CH_ACT_GUEST_OPEN,
    CH_ACT_GUEST_KIND,         // param = ProtoGuestKind.
    CH_ACT_GUEST_CHANNEL,      // param = Directory channel index: toggles it.
    CH_ACT_GUEST_CREATE,
    CH_ACT_SECTIONS_OPEN,
    CH_ACT_SECTION_CREATE,
    CH_ACT_SECTION_RENAME,     // param = section index.
    CH_ACT_SECTION_DELETE,     // param = section index.
    CH_ACT_SECTION_UP,         // param = section index.
    CH_ACT_SECTION_DOWN,       // param = section index.
    CH_ACT_GROUP_TOGGLE,       // param = sidebar group index: collapse / expand.
    CH_ACT_SORT_TOGGLE,
    CH_ACT_UNREADS_TOGGLE,
    CH_ACT_BOOKMARK_ADD_OPEN,
    CH_ACT_BOOKMARK_ADD,
    CH_ACT_BOOKMARK_OPEN,      // param = bar item index.
    CH_ACT_BOOKMARK_REMOVE,    // param = bar item index.
    CH_ACT_DOCS_OPEN,
    CH_ACT_NEW_CANVAS,
    CH_ACT_NEW_LIST,
    CH_ACT_NEW_DOC_CREATE,
    CH_ACT_DOC_OPEN,           // param = AppDocState.docs index.
    CH_ACT_CANVAS_SAVE,
    CH_ACT_DOCS_BACK,
    CH_ACT_LIST_ADD_ROW,
    CH_ACT_LIST_DELETE_ROW,    // param = row index (ListTable.rows).
    CH_ACT_LIST_ADD_COLUMN_OPEN,
    CH_ACT_LIST_COLUMN_TYPE,   // param = ListColumnType.
    CH_ACT_LIST_ADD_COLUMN,
    CH_ACT_LIST_SORT,          // param = column index: asc, desc, off.
    CH_ACT_LIST_FILTER_COLUMN, // param = column index + 1 (0: none).
    CH_ACT_LIST_CELL,          // param = row index * LIST_MAX_COLUMNS + column index.
    CH_ACT_LIST_CELL_SAVE,
    CH_ACT_LIST_COMMENTS,      // param = row index.
    CH_ACT_LIST_COMMENT_ADD,
} ChannelAction;

static inline uint32_t channel_action_index(ChannelAction action, uint32_t param) {
    return ((uint32_t)action << 16) | (param & 0xFFFFu);
}

typedef struct {
    uint64_t id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    char topic[PROTO_MAX_TOPIC_BYTES + 1];
    uint32_t member_count;
    bool is_member;
    bool is_archived;
} AppDirEntry;

#define APP_DIRECTORY_MAX   256u
#define APP_DOC_MAX         64u   // Matches the hub's per-channel cap.
#define APP_DOC_MAX_KEYS    32u
#define APP_DOC_MAX_SHARES  2048u
#define APP_DOC_MAX_PENDING 256u
#define APP_DOC_TITLE_BYTES 64u

typedef struct {
    uint64_t doc_id;
    ProtoDocKind kind;       // CANVAS or LIST.
    char title[APP_DOC_TITLE_BYTES + 1];
    CanvasDoc *canvas;       // CANVAS: owned.
    ListTable *list;         // LIST: owned.
} AppDoc;

typedef struct {
    uint64_t recipient_id;
    uint32_t key_id;
} AppDocShare;

// An op we could not apply yet (no key, or its document is waiting for an
// earlier op). Retried in log order whenever a key arrives.
typedef struct {
    uint64_t seq;
    uint64_t doc_id;
    ProtoDocKind kind;
    uint32_t key_id;
    uint64_t author_id;
    int64_t sent_at_ms;
    uint8_t *ciphertext;     // Owned.
    size_t ciphertext_len;
} AppPendingOp;

// The open channel's documents (only one channel's at a time).
typedef struct {
    uint64_t channel_id;     // 0 = none loaded.
    uint64_t applied_seq;    // Every op up to here was processed.
    bool is_sync_in_flight;
    bool is_synced;
    uint64_t replica;        // This session's CRDT replica id.
    DocKey keys[APP_DOC_MAX_KEYS];  // SECRET.
    uint32_t key_count;
    AppDocShare *shares;     // Heap: APP_DOC_MAX_SHARES.
    uint32_t share_count;
    AppDoc docs[APP_DOC_MAX];
    uint32_t doc_count;
    BookmarksBar bar;
    AppPendingOp pending[APP_DOC_MAX_PENDING];
    uint32_t pending_count;
    uint64_t next_nonce;
} AppDocState;

typedef enum {
    BROWSE_SORT_ALPHA   = 0,
    BROWSE_SORT_MEMBERS = 1,
    BROWSE_SORT_NEWEST  = 2,
} BrowserSort;

typedef struct AppChannels {
    ChannelView view;
    char result[160];            // A view's last outcome (shown in it).
    bool is_result_error;
    // Browser.
    AppDirEntry directory[APP_DIRECTORY_MAX];
    uint32_t directory_count;
    bool is_directory_loading;
    BrowserSort browse_sort;
    CrdtId open_bookmark_folder; // Part 20: active folder in bookmarks bar (zero = root).
    // Guest invite being prepared.
    ProtoGuestKind guest_kind;
    uint64_t guest_channels[PROTO_MAX_GUEST_CHANNELS];
    uint32_t guest_channel_count;
    // Personal sidebar layout (SIDEBAR_SYNC).
    SidebarLayout layout;
    uint64_t layout_version;
    // Documents of the active channel.
    AppDocState docs;
    uint32_t open_doc;           // docs.docs index while a doc view is open.
    ProtoDocKind new_doc_kind;   // CHV_NEW_DOC.
    ListColumnType new_column_type;
    CrdtId sort_column;
    bool is_sort_descending;
    CrdtId filter_column;
    uint32_t edit_row;           // ListTable.rows index (cell / comments).
    uint32_t edit_column;        // ListTable.columns index.
    int64_t canvas_edited_ms;    // Monotonic: last local keystroke (0 = clean).
} AppChannels;

#endif
