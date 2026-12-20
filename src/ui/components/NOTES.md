# `src/ui/components/` Notes

Extracted code comments for `src/ui/components/`, anchored by file and nearby symbol.

## `account_views.c`
- `static void av_toggle(AccountAction action, uint32_t param, const char *label, bool is_on) {` — A label and a switch. Every string handed to CLAY_TEXT must outlive the layout (Clay keeps the pointer and draws later): this used to snprintf "[ON] label" into a stack buffer, and the Notifications tab showed garbage once that stack memory was reused. Labels are static strings now; formatted text goes through ui_frame_format (frame arena).
- `static void av_field(const AppState *state, uint32_t slot, const char *label, const char *placeholder,` — Label and input in one column (6 pt apart), so the label stays with its field and the parent's larger gap separates fields evenly.
- `static void av_section_heading(const char *text) {` — A heading that starts a new section inside a tab, with extra space above it.
- `static void av_text(StrSlice text, uint16_t font, Clay_Color color) {` — Small building blocks
- `static void av_button_sized(AccountAction action, uint32_t param, const char *label, bool is_...` — One button: CLAY_IDI(ACCOUNT_ACTION_ID, action/param). A growing button shares its row's width evenly with its siblings and centers its label, so a row of choices lines up as a grid instead of overflowing the dialog.
- `static const char *const AV_CLEAR_LABELS[STATUS_CLEAR_COUNT] = {` — Status dialog
- `const uint32_t per_row = 3u;` — Six choices do not fit one row of the fixed-width dialog: two rows of three.
- `static void av_link_sas(const AppState *state) {` — Device linking
- `static void av_channel_notify_body(const AppState *state, Arena *frame) {` — Channel notifications
- `void account_modal_body(const AppState *state, Arena *frame) {` — Dialog dispatch
- `void account_settings_profile_extras(const AppState *state, Arena *frame) {` — Settings: profile extras, notifications, security
- `float side = (float)(qr->size + 8u) * module;` — 4-module quiet zone.
- `static const char *av_activity_kind(AppActivityKind kind) {` — Activity
- `void account_mention_popup(const AppState *state, Arena *frame) {` — @ / # suggestions

