# `src/ui/components/panels/` Notes

Side panels and bars shown next to or above the feed.

## `call_bar.c`
- `static void call_action_icon(const char *id, UiIconKind icon, const char *label,` — Bare icon action with hover highlight & tooltip (AGENTS.md: icons over buttons). Danger tint is used for Hang Up / Leave / active Recording without a filled button.
- `CLAY({` — Video / participant grid (remote + local preview / screen share).
- `CLAY({` — Status & unmistakable hardware indicators + bare icon controls bar.
- `if (h->any_recording) {` — Mandatory recording banner whenever any participant is recording.
- `CLAY({` — Participant tiles grid.
- `static void huddle_member_tiles(const AppState *state, const AppHuddleRoom *room, Arena *frame) {` — Shared screens come first, so a sharer is never hidden behind "+N more".
- `if (state->call.state == CALL_STATE_INCOMING) {` — A call can ring during a huddle and must stay answerable.
- `if (h->sharing_user_id != 0) {` — Screen share indicator.
- `static void call_screen_tile(const AppState *state, const CallScreenTile *tile, Arena *frame) {` — A shared screen keeps its own shape and is larger than a camera tile, so there is room to draw. The picture and its strokes are one custom element: when Clay narrows the picture to keep its shape, a separate layer would keep the old width and the strokes would drift.
- `static void huddle_captions_panel(const AppHuddle *h, Arena *frame) {` — Live captions made on this device (opt-in): the last lines, or what is missing to get them.
- `CLAY({` — Huddle status + bare icon controls bar.

## `call_bar.h`
- `#define HUDDLE_BAR_MUTE_ID       "HuddleMute"` — Part 19: Group Huddle controls.
- `void call_bar_layout(const AppState *state, Arena *frame);` — Top of the chat pane (below channel header): incoming call banner, outgoing ring status, or active call video grid + controls bar.

## `member_list.c`
- `#define MEMBER_LIST_MAX_ROWS 200u` — Bounds the per-frame element count; the header still shows the full total.
- `static void member_list_row(const AppState *state, const DirUser *user, Arena *frame) {` — Same row as a DM in the left sidebar: avatar with a presence dot cut into it, the display name (or @name), and the status in the remaining width. Clicking it opens the direct messages with that person.
- `uint32_t index = (uint32_t)(user - state->dir.users);` — Directory index: DIR_MAX_USERS (4096) fits the id offset.
- `static uint32_t member_list_pass(const AppState *state, size_t first, size_t count, bool is_o...` — One pass over the channel's members showing those whose presence matches; returns how many rows were drawn (bounded by `budget`).
- `static uint32_t member_list_section(const AppState *state, size_t first, size_t count, bool i...` — One presence group ("ONLINE — 3"); skipped when it is empty.
- `void member_list_layout(const AppState *state, Arena *frame) {` — Laid out like the left sidebar: a header bar level with the channel header, then a scrolling list with the same padding, titles and rows.

## `member_list.h`
- `#define MEMBER_LIST_ROW_ID "MemberRow"` — Right pane: members of the active channel, online first. Each row is CLAY_IDI(MEMBER_LIST_ROW_ID, Directory user index): clicking it opens the direct messages with that person.

## `profile_panel.c`
- **File overview:** Someone's profile in the right side panel, laid out like Slack's: portrait, name, title, @name and pronouns, presence / status / local time / role, Message and ⋮, then Contact information, Recent DMs, About me and Encryption. Every clickable element is an ACCOUNT_ACTION_ID with its own action/param, so clicks reach app_profile_action through the usual account dispatch.
- `static UiIconKind pp_field_icon(const char *label) {` — Custom fields are labels the hub admin chose (--profile-fields), so the icon is guessed from the label (ASCII, case-insensitive): mail, phone/mobile, team/department/manager, location/office/city, else info.
- `static void pp_fields_section(const AppState *state, const DirUser *user, Arena *frame) {` — Titled "Contact information" when any field looks like a way to reach someone (mail, phone, site/url/link: also drawn in the link colour), "Details" otherwise. A row click copies its value; nothing is opened, so no mailto/tel handoff to the OS.
- `static void pp_insert_recent(const AppState *state, uint32_t *out, uint32_t *count, uint32_t index) {` — Keeps the PROFILE_RECENT_MAX conversations with the newest last_message_id, newest first (insertion into a short fixed array; nothing allocated).
- `static uint32_t pp_recent_dms(const AppState *state, const DirUser *user, uint32_t out[PROFILE_RECENT_MAX]) {` — The 1:1 DM with this person and every group DM they are in, archived ones left out. Hidden on your own profile, where every group DM would match.
- `static void pp_key_status(const DirUser *user, const char **out_text, Clay_Color *out_color) {` — Wording follows the directory's TOFU pinning: a pin is "first seen", not verified. A changed key is shown in red and `pp_security_section` adds an inline "Accept New Key" row (`ACCT_ACT_PROFILE_TRUST_KEY`) so the user can accept it right from the profile panel.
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
- `static void prod_reminder_section(const AppProdB *b, Arena *frame) {` — Active reminders sit in the In Progress tab, completed ones in Completed, archived ones in Archived. Tab counts include them. Archived cards show Restore (back to active/In Progress) and Delete; elsewhere the remove click target archives.

## `productivity_views.h`
- `#define PROD_LATER_TAB_ID           "LaterTab"` — Element IDs for hit testing in view.c.
- `void ui_reminder_banner(const AppState *state, Arena *frame);` — Top banner inside ChatPane when a reminder is due.
- `void ui_later_view_layout(const AppState *state, Arena *frame);` — Dedicated sidebar views ("Later" & "Scheduled").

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

## `unreads_view.c`
- `Clay_ElementId id = CLAY_IDI(UNREADS_VIEW_ITEM_ID, index);` — The offset is the directory index, the same as a sidebar row, so a click is the same UI_HIT_CHANNEL.
