# `src/ui/app/personal/` Notes

The user's own tools: notifications, reminders, later, scheduled messages and their sync.

## `app_later.c`
- **File overview:** Part 14B: saved items ("Later").
- `void app_prod_save_later(AppState *state, uint32_t row) {` — Later (Saved Items / Bookmarks)

## `app_notify.c`
- **File overview:** Part 15: who hears about a new message, and how. Decided here, after decryption, so the hub never learns who was mentioned or what anyone muted (ui/model/personal/notify_rules.h holds the pure rules, unit tested). Also the Activity feed (mentions and keyword alerts) and the Dock badge count.
- `#define APP_NOTIFY_FRESH_MS (2 * 60 * 1000)` — Older messages are history being synced.
- `void app_notify_on_stored_prefs(const DbChannelPrefs *prefs, void *userdata) {` — Startup (DB visitors) and settings
- `AppActivityItem *item = &state->notify.activity[state->notify.activity_count++];` — Newest first already.
- `static uint32_t app_notify_hits(const AppState *state, StrSlice body) {` — Mentions
- `static void app_activity_push(AppState *state, const AppActivityItem *item) {` — Activity
- `return;` — Already listed (a re-delivered message).
- `static bool app_notify_is_viewing(const AppState *state, const DirChannel *channel) {` — A new message
- `bool is_read = msg->message_id <= msg->channel->last_read_id || in.is_viewing;` — Read elsewhere already (another device moved the cursor past it).
- `bool is_own_msg = false;` — Only record reactions directed at our own messages.

