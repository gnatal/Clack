# `src/ui/model/navigation/` Notes

Getting around: sidebar sections, bookmarks bar, quick switcher, links and pop-out windows.

## `bookmarks_bar.c`
- **File overview:** Part 16: the channel Bookmarks Bar LWW map (see bookmarks_bar.h).
- `return false;` — Folders are one level deep (no cycles).
- `bool is_target_ok = rec->is_deleted || bar_target_is_valid(rec->kind, rec->url, rec->target_id);` — A deleted item keeps no link; a live one needs a valid target.

## `bookmarks_bar.h`
- **File overview:** Part 16 / Part 20 (v18): a channel's Bookmarks Bar: shared links, folders, and file/canvas targets under the channel header, kept as a last-writer-wins map of items (the channel's document 1, kind BOOKMARKS). Not to be confused with Part 14B's personal Saved Items.
- `#include <stdbool.h>` — Op plaintext (inside a sealed DOC_OP), big-endian: u8 version (1), u16 record count, then records: ITEM (1): CrdtId id, CrdtId ts, u8 is_deleted, text title, text url ITEM_V2 (2): CrdtId id, CrdtId ts, u8 is_deleted, u8 kind, CrdtId folder_id, u64 target_id, text title, text url
- `#include <stdbool.h>` — A link url must be http(s):// (opened in the browser) or clack:// (a permalink), with no spaces or control characters. Folders have an empty url; file targets carry clack://file/<sha256> or a non-empty SHA-256 hex digest; canvas targets carry a non-zero target_id (document id).
- `CrdtId folder_id;` — Zero = top-level bar; non-zero = inside that folder.
- `uint64_t target_id;` — Canvas doc_id or message_id for FILE/CANVAS targets.
- `BarItem items[BAR_MAX_ITEMS];` — First-write order.
- `ErrCode bar_apply(BookmarksBar *bar, ByteSlice op);` — ERR_MALFORMED_PACKET leaves the bar unchanged.
- `ErrCode bar_make_item(BookmarksBar *bar, uint64_t replica, CrdtId id, StrSlice title, StrSlic...` — Adds (zero id), edits or deletes a URL link item (v1 compatible).
- `ErrCode bar_make_item_ex(BookmarksBar *bar, uint64_t replica, CrdtId id, BarItemKind kind, Cr...` — Part 20: adds, edits or deletes a link, folder, file or canvas bookmark.
- `size_t bar_visible(const BookmarksBar *bar, uint32_t *out_indexes, size_t cap);` — Live items in order (top-level + folder children); returns count written.
- `size_t bar_visible_in_folder(const BookmarksBar *bar, CrdtId folder_id, uint32_t *out_indexes...` — Live items whose folder_id matches folder_id (zero for top-level bar).

## `permalink.c`
- `static bool permalink_take_id(StrSlice text, size_t *pos, uint64_t *out) {` — Parses one decimal id from text[*pos] up to the next '/' or the end.
- `return false;` — Would not fit the hub's signed 64-bit ids.
- `return false;` — Empty, zero, or a leading zero (one spelling per id).
- `if (!ok || pos != uri.len) {` — Nothing may follow the message id: no '/', '?', '#', or anything else.
- `static size_t permalink_put_id(char *out, uint64_t id) {` — Appends the decimal digits of a non-zero id (at most 19).

## `permalink.h`
- `#define PERMALINK_SCHEME          "clack:` — clack:// message permalinks (Part 14A). Pure and SDL-free.
- `#define PERMALINK_SCHEME          "clack:` — clack://<hub_fingerprint>/<channel_id>/<message_id>
- `#define PERMALINK_SCHEME          "clack:` — <hub_fingerprint> is the hub identity fingerprint as 32 lowercase hex digits (the "ab12 cd34 ..." display form without spaces). The ids are decimal, non-zero, without leading zeros or a sign, and fit in an int64.
- `#define PERMALINK_SCHEME          "clack:` — Security: a URI arrives from the command line, a drag-and-drop or the OS URL handler, so it is hostile input. The parser accepts exactly the shape above: no query, fragment, user info, port, percent-encoding, whitespace, extra path segments or trailing slash, and nothing past PERMALINK_MAX_URI_BYTES. A parsed link only names a hub; callers must still match it against a workspace that is already configured locally and must never connect to a new hub or send anything because of it.
- `#define PERMALINK_MAX_ID_DIGITS   19u` — INT64_MAX has 19 digits.
- `#define PERMALINK_MAX_URI_BYTES   80u` — "clack://" + 32 + "/" + 19 + "/" + 19 = 80.
- `char hub_fp_hex[PERMALINK_FP_HEX_CHARS + 1];` — Lowercase, NUL-terminated.
- `ErrCode permalink_parse(StrSlice uri, Permalink *out);` — ERR_OK and *out filled, or ERR_MALFORMED_PACKET for anything else (ERR_INVALID_ARG for NULL pointers). *out is untouched on failure.
- `bool permalink_normalize_fingerprint(StrSlice display, char out_hex[PERMALINK_FP_HEX_CHARS +...` — Turns a display fingerprint ("ab12 cd34 ...", spaces optional) into the 32-digit lowercase form. False unless it holds exactly 32 hex digits.
- `bool permalink_matches_hub(const Permalink *link, StrSlice display);` — True when `display` (a pinned hub fingerprint) is the hub `link` names.
- `ErrCode permalink_format(StrSlice hub_fingerprint, uint64_t channel_id, uint64_t message_id,...` — Writes the URI and its length (without NUL). ERR_BUFFER_TOO_SMALL when `cap` cannot hold it plus a NUL; ERR_INVALID_ARG for a bad fingerprint or zero / oversized ids.
- `bool permalink_has_scheme(StrSlice text);` — True when the text looks like it was meant as a permalink (starts with the scheme, any case), so callers can tell "not a link" from "a bad link".

