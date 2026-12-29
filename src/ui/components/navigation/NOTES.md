# `src/ui/components/navigation/` Notes

Activity bar, sidebar and channel header.

## `activity_bar.c`
- `static void activity_tile_overlays(const ActivityTile *tile, Arena *frame) {` — Badge and dot float over the tile's corners with `CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH` (like the user avatar's status dot), so clicking those corners still clicks the workspace tile or opens the user menu.
- `CLAY({` — Active indicator: a bar on the left edge, as in VS Code.

## `activity_bar.h`
- `#define ACTIVITY_BAR_TILE_ID "WorkspaceTile"` — Part 13: the VS Code-style Activity Bar at the window's left edge. One tile per open workspace (initials, an active indicator, a connection dot and an unread badge), then "+" to add a workspace. Reads only AppState.rail, which main.c fills in for every frame.
- `#define ACTIVITY_BAR_TILE_ID "WorkspaceTile"` — CLAY_IDI(.., workspace index)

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

## `moderation_banner.c`
- `void moderation_banner_layout(const AppState *state, Arena *frame) {` — Shown above every center view while `app_admin_active_warning(state)` is non-NULL. Uses white text and icons on a fixed dark amber background (high contrast in both dark and light themes) with icon + label links for "View message" (when the channel and message id are known) and "Dismiss".

## `cache_replaced_banner.c`
- `void cache_replaced_banner_layout(const AppState *state, Arena *frame) {` — Shown after an older copy of the local database was set aside (`app_storage.c`). White on fixed dark amber, like the moderation banner, so it is readable in light themes too.

## `server_key_banner.c`
- `void server_key_banner_layout(const AppState *state) {` — Shown while `account.is_hub_key_changed` is set. No dismiss or accept button: trusting a new hub key stays a deliberate restart with `--forget-hub-key`. White text on a fixed dark red, so it is readable in light themes too.

## `sidebar.c`
- `static void sidebar_row_label(const AppState *state, const DirChannel *channel, bool is_active,` — "# name", or for a DM the person's avatar with a presence dot and name.
- `bool has_unread = channel->unread_count > 0 && !is_active && !channel->is_muted;` — Part 15: a muted channel shows no unread badge; mentions still count.
- `static Clay_BorderElementConfig sidebar_row_border(const AppState *state, uint64_t channel_id) {` — Draws 2 px top/bottom drop indicator bars on the target row and a subtle outline on the dragged row without adding sibling elements, so rows never shift or jitter mid-drag.
- `static SidebarChannelInfo *ui_sidebar_channel_infos(const AppState *state, Arena *frame) {` — Part 16: the per-frame facts `sidebar_build_view` groups and sorts; shared with `app_channels.c` when seeding `custom_order` before a drag drop. Message ids grow with time on the hub, so the newest id stands in for "recent activity".
- `SidebarDropTarget ui_sidebar_drop_hit(const AppState *state, uint64_t dragged_id, float x, float y, Arena *frame) {` — Resolves pointer coordinates inside `ChannelList` against the previous frame's Clay bounding boxes: group headers move a channel across groups (or to the top of its own expanded group), row top/bottom halves normalize to `SIDEBAR_DROP_BEFORE_ROW` (and `SIDEBAR_DROP_AFTER_ROW` after the last row of a group), no-op adjacent/self slots and incompatible DM/channel default groups return `SIDEBAR_DROP_NONE`. Restores `frame->used` before returning so high-rate motion events leak zero frame arena bytes.
- `static uint32_t sidebar_group_param(const SidebarLayout *layout, const SidebarGroup *group) {` — Group headers toggle collapse: param = kind << 8 | section index.
- `if (group->kind == SIDEBAR_GROUP_CHANNELS && !app_is_guest(state)) {` — Guests create nothing: no "+" for channels.
- `static void sidebar_channel_action_row(ChannelAction action, UiIconKind icon, const char *lab...` — Part 16: Browse (public channels), a group DM, and the sections dialog. Icon + label rows like the rest of the navigation, not a row of buttons: three buttons do not fit the sidebar width and their labels overflowed.
- `static void sidebar_unreads_row(const AppState *state, Arena *frame) {` — Part 14A: "All Unreads" opens the page of unread conversations; its badge is the total.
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

## `channel_header.c` (bots)
- `static bool channel_header_has_bot(const AppState *state, size_t first, size_t count) {` — The header must not promise end-to-end encryption for what bots post. The wording is short because the title area clips on narrow windows.