## `app_notify_state.h`
- **File overview:** Part 15 presence, @groups, desktop notifications, Activity feed, and @/# mention autocomplete state owned by AppState on the main thread.
- `uint64_t *member_ids;` — Owned (malloc), ascending; NULL when empty.
- `typedef enum {` — Values match DbActivityKind (db.h), which the UI may not include.
- `int64_t at_ms;` — Wall clock.
- `typedef struct OsNotify OsNotify;` — ui/platform/os_notify.h
- `ProtoPresence chosen;` — ONLINE, AWAY or DND as the person set it.
- `ProtoPresence sent;` — Last sent this connection (OFFLINE = nothing yet).
- `int64_t last_input_ms;` — Monotonic: last key or mouse activity.
- `bool is_idle;` — Away automatically after prefs.notify_idle_minutes.
- `AppUserGroup *groups;` — Lazy heap array of `APP_MAX_USER_GROUPS`, allocated on the first received user group (`app_account.c`).
- `AppActivityItem *activity;` — Lazy heap array of `APP_ACTIVITY_MAX`, newest first, allocated on the first stored or live activity item (`app_notify.c`).
- `bool is_activity_open;` — The Activity view replaces the feed.
- `KeywordList keywords;` — Parsed from prefs.notify_keywords.
- `OsNotify *os;` — Banners, badge, tray, sound. NULL headless.
- `uint64_t card_user_id;` — Whose profile the side panel shows.
- `bool is_profile_open;` — The profile side panel is open. It takes the right pane before the thread and pins panels; opening either closes it, and opening it closes pins and takes keyboard focus off the thread composer (the thread stays open underneath and shows again on close).
- `bool is_profile_menu_open;` — The profile panel's ⋮ menu. Any click except the ⋮ button closes it (app_handle_click), before the clicked action runs.
- `uint64_t notify_channel_id;` — MODAL_CHANNEL_NOTIFY.
- `StatusClearChoice status_clear;` — MODAL_STATUS.
- `uint32_t mention_index;` — Highlighted @/# suggestion.
- `size_t mention_dismissed_at;` — Sigil offset Esc closed (SIZE_MAX = none).
- `typedef struct {` — A new message as the notification rules see it (after decryption).
- `StrSlice body;` — Plain text; empty when it could not be decrypted.
- `uint64_t parent_id;` — Thread reply: its root.
- `typedef enum {` — Notification preferences toggles (app_prefs.c), saved at once.
- `typedef struct {` — @name / #channel autocomplete in the composer (app_notify.c).
- `char sigil;` — '@' or '#'.
- `size_t start;` — Byte offset of the sigil in the composer.
- `[PROTO_MAX_NAME_BYTES + 2];` — Inserted text, without sigil.
- `ErrCode app_account_init(AppState *state);` — Part 15: presence and @groups (app_account.c).
- `int64_t app_account_next_deadline_ms(const AppState *state);` — Monotonic deadline of the next idle check or device-link expiry; -1 = none.
- `ProtoPresence app_presence_effective(const AppState *state);` — What others see: AWAY while idle unless DND was chosen.
- `bool app_group_save(AppState *state, uint64_t group_id, StrSlice name,` — Creates (group_id 0) or replaces a group from "ana, bo"; false with a reason in `error` when a member is unknown or the name is invalid.
- `void app_notify_reload_keywords(AppState *state);` — Part 15: notifications and the Activity feed (app_notify.c).
- `uint32_t app_settings_field_count(const AppState *state);` — Fields of the Settings tab in view (app_modal.c).
- `void app_settings_notify_submit(AppState *state);` — Notifications tab "Save": keywords and quiet hours (app_notify.c).
- `void app_status_open(AppState *state);` — MODAL_STATUS (app_profile.c): emoji status, text and when it clears.
- `void app_user_card_open(AppState *state, uint64_t user_id);` — Opens someone's profile in the right side panel (app_profile.c). Closes an open dialog first, since the panel is not one.
- `void app_profile_action(AppState *state, AccountAction action, uint32_t param);` — Profile panel buttons, menu items and rows. Copies go through SDL's clipboard; the member ID copied is the local directory id.
- `void app_prefs_toggle_notify(AppState *state, AppNotifyToggle which);` — Notification preferences (app_prefs.c), saved at once.
- `bool app_prefs_set_quiet_hours(AppState *state, StrSlice start, StrSlice end);` — "HH:MM" each; false (nothing changed) when either does not parse.
- `bool app_prefs_set_keywords(AppState *state, StrSlice csv);` — Comma-separated; false when a keyword is too long or there are too many.
- `void app_prefs_cycle_idle_minutes(AppState *state);` — 5, 10, 15, 30, 60, never.
- `void app_notify_on_reaction(AppState *state, uint64_t channel_id,` — Part 20: record a live reaction on our own message in the Activity view.
- `void app_notify_on_channel_open(AppState *state, DirChannel *channel);` — Opening a channel reads its mentions (badge and Activity entries).
- `void app_notify_snooze(AppState *state, uint32_t minutes);` — Snooze banners and sounds for `minutes` (0 resumes).
- `uint32_t app_notify_badge_count(const AppState *state);` — Unread mentions plus unread direct messages (the Dock badge).
- `bool app_mention_suggestions(const AppState *state, AppMentionSuggestions *out);` — @name / #channel autocomplete in the composer (app_notify.c). False when the cursor is not in an @ or # token (or it was dismissed).
- `void app_mention_accept(AppState *state, uint32_t index);` — Replaces the token with the chosen suggestion and a trailing space.
- `bool app_mention_handle_key(AppState *state, SDL_Keycode key);` — Up/Down/Tab/Enter/Esc while suggestions show; false otherwise.
- `void app_settings_notify_fill(AppState *state);` — Fills the Notifications tab's fields from the saved preferences.

## `app_personal_sync.c`
- **File overview:** Part 14B: end-to-end encrypted sync of Later and Reminders between the devices of one account.
- `void app_prod_b_persist_bookmark(AppState *state, const BookmarkItem *item) {` — Personal Encrypted Sync (Later + Reminders)

