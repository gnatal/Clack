# `src/ui/components/chat/` Notes

Message feed, composer, emoji picker and threads.

## `chat_feed.c`
- **File overview:** Virtualized message feed.
- **File overview:** Only rows overlapping the viewport (plus an overscan band) become Clay elements; two fixed-height spacers stand in for the rest, so a frame costs the same with 20 or 1000 loaded messages. Row heights come from the last time a row was laid out (ChatMessage.height) or, before that, an estimate. After each frame, ui_feed_layout_info() reports the real heights, which app_feed_after_layout() caches, re-laying out with an anchor when they differ so the content does not jump.
- `#define GROUP_WINDOW_MS (5 * 60 * 1000)` — Messages from the same author closer together than this share one header.
- `#define FEED_DEFAULT_WIDTH    600.0f` — Used before the first layout reports the real feed size.
- `#define FEED_EST_CHAR_WIDTH 7.6f` — Estimate inputs (points), tuned for FONT_SIZE_BODY.
- `#define FEED_SEEN_MAX_NAMES 4u` — Part 14A: per-frame markers computed once in chat_feed_rows.
- `Clay_ElementId chat_feed_id(void) {` — Geometry
- `float chat_feed_width(void) {` — Width of the feed in the previous layout (rows are measured at it).
- `float chat_feed_text_width(float feed_width) {` — Width message bodies wrap at (the row's content width).
- `float *chat_feed_heights(const MessageWindow *window, float width, Arena *frame) {` — Heights of every loaded row at `width`: measured where known, else estimated.
- `static void chat_feed_seen_by(const AppState *state, FeedMarks *marks, Arena *frame) {` — "Seen by Alice, Bob" under our newest message, when read receipts are on.
- `marks.show_jump_pill = window->has_older && state->prod.divider_read_id + 1u < mw_first_id(wi...` — Unread messages exist above the loaded slice.
- `static void chat_feed_rows(const AppState *state, Arena *frame) {` — Lays out only the visible band of rows between two spacers.
- `CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {` — A still outer box: the jump pill floats over it, not over the scrolled content.
- `void chat_feed_forget_layout(void) {` — Scrolling (view.h)
- `height += FEED_CHIP_H + FEED_ROW_GAP;` — Usually one line of chips.

## `chat_feed.h`
- `#define CHAT_FEED_ROW_ID "MsgRow"` — CLAY_IDI(.., window index)
- `#define CHAT_FEED_MEDIA_PLAY_ID  "MediaPlay"` — Attachment controls, CLAY_IDI(.., window index) too.
- `#define CHAT_FEED_MEDIA_BOX_ID   "MediaBox"` — Picture area; plays videos.
- `#define CHAT_FEED_MEDIA_EXPAND_ID "MediaExpand"` — Open the full-window viewer.
- `#define CHAT_FEED_REACTION_ID     "Reaction"` — Reaction chips: CLAY_IDI(.., row * UI_HIT_REACTION_STRIDE + slot).
- `#define CHAT_FEED_ADD_REACTION_ID "AddReaction"` — CLAY_IDI(.., row), on hover.
- `#define CHAT_FEED_REPLY_ID        "MsgReply"` — CLAY_IDI(.., row), on hover.
- `#define CHAT_FEED_EDIT_ID         "MsgEdit"` — CLAY_IDI(.., row), on hover (own messages).
- `#define CHAT_FEED_DELETE_ID       "MsgDelete"` — CLAY_IDI(.., row), on hover (own messages).
- `#define CHAT_FEED_THREAD_BAR_ID   "MsgThreadBar"` — CLAY_IDI(.., row): "N replies • View thread".
- `#define CHAT_FEED_BODY_ID         "MsgBody"` — CLAY_IDI(.., row): selectable text.
- `#define CHAT_FEED_PIN_ID               "MsgPin"` — Part 14A hover actions, CLAY_IDI(.., row).
- `#define CHAT_FEED_JUMP_UNREAD_ID       "FeedJumpUnread"` — Floating "Jump to first unread" pill.
- `#define CHAT_FEED_SAVE_LATER_ID        "MsgSaveLater"` — Part 14B message actions, snippet card, translation card.
- `#define CHAT_FEED_REPORT_ID            "MsgReport"` — Part 21: report to the admins.
- `void chat_feed_layout(const AppState *state, Arena *frame);` — Virtualized, scrollable message list for the loaded MessageWindow. Consecutive messages from the same author within a few minutes share one name/time header. Also implements the ui_feed_* functions of view.h.
- `void chat_feed_forget_layout(void);` — For frames that do not lay the feed out (the sign-in screen): forgets the previous frame's rows so nothing reads their stale heights.

## `chat_feed_actions.c`
- **File overview:** Reaction chips, the hover toolbar and its overflow menu, and the small button and text styles the feed files share.
- `Clay_TextElementConfig *chat_feed_small_text(Clay_Color color) {` — Attachments
- `bool hovered = Clay_PointerOver(id);` — Tested against the element's own id so hover only highlights this control, never its parent or siblings.
- `static float chat_feed_chip_width(StrSlice count_text) {` — Reactions
- `float count_w = 8.0f * (float)count_text.len;` — Digits of the small font, generously.
- `void chat_feed_reactions(const AppState *state, const ChatMessage *msg, uint32_t index...` — Chips wrap onto as many lines as the row needs (Clay rows never wrap).
- `static void chat_feed_icon_btn(Clay_ElementId id, UiIconKind kind, Arena *frame) {` — A square hover-bar button holding an icon (Slack-style quick action).
- `static void chat_feed_menu_item(Clay_ElementId id, const char *label, bool is_danger) {` — A full-width row of the overflow dropdown: left-aligned label, hover tint using `Clay_PointerOver(id)` so only the hovered row lights up.
- `static void chat_feed_more_menu(uint32_t index, bool is_own, bool is_pinned, bool is_saved) {` — Everything that is not one of the four quick actions lives here.
- `chat_feed_menu_item(CLAY_IDI(CHAT_FEED_REPORT_ID, index), "Report message", true);` — Part 21.
- `static void chat_feed_hover_actions(uint32_t index, bool is_own, bool allow_reply, bool is_pi...` — Shown straddling the row's top edge at the right while hovered (`FEED_TOOLBAR_LIFT`), so it never covers the row's own top-right corner, where a leading code block puts its copy icon. It captures the pointer, so what lies under it (the previous row) is not hovered or clicked, and the row counts as hovered while the pointer is on its toolbar (`CHAT_FEED_TOOLBAR_ID`).
- `static float chat_feed_toolbar_offset_y(uint32_t index) {` — Falls back to sitting inside the row (`FEED_TOOLBAR_INSET`) when lifting it would push it above the top of the feed, where the scroll container would clip it. Floats so row height never changes on hover. Four icon quick actions (React, Thread, Forward, vertical dots); the rest open in a dropdown under the bar.
- `CLAY({` — Header bar
- `CLAY({` — Body

## `chat_feed_cards.c`
- `bool chat_feed_app_card(const AppState *state, const ChatMessage *msg, uint32_t index, float width, Arena *frame) {` — Draws a bot's card. False when the author is not a known bot; the row then shows the plain text.
- `static void chat_feed_card_actions(` — Does not put `.clip` on the outer button row: Clay stores one clip parent per element, so an outer row clip would replace `ChatFeed` as each button's clip parent and let off-screen overscan buttons steal clicks from `InputBar`. Each `chat_feed_card_control` clips its own label horizontally instead.
- `static void chat_feed_card_options(` — Opens inside the card instead of floating, so it scrolls with the feed and its height is measured like any row.
- **File overview:** Cards under a message body: snippet, translation, link preview, thread bar.
- `bool hovered = Clay_PointerOver(id);` — Tested against the element's own id so hover only highlights this control, never its parent or siblings.
- `StrSlice title = ui_frame_format(frame, "%s", name);` — Copied into the frame arena: `meta` is on the caller's stack, and Clay reads the text only when the frame is rendered.

## `chat_feed_hit.c`
- **File overview:** Scrolling, scroll anchors and hit testing of the feed (the ui_feed_* functions of view.h). Reads what the last frame drew through chat_feed_last_layout().
- `#define FEED_BOTTOM_SLACK 24.0f` — Keeps auto-scroll on when the user is within this distance of the bottom.
- `return -data.scrollPosition->y >= chat_feed_max_scroll(&data) - FEED_BOTTOM_SLACK;` — Clay scroll positions are negative offsets (content moves up).
- `static Clay_BoundingBox chat_feed_row_box(const char *id, size_t row, bool *out_found) {` — Text selection hit testing (view.h)
- `return hit;` — Header or above the text: the start.
- `hit.offset = (uint32_t)msg_body.len;` — Below it (attachments, reactions): the end.
- `static bool chat_feed_contains(float x, float y) {` — Also requires `Clay_PointerOver(chat_feed_id())` so floating popups over the feed (`CommandPopup`, `SendLaterPopover`, `MentionPopup`, `Autocomplete`) block click-through text selection and link clicks.
- `static size_t chat_feed_row_at(const FeedLastLayout *last, float y) {` — The laid-out row under y, clamped to the first/last row drawn.

## `chat_feed_internal.h`
- **File overview:** Declarations shared only by the chat_feed*.c files.
- `#define FEED_CHIP_H   26.0f` — Reaction chips (points).
- `const float *heights;` — Frame arena; valid until the frame is reset.
- `size_t divider;` — Row the "New messages" divider sits above (UNREAD_NO_DIVIDER: none).
- `size_t seen_row;` — Row that shows "Seen by" (SIZE_MAX: none).
- `bool show_jump_pill;` — The first unread row is above the viewport.

## `chat_feed_media.c`
- **File overview:** Attachments in a message row.
- `#define ATT_MAX_W      ((float)APP_MEDIA_BOX_MAX_POINTS)` — Attachments (points). Boxes are sized from the sender's width/height hints so a row keeps its height while the picture loads.
- `#define ATT_MAX_W      ((float)APP_MEDIA_BOX_MAX_POINTS)` — Media is decoded for this.
- `typedef struct {` — What the most recent layout drew: read back by ui_feed_layout_info().
- `bool has_box;` — Images and videos: a picture area.
- `bool has_title;` — Audio: a name line above the controls.
- `static StrSlice chat_feed_att_status(const MediaEntry *entry, Arena *frame) {` — What to show while a picture is not displayable; empty when READY.
- `media_controls_play_disc(52.0f, is_hovered, frame);` — Click anywhere on it plays.
- `static void chat_feed_att_player(const AppState *state, const ChatMessage *msg, uint32_t inde...` — Play/pause, a progress bar that seeks when clicked, and the time.
- `static void chat_feed_att_file_info(const Attachment *att, Arena *frame) {` — Name and size of a picture or plain file.

## `chat_feed_row.c`
- **File overview:** One message row: header, body, and the order its cards and controls appear in.
- `#define FEED_AVATAR_SIZE    24.0f` — Next to the author name (Part 5).
- `static StrSlice chat_feed_format_time(Arena *frame, int64_t sent_at_ms) {` — Rows
- `time_t secs = (time_t)(sent_at_ms / 1000);` — sent_at comes from the hub and is untrusted: any value must be safe.
- `static void chat_feed_header(const AppState *state, const ChatMessage *msg, Arena *frame) {` — Avatar, display name (or @name), the @name when they differ, and the time. Looked up at draw time, so a renamed user's past messages update too.
- `static void chat_feed_unread_divider(void) {` — Message rows
- `static void chat_feed_unread_divider(void) {` — The red "New messages" line above the first unread message.
- `CLAY({` — No background unless hovered: every rectangle splits the emoji batch (render.c), and the feed background is already THEME_BG.

## `emoji_picker.c`
- `static uint32_t emoji_picker_first_of(EmojiCategory category) {` — The first emoji of each category is its tab icon.
- `static void emoji_picker_grid_rows(const AppState *state, bool is_custom, const uint32_t *ind...` — Lays out `count` cells (from `indices`) in rows of PICKER_COLUMNS.
- `CLAY({` — Opens above the active composer's right side.

## `emoji_picker.h`
- `#define EMOJI_PICKER_ID         "EmojiPicker"` — Emoji picker popup (Part 4): category tabs, a scrolling grid of emoji, and a "Custom" tab with the hub's emotes and an "Add emote" button. Inserts into the composer, or reacts to a message when opened from one.
- `#define EMOJI_PICKER_TAB_ID     "PickerTab"` — CLAY_IDI(.., category)
- `#define EMOJI_PICKER_ITEM_ID    "PickerItem"` — CLAY_IDI(.., UI_PICK_ITEM_* encoding)
- `void emoji_picker_layout(const AppState *state, Arena *frame);` — Must be declared inside the full-window root element (it floats).

## `input_bar.c`
- `static void input_bar_commands(const AppState *state, Arena *frame) {` — Always says who can read a command, because the rest of the composer is end-to-end encrypted.
- `#define INPUT_BAR_BULLET       "\xE2\x80\xA2"` — Masked fields (passwords): one bullet per code point
- `#define INPUT_BAR_BULLET       "\xE2\x80\xA2"` — U+2022
- `static size_t input_bar_code_points(StrSlice text, size_t offset) {` — Code points of `text` that start before byte `offset`.
- `static size_t input_bar_byte_offset(StrSlice text, size_t index) {` — Byte offset in `text` of code point number `index` (len when past the end).
- `static StrSlice input_bar_mask(StrSlice text, Arena *frame) {` — Bullets standing in for `text`; its secret bytes are never laid out.
- `size_t count = input_bar_code_points(text, text.len);` — <= INPUT_EDIT_MAX_BYTES.
- `typedef struct {` — What a field shows and where its caret and selection are, in shown bytes.
- `static Clay_Color input_bar_with_alpha(Clay_Color c, float alpha) {` — Fields
- `const RichLayout *layout = rich_view_layout(state, shown.text, RICH_NO_WRAP, false, frame);` — Laid out as rich text so emoji show in color while typing; what was typed (":name:" / Markdown syntax included) is shown verbatim.
- `static void input_bar_stage_error(const AppAttachmentTray *tray, bool in_thread, Arena *frame)` — Red-bordered notice above the main or thread composer (via `input_bar_transfers_for`) explaining why a staged file or upload failed, with `(%u more)` when multiple files failed and a bare `UI_ICON_CLOSE` dismiss icon numbered by `in_thread ? 1 : 0`.
- `static void input_bar_upload_line(const AppUpload *up, Arena *frame) {` — One line per file being sent: "Sending cat.png 45%" with a thin bar.
- `static void input_bar_autocomplete(const AppState *state, Arena *frame) {` — `:shortcode` suggestions, floating just above the main composer.
- `return;` — Thread panel shows autocomplete above its own composer.
- `#define INPUT_BAR_TYPING_H 16.0f` — Part 14A: "Alice is typing..." under the composer card. Always present at a fixed height (empty when nobody types), so the layout never jumps.
- `account_mention_popup(state, frame);` — Part 15: @people, @groups, #channels.
- `static bool input_bar_box_contains(Clay_BoundingBox box, float x, float y) {` — Text hit testing (view.h); when `!should_clamp`, `ui_input_text_hit` also requires `Clay_PointerOver` on the focused field so floating overlays block clicks into the text box underneath.
- `*out_offset = (edit->len > 0) ? edit->cursor : 0u;` — Empty, or out of frame memory.
- `RichStyle style = rich_view_style(state, false);` — Undo horizontal (and vertical for multi-line) scroll exactly as the renderer applies it.

## `input_bar.h`
- `#define INPUT_BAR_FORMAT_BTN_ID    "FormatBtn"` — CLAY_IDI(.., InputFormatKind)
- `#define INPUT_BAR_SUGGESTION_ID    "Suggestion"` — CLAY_IDI(.., index)
- `#define INPUT_BAR_SEND_LATER_ID         "InputSendLaterBtn"` — Part 14B: chevron dropdown.
- `#define INPUT_BAR_SEND_LATER_PRESET_ID  "InputSendLaterPreset"` — CLAY_IDI(.., 0..3)
- `#define INPUT_BAR_SNIPPET_ID            "InputSnippetBtn"` — Part 14B: Create Snippet modal.
- `#define INPUT_BAR_STAGE_REMOVE_ID       "InputStageRemove"` — CLAY_IDI(.., index)
- `#define INPUT_BAR_STAGE_ERROR_ID        "InputStageError"` — CLAY_IDI(.., 0 main / 1 thread): dismissible attachment/upload error notice box.
- `#define INPUT_BAR_STAGE_ERROR_DISMISS_ID "InputStageErrorDismiss"` — CLAY_IDI(.., 0 main / 1 thread): dismiss icon on the error notice.
- `#define INPUT_BAR_FIELD_ID         "InputField"` — CLAY_IDI(.., InputFieldIndex): the padded box.
- `#define INPUT_BAR_TEXT_ID          "InputText"` — CLAY_IDI(.., InputFieldIndex): the text box.
- `typedef enum {` — Every field is laid out while a dialog or thread panel is open, so their ids differ: dialog field i is INPUT_FIELD_MODAL + i (see app_focus_field).
- `void input_bar_layout(const AppState *state, Arena *frame);` — Multi-line message composer with collapsible formatting toolbar and edit banner.
- `Clay_Color input_bar_card_border(bool has_focus);` — Shared composer widgets reused by both the main composer and thread panel.
- `void input_bar_embedded_field(const AppState *state, const InputEdit *edit, StrSlice placehol...` — Embedded multi-line field rendered inside a Slack-style composer card (no own border/fill).
- `void input_bar_field(const AppState *state, const InputEdit *edit, StrSlice placeholder, bool...` — Standalone text field (modals, welcome screen): a custom element the renderer draws with a caret. When `edit->multiline` is true the box grows with line count up to a fixed cap and scrolls vertically.

## `key_change_notice.c`
- `void key_change_notice_layout(const AppState *state, const DirChannel *channel, KeyNoticePlace place, Arena *f...` — Shown wherever a send can be blocked (DMs) or missed by some members (channels): both composers and the scheduled list. Hidden in archived channels, where nothing can be sent. The box has no element id because several can be on screen at once; the dismiss icon is numbered by place, and lists have none. When exactly one member in a group channel has a changed key (and `place != KEY_NOTICE_IN_LIST`), an inline `KEY_NOTICE_TRUST_KEY_ID` ("Accept New Key") action lets the user accept that person's new key directly; when multiple members changed keys, each must be accepted individually from their profile panel or DM banner.

## `thread_panel.c`
- `CLAY({` — Header
- `CLAY({` — Scrollable root + virtualized replies
- `const DirUser *root_user = dir_find_user(&state->dir, th->root_author_id);` — Root message
- `uint32_t rc = (uint32_t)th->window.count;` — Reply count divider
- `const MessageWindow *win = &th->window;` — Virtualized reply rows
- `CLAY({` — Thread composer: unified Slack-style rounded card + "Also send to #channel" checkbox.

## `thread_panel.h`
- `#define THREAD_PANEL_FORMAT_BTN_ID "ThreadFormatBtn"` — CLAY_IDI(.., InputFormatKind)
- `#define THREAD_PANEL_STAGE_REMOVE_ID "ThreadStageRemove"` — CLAY_IDI(.., index)
- `#define THREAD_PANEL_MEDIA_BOX_ID  "ThreadMediaBox"` — CLAY_IDI(.., reply index or APP_THREAD_ROOT_MEDIA_INDEX)
- `#define THREADS_VIEW_ITEM_ID       "ThreadsViewItem"` — CLAY_IDI(.., index)
- `void thread_panel_layout(const AppState *state, Arena *frame);` — Collapsible right-hand Thread Side Panel with its own virtualized reply list, multi-line composer, and "Also send to #channel" toggle (Part 12).
- `void threads_view_layout(const AppState *state, Arena *frame);` — Full-pane "Threads" inbox showing threads the user started, replied to, or followed, ordered by latest reply (Part 12).