## `popout.h`
- `#define POPOUT_MAX_WINDOWS 4u` — Part 18: Multi-Window / Pop-Out Conversations. Pure state registry (SDL-free, in clack_ui_logic) tracking up to POPOUT_MAX_WINDOWS detached channels, DMs, or threads sharing the main thread's event loop and AppState.
- `uint32_t sdl_window_id;` — Bound by main.c when the SDL3 window exists.
- `uint64_t thread_parent_id;` — 0 = channel/DM feed; >0 = detached thread.
- `ErrCode popout_registry_open(PopoutRegistry *reg, uint64_t channel_id, uint64_t thread_parent...` — Opens (or focuses if already open) a pop-out for (channel_id, thread_parent_id). Returns ERR_LIMIT_REACHED if all POPOUT_MAX_WINDOWS slots are in use.
- `uint32_t popout_registry_sync_channel(PopoutRegistry *reg, uint64_t channel_id, uint64_t late...` — Marks every open pop-out viewing `channel_id` as needing redraw and records the latest message id for multi-window state synchronization.

## `quick_switcher.c`
- `int32_t penalty = (int32_t)((candidate.len - query.len) > 40u ? 40u : (candidate.len - query....` — Gentle preference for shorter candidate names on tie.
- `if (query.len > 0 && query.ptr[0] == '>') {` — Strip leading '>' and whitespace when matching against command label.
- `StrSlice name = str_from_cstr(c->label + 1);` — Match against label without leading '>' so ">theme" and "theme" both score cleanly.
- `h->count = h->cursor + 1u;` — Drop forward entries beyond current cursor.

## `quick_switcher.h`
- `#define QS_MAX_ITEMS      32u` — Part 18: VS Code Command Palette-style Quick Switcher (Cmd/Ctrl+K) and Back/Forward navigation history (Cmd/Ctrl+[ and ], mouse X1/X2). Pure SDL-free logic in clack_ui_logic so it can be unit-tested headlessly.
- `uint64_t target_id;` — channel_id, user_id, or message_id
- `uint64_t aux_id;` — channel_id for threads/files
- `QsCommandId command_id;` — QS_ITEM_COMMAND only
- `int32_t qs_fuzzy_score(StrSlice query, StrSlice candidate);` — Fuzzy subsequence scorer (case-insensitive). Returns >= 0 on match (higher is better), or -1 if `query` is not a subsequence of `candidate`. Empty `query` returns 0.
- `void qs_results_insert(QsResults *results, const QsItem *item);` — Inserts `item` into `results` keeping the top QS_MAX_ITEMS sorted by descending score (stable on tie).
- `void qs_add_builtin_commands(QsResults *results, StrSlice query, bool command_mode);` — Populates built-in '>' commands matching `query` (pass text after '>' in command mode, or full query in general mode).
- `typedef struct {` — --- Back / Forward navigation history ------------------------------------
- `uint64_t thread_parent_id;` — 0 = main channel feed.
- `uint32_t count;` — Total valid entries [0..count-1].
- `uint32_t cursor;` — Current position (valid when count > 0).

## `sidebar_sections.c`
- **File overview:** Part 16: the personal sidebar layout (see sidebar_sections.h).
- `ErrCode sidebar_section_create(SidebarLayout *layout, StrSlice name, uint32_t *out_id) {` — Sections
- `return ERR_OK;` — Already at the edge.
- `static int32_t sidebar_assignment_index(const SidebarLayout *layout, uint64_t channel_id) {` — Assignments and stars
- `static uint32_t sidebar_custom_rank(const SidebarLayout *layout, uint64_t channel_id) {` — Used both during custom sorting and to reject duplicate channel ids when decoding hostile `SIDEBAR_SYNC` blobs.
- `static ErrCode sidebar_channel_reorder_impl(SidebarLayout *layout, uint64_t dragged_id, uint64_t target_id, bool insert_after) {` — Checks `custom_order` capacity and completes group/star assignment before mutating `custom_order`, so any failure returns cleanly without partial state.
- `static uint8_t sidebar_flags(const SidebarLayout *layout) {` — Codec
- `static SidebarLayout scratch;` — UI thread only; large enough to keep off the stack.
- `static char sidebar_lower(char c) {` — View
- `static bool sidebar_after(const SidebarLayout *layout, const SidebarChannelInfo *a, const Sid...` — Whether infos[a] sorts after infos[b].
- `view->row_count = group.first;` — Dropped: give its rows back.