## `app_productivity.c`
- **File overview:** Part 14A: pinned messages, unreads ("Mark unread", the "New messages" divider, All Unreads, unread cycling), typing indicators, opt-in read receipts and clack:// permalinks. Wiring layer: talks to the transport and the store; the pure logic lives in ui/pins, ui/unread, ui/typing, ui/receipts and ui/permalink.
- `return NULL;` — Only messages the hub has numbered can be pinned or linked.
- `static void app_prod_flush_cursor(AppState *state) {` — Read cursors (coalesced; the hub drops floods silently)
- `return;` — WELCOME re-sends the active channel's cursor.
- `app_prod_flush_cursor(state);` — One pending channel at a time.
- `static void app_prod_set_cursor(AppState *state, DirChannel *channel, uint64_t last_read_id) {` — Sets our cursor exactly (it may move backward) and recounts the unread messages on the store thread (answered through app_prod_on_page).
- `static void app_prod_on_own_cursor(AppState *state, const NetEvent *evt) {` — Our cursor, set on another of our devices (or replayed at bootstrap).
- `if (is_backward && evt->data.read_cursor.read_at_ms < state->prod.connected_wall_ms) {` — A backward move older than this connection is the hub's stale copy of a cursor we advanced while offline: ours wins (and was just re-sent).
- `static void app_prod_request_pins(AppState *state) {` — Network events
- `if (state->prod.is_pins_loading) {` — The store answers in queue order, so the panel sees this write.
- `pins_clear(&state->prod.pins);` — The bootstrap re-sends every pin and cursor: start from the hub's view.
- `void app_prod_on_composer_edit(AppState *state) {` — Typing (ours)
- `int64_t app_prod_next_deadline_ms(const AppState *state) {` — Deadlines (event-driven: -1 when idle)
- `void app_prod_on_channel_switch(AppState *state, const DirChannel *channel) {` — Channel switches and unreads
- `state->prod.is_holding_unread = true;` — Until the channel is left.
- `state->feed_anchor.offset = 48.0f;` — Leave the divider itself in view.
- `app_jump_to_message(state, state->active_channel_id, state->prod.divider_read_id);` — Not loaded: open the page that ends with the last read message.
- `static uint32_t counts[DIR_MAX_CHANNELS];` — UI thread only.
- `static void app_prod_send_pin(AppState *state, uint64_t message_id, bool is_pinned) {` — Pins
- `app_thread_close(state);` — One side panel at a time.
- `static void app_prod_preview(StrSlice body, char *out, size_t cap) {` — One line of the body: control characters and newlines become spaces, cut on a UTF-8 boundary.
- `static char display[PROTO_MAX_TEXT_BYTES];` — UI thread only.
- `if (channel == NULL || page->has_failed || channel->last_read_id != page->last_read_id) {` — A later local mark-read moved the cursor again: this count is stale.
- `void app_prod_copy_link(AppState *state, uint32_t row) {` — Permalinks
- `if (dir_find_channel(&state->dir, link->channel_id) == NULL) {` — Local only: the link selects a channel we already belong to. It never joins, connects or sends a message.

## `app_productivity_b.c`
- **File overview:** Part 14B controller core: lifecycle, event and media-result dispatch, and helpers shared by app_personal_sync.c, app_later.c, app_reminders.c, app_scheduled.c, app_forward.c, app_snippets.c and app_translate.c.
- `ErrCode app_prod_b_init(AppState *state) {` — Lifecycle & DB restore
- `return app_prod_b_forward_on_read(state, result) || app_prod_b_snippet_on_read(state, result);` — A pending forward is checked before the snippet cache.

## `app_productivity_internal.h`
- **File overview:** Declarations shared only by the Part 14B files (see app_productivity_b.c).
- `#define APP_FORWARD_STAGE_TOKEN 0xFFFFFFFFu` — Marks a prepared upload as a forwarded attachment rather than a staged file or snippet.
- `bool app_prod_b_forward_on_read(AppState *state, const MediaResult *result);` — The `*_on_read` functions return false when the result is not theirs.