## `account_views.h`
- `#define ACCOUNT_ACTION_ID   "AcctAction"` — Part 15 screens: the status dialog, profile cards, device linking, a channel's notification settings, the Notifications and Security tabs, the Activity view, and the composer's @/# suggestions.
- `#define ACCOUNT_ACTION_ID   "AcctAction"` — Every button is CLAY_IDI(ACCOUNT_ACTION_ID, account_action_index(...)).
- `#define ACCOUNT_USER_ID     "AcctUser"` — CLAY_IDI(.., Directory user index): open their card.
- `void account_modal_body(const AppState *state, Arena *frame);` — Body of MODAL_STATUS / MODAL_DEVICE_LINK / MODAL_CHANNEL_NOTIFY (inside modals.c's panel).
- `const char *account_modal_submit_label(const AppState *state);` — NULL: no Submit button.
- `void account_settings_profile_extras(const AppState *state, Arena *frame);` — Settings tabs (inside settings_modal.c's scroll pane).
- `void account_activity_view(const AppState *state, Arena *frame);` — The Activity view (replaces the chat pane while open).
- `void account_sidebar_activity_row(const AppState *state, Arena *frame);` — The sidebar's "Activity" row with its unread badge.
- `Clay_Color account_presence_color(ProtoPresence presence);` — A presence dot colour for a user (green, amber, red, grey).
- `const char *account_presence_label(ProtoPresence presence);` — "Active", "Away", "Do not disturb", "Offline".
- `void account_switch_pill(bool is_on);` — The on/off switch drawn at the end of a toggle row (track in the button colour when on, knob right). Replaces the old "[ON]"/"[OFF]" text prefixes.
- `void account_header_notify_button(const AppState *state, const DirChannel *channel, Arena *fr...` — The header's notification-settings button for the open channel.
- `void account_mention_popup(const AppState *state, Arena *frame);` — Floating @/# suggestions above the composer.

## `activity_bar.c`
- `static void activity_tile_overlays(const ActivityTile *tile, Arena *frame) {` — Badge and dot float over the tile's corners.
- `CLAY({` — Active indicator: a bar on the left edge, as in VS Code.

## `activity_bar.h`
- `#define ACTIVITY_BAR_TILE_ID "WorkspaceTile"` — Part 13: the VS Code-style Activity Bar at the window's left edge. One tile per open workspace (initials, an active indicator, a connection dot and an unread badge), then "+" to add a workspace. Reads only AppState.rail, which main.c fills in for every frame.
- `#define ACTIVITY_BAR_TILE_ID "WorkspaceTile"` — CLAY_IDI(.., workspace index)

## `admin_console.c`
- `static void ac_text(StrSlice text, uint16_t font, Clay_Color color) {` — Panels use icon + label rows and quiet text actions; filled buttons are kept for the actions that change something (CLAUDE.md, UI controls).
- `static void ac_text(StrSlice text, uint16_t font, Clay_Color color) {` — Small building blocks
- `static void ac_control(AdminAction action, uint32_t param, StrSlice label, bool is_filled, bo...` — A control: filled when it changes something, quiet text otherwise.
- `static void ac_row_begin_end(AdminAction action, uint32_t param, bool is_selected, StrSlice t...` — A selectable list row: the whole row is the control.
- `static const char *ac_role_name(ProtoRole role) {` — Users
- `static const DirChannel *ac_known_channel(const AppState *state, uint64_t id) {` — Channels
- `static const char *ac_registration_name(ProtoRegistration mode) {` — Invites, emotes
- `static void ac_storage_stats(const AppState *state, Arena *frame) {` — Storage
- `static const char *ac_reason_name(ProtoReportReason reason) {` — Moderation
- `#define AC_AUDIT_AUTHZ_DENIED 24u` — Audit
- `#define AC_AUDIT_AUTHZ_DENIED 24u` — AUDIT_AUTHZ_DENIED.
- `static const char *const AC_AUDIT_NAMES[] = {` — Wire values of AuditAction (server/audit_log.h); index = value - 1.
- `static const char *ac_group_name(const AppState *state, uint64_t group_id) {` — Compliance
- `typedef struct {` — Layout
- `static StrSlice ac_badge_text(const AppState *state) {` — Shield badge

## `admin_console.h`
- `#define ADMIN_ACTION_ID   "AdminAction"` — Part 21: the in-app Admin Console (MODAL_ADMIN), the Report Message dialog (MODAL_REPORT) and the compliance shield badge.
- `#define ADMIN_ACTION_ID   "AdminAction"` — Every control is CLAY_IDI(ADMIN_ACTION_ID, admin_action_index(...)).
- `void admin_modal_body(const AppState *state, Arena *frame);` — Bodies inside modals.c's panel; they draw their own fields.
- `void admin_compliance_badge(const AppState *state, Arena *frame);` — A permanent badge for every channel header while the workspace can recover content (legal hold / EKM), or its policy did not verify.

## `avatar.c`
- `static StrSlice avatar_initial(const DirUser *user, Arena *frame) {` — The @name is validated ASCII, so its first byte is a whole character.
- `box.image.imageData = texture;` — Already circle-masked (alpha).

## `avatar.h`
- `void avatar_view(const AppState *state, const DirUser *user, float size, bool is_large, Arena...` — A user's avatar as a circle of `size` points: their picture once loaded, else the first letter of their @name on a color derived from their id (stable, so people stay recognizable while pictures load). `user` may be NULL (unknown author). is_large picks the 256 px rendition.
- `void *avatar_texture(const AppState *state, const DirUser *user, bool is_large);` — The picture to show for `user`, or NULL while it is not loaded.
- `void avatar_hero_view(const AppState *state, const DirUser *user, float size, Arena *frame);` — The profile panel's portrait: a rounded square of the 256 px rendition, or the same initial-on-colour fallback as avatar_view in the title font (fonts are fixed sizes, so the letter does not scale with the square).

## `call_bar.c`
- `static void call_action_icon(const char *id, UiIconKind icon, const char *label,` — Bare icon action with hover highlight & tooltip (AGENTS.md: icons over buttons). Danger tint is used for Hang Up / Leave / active Recording without a filled button.
- `CLAY({` — Video / participant grid (remote + local preview / screen share).
- `CLAY({` — Status & unmistakable hardware indicators + bare icon controls bar.
- `if (h->any_recording) {` — Mandatory recording banner whenever any participant is recording.
- `CLAY({` — Participant tiles grid.
- `if (h->sharing_user_id != 0) {` — Screen share indicator + live annotation clear icon.
- `if (h->captions.enabled) {` — On-device live captions rolling bar (opt-in, zero cloud).
- `CLAY({` — Huddle status + bare icon controls bar.

## `call_bar.h`
- `#define HUDDLE_BAR_MUTE_ID       "HuddleMute"` — Part 19: Group Huddle controls.
- `void call_bar_layout(const AppState *state, Arena *frame);` — Top of the chat pane (below channel header): incoming call banner, outgoing ring status, or active call video grid + controls bar.

## `channel_header.c`
- `static void channel_header_pins_tool(const AppState *state, const DirChannel *channel, Arena...` — Header actions are bare icons with tooltips (agents.md: icons over buttons). Part 14A: pin icon with the pin count; highlighted while the panel is open.
- `static void channel_header_call_tools(const AppState *state, bool can_call, Arena *frame) {` — Calls, devices and search: the tools that do not need a channel.
- `static void channel_header_member_tools(const AppState *state, const DirChannel *channel, Are...` — Members (with their count) and Invite, for channels only.
- `if (!channel->is_group_dm && !app_is_guest(state)) {` — DMs stay between two people; group DMs are fixed; guests invite nobody.
- `static void channel_header_title(const AppState *state, const DirChannel *channel, Arena *fra...` — Channel name and member count, stacked.
- `rich_view_inline(state,` — Part 16: private channels say so (a lock is text here: no icon font glyph).
- `if (channel->topic[0] != '\0') {` — Part 10: every #channel is end-to-end encrypted with Sender Keys.
- `static void channel_header_dm_title(const AppState *state, const DirChannel *channel, Arena *...` — Direct messages: the person's avatar and name, then their status (or their @name and presence).
- `if (peer != NULL && peer->status[0] != '\0') {` — No `return` in here: CLAY() blocks must run to their end.
- `CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},` — Clipped GROW container so long titles shrink instead of pushing the action buttons and member list past the window edge.
- `bool can_call = channel != NULL && state->conn_status == CONN_STATUS_ONLINE &&` — The hub link's session code is not shown here: it looked like the DM safety number, and the hub's pinned identity (sign-in dialog) is what actually authenticates the link.
- `admin_compliance_badge(state, frame);` — Part 21: permanent while the mode is on.
- `channel_header_part16_buttons(state, channel, frame);` — Star, Details, Docs.
- `account_header_notify_button(state, channel, frame);` — Part 15: per-channel level, mute.

## `channel_header.h`
- `#define CHANNEL_HEADER_SEARCH_ID    "SearchButton"` — Part 10: Ctrl/Cmd+F.
- `#define CHANNEL_HEADER_MEMBERS_ID   "MembersButton"` — Part 10: leave / remove.
- `#define CHANNEL_HEADER_PINS_ID      "PinsButton"` — Part 14A: pin count; toggles the panel.
- `#define CHANNEL_HEADER_HUDDLE_ID    "HuddleButton"` — Part 19: drop-in channel huddle toggle.
- `void channel_header_layout(const AppState *state, Arena *frame);` — Top of the chat pane: channel name, member count, action buttons.
- `void channel_header_e2ee_banner_layout(const AppState *state, Arena *frame);` — Unmistakable TOFU warning banner when a DM peer's Ed25519 identity key changes.

## `channel_views.c`
- `#define CV_LIST_MAX_SHOWN 200u` — Rows drawn per frame (the rest scroll past a filter).
- `static void cv_text(StrSlice text, uint16_t font, Clay_Color color) {` — Small building blocks
- `#define CV_ROW CLAY({.layout = {.childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}})` — A horizontal row of controls.
- `static bool cv_matches(const char *haystack, StrSlice needle) {` — Browser
- `return a->member_count < b->member_count;` — Most members first.
- `return a->id < b->id;` — Highest (newest) id first.
- `static void cv_details_sections(const AppState *state, const DirChannel *channel, Arena *fram...` — Details
- `static void cv_new_group_dm(const AppState *state, Arena *frame) {` — Group DMs, conversion, guests
- `static void cv_sections(const AppState *state, Arena *frame) {` — Sidebar sections
- `static void cv_bookmark_add(const AppState *state, Arena *frame) {` — Bookmarks bar
- `static void cv_docs(const AppState *state, Arena *frame) {` — Documents
- `static const char *cv_column_type_label(ListColumnType type) {` — Lists
- `static void cv_body(const AppState *state, Arena *frame) {` — Dispatch
- `CLAY({.id = CLAY_ID("ChannelModalScroll"),` — Long views (lists, browser) scroll inside the dialog.

## `channel_views.h`
- `#define CHANNEL_ACTION_ID "ChanAction"` — Part 16 screens: the channel browser, channel details, group DMs, guest invites, sidebar sections, the bookmarks bar and the channel's canvases and lists.
- `#define CHANNEL_ACTION_ID "ChanAction"` — Every button is CLAY_IDI(CHANNEL_ACTION_ID, channel_action_index(...)).
- `void channel_modal_body(const AppState *state, Arena *frame);` — Body of MODAL_CHANNELS (inside modals.c's panel): draws its own fields.
- `void channel_header_part16_buttons(const AppState *state, const DirChannel *channel, Arena *f...` — Header buttons for the open channel: star, details, documents.
- `void channel_bookmarks_bar_layout(const AppState *state, Arena *frame);` — The bookmarks bar under the header (only when it has items, or a "+").
- `void channel_action_button(ChannelAction action, uint32_t param, const char *label, bool is_s...` — A small button with a channel action (sidebar group headers and controls).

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
- `static void chat_feed_hover_actions(uint32_t index, bool is_own, bool allow_reply, bool is_pi...` — Shown over the row's top-right corner while hovered. Floats so row height never changes on hover. Four icon quick actions (React, Thread, Forward, vertical dots); the rest open in a dropdown under the bar.
- `CLAY({` — Header bar
- `CLAY({` — Body

## `chat_feed_cards.c`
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

## `icon.h`
- `void icon_view(UiIconKind kind, float side, Clay_Color color, Arena *frame);` — A side x side vector icon (render.h draws it). Allocates its payload from `frame`; draws nothing when the frame arena is full.
- `void icon_button(Clay_ElementId id, UiIconKind kind, float diameter, bool is_primary, Arena *...` — A round button holding an icon. `id` is used for hit testing; is_primary picks the accent color, otherwise a quiet translucent disc.
- `typedef struct {` — A bare icon control for panels and headers (no filled button): the icon, optional short text after it (a count, or a word like "Invite"), a hover highlight, and a tooltip naming the action while the pointer is over it. Strings must live until the frame is drawn (literals or frame arena).
- `StrSlice text;` — Shown next to the icon; may be empty.
- `StrSlice tooltip;` — Shown on hover; may be empty.
- `bool is_active;` — Toggled on / panel open.
- `bool is_tip_above;` — For controls at the bottom of the window.

## `input_bar.c`
- `#define INPUT_BAR_BULLET       "\xE2\x80\xA2"` — Masked fields (passwords): one bullet per code point
- `#define INPUT_BAR_BULLET       "\xE2\x80\xA2"` — U+2022
- `static size_t input_bar_code_points(StrSlice text, size_t offset) {` — Code points of `text` that start before byte `offset`.
- `static size_t input_bar_byte_offset(StrSlice text, size_t index) {` — Byte offset in `text` of code point number `index` (len when past the end).
- `static StrSlice input_bar_mask(StrSlice text, Arena *frame) {` — Bullets standing in for `text`; its secret bytes are never laid out.
- `size_t count = input_bar_code_points(text, text.len);` — <= INPUT_EDIT_MAX_BYTES.
- `typedef struct {` — What a field shows and where its caret and selection are, in shown bytes.
- `static Clay_Color input_bar_with_alpha(Clay_Color c, float alpha) {` — Fields
- `const RichLayout *layout = rich_view_layout(state, shown.text, RICH_NO_WRAP, false, frame);` — Laid out as rich text so emoji show in color while typing; what was typed (":name:" / Markdown syntax included) is shown verbatim.
- `static void input_bar_upload_line(const AppUpload *up, Arena *frame) {` — One line per file being sent: "Sending cat.png 45%" with a thin bar.
- `static void input_bar_autocomplete(const AppState *state, Arena *frame) {` — `:shortcode` suggestions, floating just above the main composer.
- `return;` — Thread panel shows autocomplete above its own composer.
- `#define INPUT_BAR_TYPING_H 16.0f` — Part 14A: "Alice is typing..." under the composer card. Always present at a fixed height (empty when nobody types), so the layout never jumps.
- `account_mention_popup(state, frame);` — Part 15: @people, @groups, #channels.
- `static bool input_bar_box_contains(Clay_BoundingBox box, float x, float y) {` — Text hit testing (view.h)
- `*out_offset = (edit->len > 0) ? edit->cursor : 0u;` — Empty, or out of frame memory.
- `RichStyle style = rich_view_style(state, false);` — Undo horizontal (and vertical for multi-line) scroll exactly as the renderer applies it.

## `input_bar.h`
- `#define INPUT_BAR_FORMAT_BTN_ID    "FormatBtn"` — CLAY_IDI(.., InputFormatKind)
- `#define INPUT_BAR_SUGGESTION_ID    "Suggestion"` — CLAY_IDI(.., index)
- `#define INPUT_BAR_SEND_LATER_ID         "InputSendLaterBtn"` — Part 14B: chevron dropdown.
- `#define INPUT_BAR_SEND_LATER_PRESET_ID  "InputSendLaterPreset"` — CLAY_IDI(.., 0..3)
- `#define INPUT_BAR_SNIPPET_ID            "InputSnippetBtn"` — Part 14B: Create Snippet modal.
- `#define INPUT_BAR_STAGE_REMOVE_ID       "InputStageRemove"` — CLAY_IDI(.., index)
- `#define INPUT_BAR_FIELD_ID         "InputField"` — CLAY_IDI(.., InputFieldIndex): the padded box.
- `#define INPUT_BAR_TEXT_ID          "InputText"` — CLAY_IDI(.., InputFieldIndex): the text box.
- `typedef enum {` — Every field is laid out while a dialog or thread panel is open, so their ids differ: dialog field i is INPUT_FIELD_MODAL + i (see app_focus_field).
- `void input_bar_layout(const AppState *state, Arena *frame);` — Multi-line message composer with collapsible formatting toolbar and edit banner.
- `Clay_Color input_bar_card_border(bool has_focus);` — Shared composer widgets reused by both the main composer and thread panel.
- `void input_bar_embedded_field(const AppState *state, const InputEdit *edit, StrSlice placehol...` — Embedded multi-line field rendered inside a Slack-style composer card (no own border/fill).
- `void input_bar_field(const AppState *state, const InputEdit *edit, StrSlice placeholder, bool...` — Standalone text field (modals, welcome screen): a custom element the renderer draws with a caret. When `edit->multiline` is true the box grows with line count up to a fixed cap and scrolls vertically.

## `media_controls.c`
- `static void media_controls_track(Clay_ElementId id, float fraction, bool is_active) {` — The track, the played part, and a knob at the current position. The knob floats so the bar's size never depends on it; it lets clicks through to the bar, which owns the hit id.
- `position = duration;` — The bar stays full once it has played through.

## `media_controls.h`
- `typedef struct {` — Player controls shared by the feed's attachment bar and the full-window viewer: a round play/pause button, a progress bar that seeks where it is clicked, and the time. Read-only on AppState.
- `Clay_ElementId play;` — The play/pause button.
- `Clay_ElementId scrub;` — The whole progress bar (hit fraction = seek target).
- `bool media_controls_is_running(const AppState *state, const Attachment *att);` — True while `att` is the attachment playing and it is not paused or over.
- `void media_controls_layout(const AppState *state, const Attachment *att, const MediaControlsI...` — `status` replaces the time while the file is not ready ("Downloading 40%").
- `void media_controls_play_disc(float diameter, bool is_hovered, Arena *frame);` — A dark disc with a play triangle, centred on a video picture.

## `media_viewer.c`
- `void *texture;` — NULL: nothing to show yet.
- `float width;` — Source size (pixels), used for the aspect ratio.
- `static ViewerPicture media_viewer_picture(const AppState *state) {` — The best picture there is: full size (pictures) or the current video frame, else the feed's thumbnail.
- `if (att->width > 0 && att->height > 0) {` — The sender's dimensions are the true ones (textures may be scaled down).
- `static void media_viewer_fit(const AppState *state, const ViewerPicture *pic, float *out_w, f...` — Fits the picture in the space left by the bars. Pictures never grow past their own size (they would only blur); videos fill the space.

## `media_viewer.h`
- `#define VIEWER_BACKDROP_ID   "ViewerBackdrop"` — The full-window viewer for a picture or video (AppState.viewer): the file name, full screen / save / close buttons, the picture fitted to the window, and player controls for videos. Clicking the dark area around the picture closes it. Floats above everything, dialogs included.
- `#define VIEWER_CHROME_ID     "ViewerChrome"` — Top bar: clicks there do nothing.
- `#define VIEWER_CONTROLS_ID   "ViewerControls"` — Player bar: likewise.
- `#define VIEWER_PICTURE_ID    "ViewerPicture"` — Videos: play / pause.
- `void media_viewer_layout(const AppState *state, Arena *frame);` — Must be declared inside the full-window root element.

## `member_list.c`
- `#define MEMBER_LIST_MAX_ROWS 200u` — Bounds the per-frame element count; the header still shows the full total.
- `static void member_list_row(const AppState *state, const DirUser *user, Arena *frame) {` — Same row as a DM in the left sidebar: avatar with a presence dot cut into it, the display name (or @name), and the status in the remaining width. Clicking it opens the direct messages with that person.
- `uint32_t index = (uint32_t)(user - state->dir.users);` — Directory index: DIR_MAX_USERS (4096) fits the id offset.
- `static uint32_t member_list_pass(const AppState *state, size_t first, size_t count, bool is_o...` — One pass over the channel's members showing those whose presence matches; returns how many rows were drawn (bounded by `budget`).
- `static uint32_t member_list_section(const AppState *state, size_t first, size_t count, bool i...` — One presence group ("ONLINE — 3"); skipped when it is empty.
- `void member_list_layout(const AppState *state, Arena *frame) {` — Laid out like the left sidebar: a header bar level with the channel header, then a scrolling list with the same padding, titles and rows.

## `member_list.h`
- `#define MEMBER_LIST_ROW_ID "MemberRow"` — Right pane: members of the active channel, online first. Each row is CLAY_IDI(MEMBER_LIST_ROW_ID, Directory user index): clicking it opens the direct messages with that person.

## `modals.c`
- `StrSlice placeholder;` — Single-field dialogs.
- `case MODAL_SIGN_IN:` — The welcome screen (welcome.c), never a dialog.
- `case MODAL_PROFILE:` — Tabbed Preferences modal (settings_modal.c).
- `case MODAL_STATUS:` — Part 15: account_views.c draws these bodies.
- `case MODAL_CHANNELS:` — Part 16: channel_views.c draws the body and its buttons.
- `case MODAL_ADMIN:` — Part 21: admin_console.c draws the body and its controls.
- `static StrSlice modals_status(const AppState *state, Arena *frame) {` — Progress shown instead of an error (empty when there is none).
- `static void modals_list_row_text(StrSlice text, uint16_t font, Clay_Color color) {` — Part 10: search results and channel members
- `#define MODALS_SEARCH_SHOWN 8u` — Rows that fit the dialog; arrows move within them.
- `static void modals_header(StrSlice title, Arena *frame) {` — The title, and an X that closes the dialog.
- `account_modal_body(state, frame);` — Draws its own fields.
- `channel_modal_body(state, frame);` — Part 16: its own fields and buttons.
- `admin_modal_body(state, frame);` — Part 21.
- `return;` — The welcome screen is welcome.c's.
- `CLAY({` — Floating GROW elements take their parent's size: the whole window.

## `modals.h`
- `#define MODAL_CLOSE_ID    "ModalClose"` — The X in the corner.
- `#define MODAL_SEARCH_HIT_ID        "ModalSearchHit"` — Part 10: offset = hit index.
- `#define MODAL_MEMBER_REMOVE_ID     "ModalMemberRemove"` — Part 10: offset = member position.
- `#define MODAL_REMIND_PRESET_ID     "ModalRemindPreset"` — Part 14B: offset = preset (0..3).
- `#define MODAL_FORWARD_TARGET_ID    "ModalForwardTarget"` — Part 14B: offset = dir channel index.
- `void modals_layout(const AppState *state, Arena *frame);` — The open dialog (create channel, invite, new message, add emote, profile), floating above everything. Signing in is not a dialog: see welcome.h. Must be declared inside the full-window root element.

## `profile_panel.c`
- **File overview:** Someone's profile in the right side panel, laid out like Slack's: portrait, name, title, @name and pronouns, presence / status / local time / role, Message and ⋮, then Contact information, Recent DMs, About me and Encryption. Every clickable element is an ACCOUNT_ACTION_ID with its own action/param, so clicks reach app_profile_action through the usual account dispatch.
- `static UiIconKind pp_field_icon(const char *label) {` — Custom fields are labels the hub admin chose (--profile-fields), so the icon is guessed from the label (ASCII, case-insensitive): mail, phone/mobile, team/department/manager, location/office/city, else info.
- `static void pp_fields_section(const AppState *state, const DirUser *user, Arena *frame) {` — Titled "Contact information" when any field looks like a way to reach someone (mail, phone, site/url/link: also drawn in the link colour), "Details" otherwise. A row click copies its value; nothing is opened, so no mailto/tel handoff to the OS.
- `static void pp_insert_recent(const AppState *state, uint32_t *out, uint32_t *count, uint32_t index) {` — Keeps the PROFILE_RECENT_MAX conversations with the newest last_message_id, newest first (insertion into a short fixed array; nothing allocated).
- `static uint32_t pp_recent_dms(const AppState *state, const DirUser *user, uint32_t out[PROFILE_RECENT_MAX]) {` — The 1:1 DM with this person and every group DM they are in, archived ones left out. Hidden on your own profile, where every group DM would match.
- `static void pp_key_status(const DirUser *user, const char **out_text, Clay_Color *out_color) {` — Wording follows the directory's TOFU pinning: a pin is "first seen", not verified. A changed key is shown in red and points to the conversation, where the header offers "Accept New Key".
- `static void pp_fact_local_time(const DirUser *user, Arena *frame) {` — From the offset the person published, applied to this computer's clock; 24-hour like the rest of the app. Shown only when they set a zone or a non-zero offset.

## `profile_panel.h`
- `#define PROFILE_PANEL_ID      "ProfilePanel"` — The profile side panel (state->notify.is_profile_open). Escape closes it.

## `pins_panel.h`
- `#define PINS_PANEL_ID        "PinsPanel"` — Part 14A: the Pinned Messages side panel for the active channel or DM, newest pin first, each with "Jump" and "Unpin".
- `#define PINS_PANEL_JUMP_ID   "PinsPanelJump"` — CLAY_IDI(.., AppProductivity.pin_rows index)
- `#define PINS_PANEL_UNPIN_ID  "PinsPanelUnpin"` — CLAY_IDI(.., AppProductivity.pin_rows index)

## `productivity_views.c`
- **File overview:** Part 14B UI components: Due Reminder Banner, Later (Bookmarks & Reminders) view, and Scheduled Messages view. Pure presentation layer (no DB/net includes).
- `CLAY({` — Status tabs
- `CLAY({` — Scrollable list
- `uint32_t rem_active = reminders_count_active(&b->reminders);` — Active Reminders section

## `productivity_views.h`
- `#define PROD_LATER_TAB_ID           "LaterTab"` — Element IDs for hit testing in view.c.
- `void ui_reminder_banner(const AppState *state, Arena *frame);` — Top banner inside ChatPane when a reminder is due.
- `void ui_later_view_layout(const AppState *state, Arena *frame);` — Dedicated sidebar views ("Later" & "Scheduled").

## `settings_about.c`
- **File overview:** Part 22: About & Language tab.
- `uint32_t count = (p != NULL) ? p->locale_count : 0u;` — Four per row keeps the longest native names inside the pane.
- `CLAY({` — Header bar

## `settings_account.c`
- **File overview:** Account tab.
- `CLAY({.layout = {.padding = {0, 0, 6, 0}}}) {` — Part 13: a one-week, ten-use invite; the link goes to the clipboard.

## `settings_appearance.c`
- **File overview:** Appearance tab.
- `static void settings_syntax_preview(void) {` — Live preview of the active VS Code theme's `tokenColors` syntax palette.
- `static void settings_theme_grid(const char *id_prefix, const UiTheme *customs, size_t count) {` — 2-column grid. `customs` is NULL for the built-in presets.

## `settings_devices.c`
- **File overview:** Audio & Video tab.
- `SettingsToggle blur = {` — Part 19: Background Blur, On-Device Live Captions & Calendar summary.

## `settings_display.c`
- **File overview:** Display tab.
- `static void settings_read_receipts_toggle(const AppState *state) {` — Part 14A: opt-in read receipts (off by default). Drawn with account_switch_pill like every other on/off row.
- `CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},` — Font Zoom
- `CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},` — Message Density
- `bool tr_on = state->prefs.translate_enabled;` — Opt-in Message Translation (Part 14B; disabled by default)
- `SettingsToggle previews = {` — Opt-in Client-Side Link Unfurling (Part 12)

## `settings_internal.h`
- **File overview:** Declarations shared only by the settings_*.c files: shared controls and one function per tab.

## `settings_modal.c`
- **File overview:** Frame of the Preferences dialog: header, tab rail, scroll pane, footer. Each tab lives in its own settings_*.c file; Notifications and Security are in account_views.c.
- `#define SETTINGS_MODAL_WIDTH  768.0f` — Preferences dialog, 768 x 612 pt (nav 178).
- `CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {` — Body: left tab rail + scrollable content pane
- `CLAY({` — Footer bar

## `settings_modal.h`
- `#define SETTINGS_READ_RECEIPTS_ID   "SettingsReadReceipts"` — Part 14A.
- `#define SETTINGS_TRANSLATE_TOGGLE_ID "SettingsTranslateToggle"` — Part 14B.
- `#define SETTINGS_TRANSLATE_CONFIG_ID "SettingsTranslateConfig"` — Part 14B.
- `#define SETTINGS_INVITE_LINK_ID     "SettingsInviteLink"` — Part 13.
- `#define SETTINGS_CALL_BLUR_ID       "SettingsCallBlur"` — Part 19.
- `#define SETTINGS_CALL_CAPTIONS_ID   "SettingsCallCaptions"` — Part 19.
- `#define POLISH_ACTION_ID            "PolishAction"` — Part 22: CLAY_IDI(.., polish_action_index()).
- `void settings_modal_panel(const AppState *state, Arena *frame);` — Tabbed Preferences / Settings panel (Part 11): Appearance (VS Code themes + JSON importer + live syntax preview), Display (zoom, density, reduced motion), Profile, Audio & Video devices, and Account.

## `settings_profile.c`
- **File overview:** Profile tab.
- `account_settings_profile_extras(state, frame);` — Part 15: pronouns, title, custom fields.

## `settings_widgets.c`
- **File overview:** Controls shared by the settings tabs.
- `void settings_toggle(const SettingsToggle *toggle) {` — A whole-row on/off switch. `hint` may be NULL; `is_card` adds a border and more padding (Display tab).

## `side_panel.c`
- `void side_panel_section_title(StrSlice title, const char *button_id) {` — Fixed height whether or not there is a "+" button, so sections line up.
- `if (button_id == NULL) {` — No early return inside a CLAY() block: leaving it skips closing the element and corrupts the whole layout tree for the frame.
- `void side_panel_avatar(const AppState *state, const DirUser *user, Clay_Color ring, Arena *fr...` — The ring is a circle in the row's own colour (Clay borders are drawn square here), so it cuts the dot cleanly out of the avatar on any row.

## `side_panel.h`
- **File overview:** Shared building blocks for the two side panels (channel sidebar on the left, member list on the right) so both have one look: the same header bar, section titles, row height, avatar size and presence dot.
- `void side_panel_header(StrSlice title, Clay_Color dot, StrSlice subtitle);` — Header bar, as tall as the channel header so their dividers line up: a bold title and, under it, a coloured dot with a dim subtitle.
- `void side_panel_section_title(StrSlice title, const char *button_id);` — Small dim section title ("CHANNELS", "ONLINE"). With a non-NULL button_id it gets a "+" button on the right whose id is button_id.
- `void side_panel_plus_button(const char *button_id);` — The small "+" button of a section title (Part 16: also the sidebar groups).
- `float side_panel_row_height(const AppState *state);` — Row height and avatar size for one-line rows, by density.
- `void side_panel_avatar(const AppState *state, const DirUser *user, Clay_Color ring, Arena *fr...` — The user's avatar with their presence dot cut into its bottom-right corner; `ring` must be the row's background colour.
- `void side_panel_nav_row(Clay_ElementId id, UiIconKind icon, const char *label, bool is_active...` — A navigation row (Threads, Activity, Later...): icon, label, and a red count badge when `badge` > 0. `id` is used for hit testing.

## `sidebar.c`
- `static void sidebar_row_label(const AppState *state, const DirChannel *channel, bool is_active,` — "# name", or for a DM the person's avatar with a presence dot and name.
- `bool has_unread = channel->unread_count > 0 && !is_active && !channel->is_muted;` — Part 15: a muted channel shows no unread badge; mentions still count.
- `static SidebarChannelInfo *sidebar_infos(const AppState *state, Arena *frame) {` — Part 16: the per-frame facts sidebar_build_view groups and sorts. Message ids grow with time on the hub, so the newest id stands in for "recent activity".
- `static uint32_t sidebar_group_param(const SidebarLayout *layout, const SidebarGroup *group) {` — Group headers toggle collapse: param = kind << 8 | section index.
- `if (group->kind == SIDEBAR_GROUP_CHANNELS && !app_is_guest(state)) {` — Guests create nothing: no "+" for channels.
- `layout->is_unreads_only = layout->is_unreads_only || state->prod.is_unreads_filter;` — Part 14A's toggle too.
- `static void sidebar_channel_action_row(ChannelAction action, UiIconKind icon, const char *lab...` — Part 16: Browse (public channels), a group DM, and the sections dialog. Icon + label rows like the rest of the navigation, not a row of buttons: three buttons do not fit the sidebar width and their labels overflowed.
- `static void sidebar_unreads_row(const AppState *state, Arena *frame) {` — Part 14A: "All Unreads" toggles the unread-only filter; its badge is the total.
- `static void sidebar_later_rows(const AppState *state, Arena *frame) {` — Part 14B: Later (bookmarks + active reminders) and Scheduled messages.
- `side_panel_nav_row(CLAY_ID(SIDEBAR_THREADS_ID), UI_ICON_THREAD, TR("Threads"), state->threads...` — Part 12: Threads inbox; Part 15: Activity (mentions and keywords).
- `static StrSlice sidebar_self_status(const AppState *state, const DirUser *self, Arena *frame) {` — Our avatar and name (opens Profile), plus a Themes/Settings shortcut button. Our own line under the name: ":emoji: status", or the @name without one.
- `static void sidebar_footer_tools(const AppState *state, Arena *frame) {` — Part 15: bare icon tools for status and preferences/themes, with tooltips above.
- `if (app_is_admin(state)) {` — Part 21.
- `DirUser placeholder = {0};` — Before the first sign-in: our initial, no picture.

## `sidebar.h`
- `#define SIDEBAR_THREADS_ID      "SidebarThreads"` — Left pane: connection status, channels then direct messages (unread badges, a "+" button each), and our profile at the bottom. Rows of both lists use CLAY_IDI(SIDEBAR_ROW_ID, Directory index).
- `#define SIDEBAR_THREADS_ID      "SidebarThreads"` — Opens the Threads inbox view (Part 12).
- `#define SIDEBAR_UNREADS_ID      "SidebarUnreads"` — Part 14A: show only channels with unreads.
- `#define SIDEBAR_LATER_ID        "SidebarLater"` — Part 14B: Later bookmarks & reminders.
- `#define SIDEBAR_SCHEDULED_ID    "SidebarSched"` — Part 14B: Scheduled messages.
- `#define SIDEBAR_PROFILE_ID      "ProfileButton"` — Our name at the bottom: profile settings.
- `#define SIDEBAR_SETTINGS_ID     "SettingsButton"` — Opens Preferences (VS Code themes & display).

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

## `welcome.c`
- `#define WELCOME_HERO_MIN_WINDOW 900.0f` — Narrower windows show the form alone: it must never be squeezed.
- `static void welcome_feature(const char *text) {` — Left: what Clack is
- `static const char *welcome_title(AuthMode mode) {` — Right: the form
- `static StrSlice welcome_status(const AppState *state, Arena *frame) {` — Progress while connecting (empty when idle).
- `return (StrSlice){0};` — The 2FA prompt waits for the person, not the network.
- `continue;` — Server and name were typed already.
- `static void welcome_link_line(const char *prompt, AuthMode mode, const char *label) {` — "New to this server? Create an account", centered.
- `const char *label = is_busy ? "Cancel" : welcome_submit_label(state->auth_mode);` — While connecting the button cancels (a typo in the server address would otherwise retry forever).
- `static void welcome_forgot_link(const AppState *state) {` — "Forgot password?" sits right under the password field.
- `welcome_text(ui_frame_format(frame, "Server key %.*s", (int)AUTH_FINGERPRINT_CHARS,` — Compare it with the operator's on first contact (trust on first use).

## `welcome.h`
- `#define WELCOME_MODE_ID "WelcomeMode"` — The links that switch the form (index = AuthMode): "Create an account", "Forgot password?", "Sign in".
- `void welcome_layout(const AppState *state, Arena *frame);` — The screen Clack opens on when no account is signed in: what Clack is on the left (wide windows only), and the sign-in / create-account / reset form on the right. It replaces the whole window: nothing of an account's local history is drawn until the hub has accepted the sign-in. Its card, fields and main button reuse the dialog ids (modals.h), so the usual dialog keyboard and click handling applies.

