# `src/ui/components/settings/` Notes

Settings dialog, one file per tab, plus the account views it shares.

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

## `settings_about.c`
- **File overview:** Part 22: About & Language tab.
- `uint32_t count = (p != NULL) ? p->locale_count : 0u;` — Four per row keeps the longest native names inside the pane.
- `CLAY({` — Header bar

## `settings_account.c`
- **File overview:** Account tab.
- `const char *keychain_notice = app_auth_ephemeral_cache_notice(state);` — Shown under the account summary card when `--no-keychain` is active or no OS keychain is available, so the user can see after signing in why the local cache is per-launch.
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
- `static void settings_crop_box(const AppState *state, Arena *frame) {` — The crop square. Drawn as one custom element: a clipped, oversized image would need nested scissors inside the scroll pane.

## `settings_widgets.c`
- **File overview:** Controls shared by the settings tabs.
- `void settings_toggle(const SettingsToggle *toggle) {` — A whole-row on/off switch. `hint` may be NULL; `is_card` adds a border and more padding (Display tab).