## `app_productivity_state.h`
- **File overview:** Part 14 productivity state: pins, unreads, typing, read receipts, Later bookmarks, reminders, scheduled messages, forwarding, snippets, and opt-in translation, owned by AppState on the main thread.
- `#define APP_CURSOR_SEND_INTERVAL_MS 1000` — Read cursors we send are coalesced to one per APP_CURSOR_SEND_INTERVAL_MS (the hub drops floods silently).
- `char preview[APP_PIN_PREVIEW_BYTES];` — Sanitized, single line.
- `bool is_pins_open;` — The Pinned Messages side panel for the active channel.
- `bool is_unreads_open;` — The "All Unreads" page is in the centre pane. The sidebar's own unread-only filter is a saved layout option (Edit sections).
- `bool has_divider;` — The red "New messages" divider: the read watermark captured when the channel was opened (before it was marked read).
- `bool is_holding_unread;` — After "Mark unread from here" the channel stays unread while it is open; switching away and back reads it again.
- `uint64_t cursor_pending_channel_id;` — Coalesced READ_CURSOR send (0 = nothing pending).
- `int64_t cursor_last_sent_ms;` — Monotonic.
- `int64_t cursor_deadline_ms;` — Monotonic; 0 = none.
- `int64_t connected_wall_ms;` — Wall clock at WELCOME (stale bootstrap cursors).
- `AppProdB *b;` — Part 14B state (heap-owned; NULL after shutdown). `scheduled` grows lazily on demand via `grow_reserve` up to `APP_MAX_SCHEDULED`, and `forward_body` is lazily allocated on first forward via `app_prod_set_forward_body`.
- `void app_prod_on_net_event(AppState *state, const NetEvent *evt);` — Part 14A (app_productivity.c): pins, unreads, typing, receipts, permalinks.
- `void app_prod_on_message(AppState *state, uint64_t channel_id,` — A message from `author_id` arrived in a channel: they stopped typing.
- `void app_prod_on_composer_edit(AppState *state);` — The composer changed in the active channel (throttled TYPING send).
- `void app_prod_on_channel_switch(AppState *state, const DirChannel *channel);` — Channel switch: capture the divider watermark (before marking read).
- `void app_prod_queue_cursor(AppState *state, uint64_t channel_id);` — Our read cursor for a channel moved forward (mark read): sync it.
- `int64_t app_prod_next_deadline_ms(const AppState *state);` — Monotonic deadline for the next app_prod_tick, or -1 when none (idle).
- `void app_prod_tick(AppState *state, int64_t now_ms);` — Expires typing indicators and flushes a coalesced read cursor.
- `void app_prod_cycle_unread(AppState *state, bool is_forward);` — Alt+Shift+Up/Down: the next / previous channel with unread messages.
- `bool app_open_permalink(AppState *state, const Permalink *link);` — Opens a clack:// permalink if it names this workspace's pinned hub and a channel we already know. True when it was handled (opened or refused with a notice); false when the hub is not this workspace's.
- `bool app_permalink_is_ours(const AppState *state, const Permalink *link);` — True when this workspace's pinned hub is the one the permalink names.
- `void app_prod_save_later(AppState *state, uint32_t row);` — Part 14B (app_productivity_b.c and the files it lists): Later, Reminders, Scheduled, Forward/Quote, Snippets, and Opt-in Message Translation.

## `app_reminders.c`
- **File overview:** Part 14B: reminders.
- `static void app_prod_b_add_reminder(AppState *state, uint64_t channel_id, uint64_t message_id,` — Reminders (/remind, presets, low-power timer, due banner)
- `delta = 60000ll;` — Re-evaluate minute boundary smoothly without busy-waiting.
- `void app_prod_reminder_restore(AppState *state, uint32_t index) {` — Restores an archived reminder to REMINDER_PENDING, persists and pushes personal sync before calling `app_prod_b_check_reminders` so peers evaluate due state consistently while the local UI immediately transitions past-due items to REMINDER_DUE and updates the due banner.

## `app_scheduled.c`
- **File overview:** Part 14B: scheduled messages.
- `static bool app_prod_b_schedule_fail(AppState *state, const char *text) {` — Shown in the custom time dialog. The preset menu has no error line, so it fails without text.
- `void app_prod_toggle_send_later_menu(AppState *state) {` — Scheduled Messages ("Send Later")
