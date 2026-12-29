#ifndef CLACK_UI_APP_CHANNELS_H
#define CLACK_UI_APP_CHANNELS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/arena.h"
#include "core/err.h"
#include "core/str.h"
#include "crypto/doc_keys.h"
#include "net/protocol.h"
#include "net/transport.h"
#include "ui/model/navigation/bookmarks_bar.h"
#include "ui/model/sync/canvas_crdt.h"
#include "ui/model/sync/list_table.h"
#include "ui/model/navigation/sidebar_sections.h"

typedef struct AppState AppState;

typedef enum {
    CHV_BROWSER,
    CHV_DETAILS,
    CHV_NEW_GROUP_DM,
    CHV_CONVERT,
    CHV_GUEST_INVITE,
    CHV_SECTIONS,
    CHV_BOOKMARK_ADD,
    CHV_DOCS,
    CHV_NEW_DOC,
    CHV_CANVAS,
    CHV_LIST,
    CHV_LIST_COLUMN,
    CHV_LIST_CELL,
    CHV_LIST_COMMENTS,
} ChannelView;

typedef enum {
    CH_ACT_BROWSE_OPEN = 1,
    CH_ACT_BROWSE_JOIN,
    CH_ACT_BROWSE_SORT,
    CH_ACT_DETAILS_OPEN,
    CH_ACT_SAVE_TOPIC,
    CH_ACT_SAVE_DESCRIPTION,
    CH_ACT_RENAME,
    CH_ACT_TOGGLE_PRIVATE,
    CH_ACT_ARCHIVE,
    CH_ACT_UNARCHIVE,
    CH_ACT_DELETE,
    CH_ACT_STAR_TOGGLE,
    CH_ACT_MOVE_TO_SECTION,
    CH_ACT_GROUP_DM_OPEN,
    CH_ACT_GROUP_DM_CREATE,
    CH_ACT_CONVERT_OPEN,
    CH_ACT_CONVERT_SUBMIT,
    CH_ACT_GUEST_OPEN,
    CH_ACT_GUEST_KIND,
    CH_ACT_GUEST_CHANNEL,
    CH_ACT_GUEST_CREATE,
    CH_ACT_SECTIONS_OPEN,
    CH_ACT_SECTION_CREATE,
    CH_ACT_SECTION_RENAME,
    CH_ACT_SECTION_DELETE,
    CH_ACT_SECTION_UP,
    CH_ACT_SECTION_DOWN,
    CH_ACT_GROUP_TOGGLE,
    CH_ACT_SORT_TOGGLE,
    CH_ACT_UNREADS_TOGGLE,
    CH_ACT_BOOKMARK_ADD_OPEN,
    CH_ACT_BOOKMARK_ADD,
    CH_ACT_BOOKMARK_OPEN,
    CH_ACT_BOOKMARK_REMOVE,
    CH_ACT_DOCS_OPEN,
    CH_ACT_NEW_CANVAS,
    CH_ACT_NEW_LIST,
    CH_ACT_NEW_DOC_CREATE,
    CH_ACT_DOC_OPEN,
    CH_ACT_CANVAS_SAVE,
    CH_ACT_CANVAS_TOGGLE,
    CH_ACT_DOCS_BACK,
    CH_ACT_LIST_ADD_ROW,
    CH_ACT_LIST_DELETE_ROW,
    CH_ACT_LIST_ADD_COLUMN_OPEN,
    CH_ACT_LIST_COLUMN_TYPE,
    CH_ACT_LIST_ADD_COLUMN,
    CH_ACT_LIST_SORT,
    CH_ACT_LIST_FILTER_COLUMN,
    CH_ACT_LIST_CELL,
    CH_ACT_LIST_CELL_SAVE,
    CH_ACT_LIST_COMMENTS,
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
#define APP_DOC_MAX         64u
#define APP_DOC_MAX_KEYS    32u
#define APP_DOC_MAX_SHARES  2048u
#define APP_DOC_MAX_PENDING 256u
#define APP_DOC_TITLE_BYTES 64u

typedef struct {
    uint64_t doc_id;
    ProtoDocKind kind;
    char title[APP_DOC_TITLE_BYTES + 1];
    CanvasDoc *canvas;
    ListTable *list;
} AppDoc;

typedef struct {
    uint64_t recipient_id;
    uint32_t key_id;
    bool is_confirmed;
} AppDocShare;

typedef struct {
    uint64_t seq;
    uint64_t doc_id;
    ProtoDocKind kind;
    uint32_t key_id;
    uint64_t author_id;
    int64_t sent_at_ms;
    uint8_t *ciphertext;
    size_t ciphertext_len;
} AppPendingOp;

typedef struct {
    uint64_t channel_id;
    uint64_t applied_seq;
    bool is_sync_in_flight;
    bool is_synced;
    bool has_restored_drafts;
    uint64_t replica;
    DocKey keys[APP_DOC_MAX_KEYS];
    uint32_t key_count;
    AppDocShare *shares;
    uint32_t share_count;
    AppDoc docs[APP_DOC_MAX];
    uint32_t doc_count;
    BookmarksBar bar;
    AppPendingOp pending[APP_DOC_MAX_PENDING];
    uint32_t pending_count;
    uint64_t next_nonce;
} AppDocState;

typedef struct {
    uint64_t channel_id;
    uint64_t doc_id;
    uint64_t author_id;
    uint64_t nonce;
    DocKey key;
    bool has_key;
    bool is_sent;
    int64_t sent_ms;
    uint8_t *op;
    size_t op_len;
} AppDocDraft;

typedef struct {
    AppDocDraft *items;
    size_t count;
    size_t cap;
    size_t bytes;
} AppDocOutbox;

typedef enum {
    BROWSE_SORT_ALPHA   = 0,
    BROWSE_SORT_MEMBERS = 1,
    BROWSE_SORT_NEWEST  = 2,
} BrowserSort;

typedef enum {
    SIDEBAR_DROP_NONE = 0,
    SIDEBAR_DROP_BEFORE_ROW,
    SIDEBAR_DROP_AFTER_ROW,
    SIDEBAR_DROP_INTO_GROUP,
} SidebarDropKind;

typedef struct {
    SidebarDropKind kind;
    uint64_t target_channel_id;
    SidebarGroupKind group_kind;
    uint32_t section_id;
} SidebarDropTarget;

typedef struct {
    bool is_armed;
    bool is_active;
    uint64_t channel_id;
    float start_x;
    float start_y;
    SidebarDropTarget drop;
} AppSidebarDrag;

typedef struct AppChannels {
    ChannelView view;
    char result[160];
    bool is_result_error;
    AppDirEntry *directory;
    uint32_t directory_count;
    bool is_directory_loading;
    BrowserSort browse_sort;
    CrdtId open_bookmark_folder;
    ProtoGuestKind guest_kind;
    uint64_t guest_channels[PROTO_MAX_GUEST_CHANNELS];
    uint32_t guest_channel_count;
    SidebarLayout layout;
    uint64_t layout_version;
    AppSidebarDrag drag;
    AppDocState docs;
    AppDocOutbox outbox;
    uint32_t open_doc;
    ProtoDocKind new_doc_kind;
    ListColumnType new_column_type;
    CrdtId sort_column;
    bool is_sort_descending;
    CrdtId filter_column;
    uint32_t edit_row;
    uint32_t edit_column;
    int64_t canvas_edited_ms;
    bool is_canvas_loaded;
    char *canvas_tail;
    size_t canvas_tail_len;
} AppChannels;

ErrCode app_channels_init(AppState *state);
void app_channels_shutdown(AppState *state);
void app_channels_on_net_event(AppState *state, NetEvent *evt);
void app_channels_on_disconnected(AppState *state);
void app_channels_on_channel(AppState *state, uint64_t channel_id);
void app_channels_on_member_change(AppState *state, uint64_t channel_id);
void app_channels_on_channel_switch(AppState *state);
void app_channels_on_action(AppState *state, ChannelAction action,
                            uint32_t param);
uint32_t app_channels_field_count(const AppState *state);
void app_channels_submit(AppState *state);
void app_channels_on_modal_close(AppState *state);
int64_t app_channels_next_deadline_ms(const AppState *state);
void app_channels_tick(AppState *state, int64_t now_ms);
bool app_is_guest(const AppState *state);
bool app_active_is_archived(const AppState *state);
void app_docs_open_channel(AppState *state, uint64_t channel_id);
void app_docs_reset(AppChannels *chan);
void app_docs_on_op(AppState *state, const NetEvent *evt);
void app_docs_on_sync_done(AppState *state, const NetEvent *evt);
void app_docs_fill_gaps(AppState *state);
ErrCode app_docs_create(AppState *state, ProtoDocKind kind, StrSlice title,
                        uint32_t *out_index);
ErrCode app_docs_send(AppState *state, uint64_t doc_id, ProtoDocKind kind,
                      ByteSlice plain);
ErrCode app_docs_send_draft(AppState *state, const AppDocDraft *draft);
void app_docs_restore_draft(AppState *state, const AppDocDraft *draft);
bool app_docs_confirmed_key(const AppState *state, DocKey *out_key);
void app_docs_on_disconnected(AppState *state);
ErrCode app_docs_canvas_commit(AppState *state);
void app_docs_canvas_unload(AppChannels *chan);
void app_docs_canvas_load_editor(AppState *state);
bool app_docs_canvas_is_saved(AppState *state);
ErrCode app_docs_canvas_toggle(AppState *state, uint32_t item);

bool app_doc_outbox_reserve(AppState *state);
ErrCode app_doc_outbox_add(AppState *state, uint64_t doc_id, ByteSlice op);
void app_doc_outbox_flush(AppState *state, uint64_t channel_id);
void app_doc_outbox_restore(AppState *state);
void app_doc_outbox_keep_key(AppState *state);
void app_doc_outbox_on_echo(AppState *state, const NetEvent *evt);
void app_doc_outbox_on_disconnected(AppState *state);
void app_doc_outbox_forget_channel(AppState *state, uint64_t channel_id);
void app_doc_outbox_tick(AppState *state, int64_t now_ms);
int64_t app_doc_outbox_next_deadline_ms(const AppState *state);
size_t app_doc_outbox_count(const AppState *state, uint64_t channel_id);
void app_doc_outbox_free(AppChannels *chan);

void app_sidebar_drag_begin(AppState *state, uint64_t channel_id, float x, float y);
void app_sidebar_drag_update(AppState *state, float x, float y, Arena *frame);
bool app_sidebar_drag_commit(AppState *state, Arena *frame);
void app_sidebar_drag_cancel(AppState *state);
bool app_sidebar_drag_is_armed(const AppState *state);
bool app_sidebar_drag_is_active(const AppState *state);

#endif