## `sidebar_sections.h`
- **File overview:** Part 16: the personal sidebar layout: custom sections, starred channels, the "unreads only" filter and the sort order. It belongs to one account (all its devices) and travels as a sealed blob in SIDEBAR_SYNC, last writer wins by version (like Part 14B's Saved Items).
- `#include <stdbool.h>` — The layout only names channel ids; the view is built each frame from the directory's channels, so a channel we left simply stops showing.
- `#include <stdbool.h>` — Blob (plaintext before sealing), big-endian: u8 version (1), u8 flags (bit0 unreads only, bit1..3 collapsed: starred / channels / direct messages), u8 sort, u8 section count, sections: u64 id (fits u32), u8 collapsed, text name; u16 assignment count, assignments: u64 channel id, u64 section id; u8 starred count, u64 channel ids.
- `#include <stdbool.h>` — Pure and SDL-free.
- `#define SIDEBAR_MAX_GROUPS        (SIDEBAR_MAX_SECTIONS + 3u)` — Starred + the custom sections + Channels + Direct messages.
- `SIDEBAR_SORT_CUSTOM = 2,` — Part 20: drag-and-drop channel order.
- `uint32_t id;` — Non-zero.
- `SidebarSection sections[SIDEBAR_MAX_SECTIONS];` — Display order.
- `ErrCode sidebar_section_delete(SidebarLayout *layout, uint32_t section_id);` — Its channels go back to their default group.
- `ErrCode sidebar_section_move(SidebarLayout *layout, uint32_t section_id, int delta);` — delta -1: up, +1: down.
- `ErrCode sidebar_assign(SidebarLayout *layout, uint64_t channel_id, uint32_t section_id);` — section_id 0: back to the default group.
- `void sidebar_forget_channel(SidebarLayout *layout, uint64_t channel_id);` — Forgets everything about a channel that is gone (left or deleted).
- `ErrCode sidebar_channel_reorder(SidebarLayout *layout, uint64_t dragged_id, uint64_t target_id);` — Part 20: drag-and-drop reorder: places `dragged_id` immediately before `target_id` in `custom_order` and moves it into `target_id`'s group (starring when `target_id` is starred, otherwise matching its section and unstarring). Validates capacity before mutating so `ERR_LIMIT_REACHED` leaves `layout` untouched.
- `ErrCode sidebar_channel_reorder_after(SidebarLayout *layout, uint64_t dragged_id, uint64_t target_id);` — Same as `sidebar_channel_reorder`, placing `dragged_id` immediately after `target_id` (used when dropping onto the bottom half of the last row in a group).
- `bool sidebar_group_accepts_channel(SidebarGroupKind kind, bool is_direct);` — Starred and custom sections hold both channels and DMs; `SIDEBAR_GROUP_CHANNELS` accepts only channels and `SIDEBAR_GROUP_DIRECT` accepts only DMs/group DMs.
- `ErrCode sidebar_channel_move_to_group(SidebarLayout *layout, uint64_t channel_id, SidebarGroupKind kind, uint32_t section_id);` — Moves a channel onto a group header (such as an empty or collapsed custom section, Starred, or back to its default group) without switching the active sort mode.
- `void sidebar_seed_custom_order(SidebarLayout *layout, const SidebarChannelInfo *infos, size_t count);` — Snapshots the current full view order (with `is_unreads_only` ignored so hidden channels stay ordered) into `custom_order` before a drag reorder, preventing uninvolved channels from jumping when entering or updating `SIDEBAR_SORT_CUSTOM`.
- `ErrCode sidebar_decode(ByteSlice blob, SidebarLayout *out_layout);` — Validates everything (names, unique non-zero ids, counts); on error out_layout is untouched.
- `typedef struct {` — --- The view: built per frame from the channels we are in ---
- `StrSlice label;` — What the row shows (and alphabetical sort uses).
- `bool is_direct;` — A DM or group DM.
- `bool is_active;` — The open channel: always shown.
- `uint32_t section_id;` — SECTION only.
- `const char *title;` — Borrowed from the layout (SECTION) or static.
- `uint32_t first;` — Rows rows[first .. first + count) of the view.
- `uint32_t rows[SIDEBAR_MAX_ASSIGNMENTS];` — Indexes into the infos array.
- `void sidebar_build_view(const SidebarLayout *layout, const SidebarChannelInfo *infos, size_t...` — Starred first, then custom sections in order, then Channels and Direct messages. A starred channel shows only under Starred. Empty custom sections still show (so they can receive channels); empty default groups do not. With is_unreads_only, rows without unreads hide (the active channel never does).
